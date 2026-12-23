/**
 * @file GlContext.cpp
 * @brief Implements the window-system independent parts of GlContext.hpp.
 *
 * The dialect switch picks the glad loader that loadGlFunctions() drives; the
 * factory dispatches to the EGL or GLX implementation, both of which live in
 * their own translation units.
 */
#include "GlContext.hpp"
#if KALDIGL_IS_GLES
#include <glad/gles2.h>
#else
#include <glad/gl.h>
#endif
#include <Elvavena/Util/Core/ElvDynamicLib.hpp>
#include <atomic>
#include <stdexcept>
#include <string>

namespace KALDIGL_NS {

namespace {

/**
 * @brief Number of live users of the process-wide GL entry points.
 *
 * glad's function pointers are global, so releasing them while a second device
 * still exists would leave that device with null pointers. The counter makes
 * loadGlFunctions()/unloadGlFunctions() a balanced pair per device.
 */
std::atomic<int> glLoadUsers { 0 };

/** @brief The driver libraries loaded by glad, pinned against every later `dlclose`. */
constexpr const char* kGlDriverModules[] = { "libGL.so.1", "libGL.so", "libOpenGL.so.0" };

} // namespace

int loadGlFunctions() noexcept
{
#if KALDIGL_IS_GLES
	const int version = gladLoaderLoadGLES2();
#else
	const int version = gladLoaderLoadGL();
#endif
	if (version != 0) {
		glLoadUsers.fetch_add(1, std::memory_order_relaxed);
		// Pin the driver the moment it is loaded. It registers per-display teardown hooks through
		// the windowing library, so it has to outlive every display it was ever used with - and a
		// host may destroy its window after it has `dlclose`d this backend. See
		// `Elv::Util::retainLoadedModule` for the crash this prevents.
		for (const char* module : kGlDriverModules) {
			if (Elv::Util::retainLoadedModule(module)) {
				break;
			}
		}
	}
	return version;
}

void unloadGlFunctions() noexcept
{
	if (glLoadUsers.fetch_sub(1, std::memory_order_acq_rel) > 1) {
		return;
	}
	glLoadUsers.store(0, std::memory_order_relaxed);
	// Deliberately **no** `gladLoaderUnloadGL*()` here.
	//
	// It `dlclose`s the driver, and the driver's per-display teardown hooks live in that code: a
	// host that closes its X display after unloading this backend then calls a pointer into
	// unmapped memory inside `XCloseDisplay`. The entry points are process-wide anyway and the
	// library is pinned, so the balanced-pair contract is kept by the counter alone - this call
	// retires the *users*, not the driver.
}

void applyDefaultState()
{
	glEnable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
}

std::unique_ptr<Context> createContext(const Kld::SystemWindowInfo& handles, const ContextConfig& config)
{
	if (!handles.usable()) {
		std::string message = "GlContext: cannot create a context: ";
		if (handles.hasUnsupportedReason()) {
			message += handles.unsupportedReason;
		} else {
			message += "the window has no usable native drawable";
		}
		throw std::invalid_argument(message);
	}

#if KALDIGL_IS_GLES
	// The ES backend has exactly one path; an explicit GLX/WGL request is a caller
	// error, not something to silently reinterpret.
	if (config.api != ContextApi::Auto && config.api != ContextApi::EGL) {
		throw std::runtime_error("GlContext: the OpenGL ES backend only supports EGL");
	}
	return createEglContext(handles, config);
#else
	const bool autoSelected = config.api == ContextApi::Auto;
	ContextApi api = config.api;
	if (autoSelected) {
		switch (handles.system) {
			case Kld::WindowSystem::X11: api = ContextApi::GLX; break;
			case Kld::WindowSystem::Windows: api = ContextApi::WGL; break;
			// EGL first for XCB: `EGL_EXT_platform_xcb` takes the connection itself, so a host that
			// avoided Xlib does not get it back. An explicit `ContextApi::GLX` still works, because
			// GLX accepts an XCB window by opening its own connection.
			case Kld::WindowSystem::Xcb:
			default: api = ContextApi::EGL; break;
		}
	}
	switch (api) {
		case ContextApi::EGL:
		case ContextApi::Auto:
			if (autoSelected && handles.system == Kld::WindowSystem::Xcb) {
				// The xcb platform is reached through `EGL_EXT_platform_xcb`, which a loader is free
				// not to dispatch: glvnd answers `NO_DISPLAY` *without* setting an error when its
				// vendor list does not cover the platform. `Auto` means "the best this host can do",
				// so an XCB window falls back to GLX - which always works, at the price of the extra
				// Xlib connection it opens for itself. A host that wants the EGL failure loudly asks
				// for `ContextApi::EGL` explicitly.
				try {
					return createEglContext(handles, config);
				} catch (const std::exception&) {
					return createGlxContext(handles, config);
				}
			}
			return createEglContext(handles, config);
		case ContextApi::GLX:
			return createGlxContext(handles, config);
		case ContextApi::WGL:
#if defined(_WIN32)
			return createWglContext(handles, config);
#else
			throw std::runtime_error("GlContext: WGL is only available on Windows hosts");
#endif
	}
	throw std::runtime_error("GlContext: no context implementation is available for the selected API");
#endif
}

}
