#ifndef KALDIGLXCONTEXT_HPP
#define KALDIGLXCONTEXT_HPP
/**
 * @file GlxContext.hpp
 * @brief GLX implementation of the portable `Context` contract (desktop OpenGL, X11).
 *
 * GLX is the native X11 binding for desktop OpenGL and is what
 * `SystemWindowInfo` suggests for `Kld::WindowSystem::X11` windows in the desktop
 * build. It is only compiled into `KaldiGL`; the OpenGL ES backend has no GLX
 * path at all, and Wayland/Windows/Android must use the EGL implementation.
 *
 * Unlike the legacy class this replaces, the framebuffer configuration is looked
 * up from the window's own X visual (`glXMakeCurrent` only accepts a drawable
 * whose visual matches the FBConfig), the `GLXFBConfig` array is freed with
 * `XFree`, and every failure is reported with a message that names the failing
 * GLX call or the missing visual.
 *
 * @note GLX cannot override the framebuffer layout of an existing window: the
 * window's visual fixes the color/depth/stencil buffers, so
 * `ContextConfig::redBits`, `depthBits`, `stencilBits`, `doubleBuffered` and
 * friends only act as preferences. Use EGL, or create the window with the
 * desired visual, if those must be exact.
 *
 * @section kaldigl_glx_share Share group
 *
 * The context is deliberately created *without* a share context. Kaldi funnels
 * every command into one command queue: commands may be *recorded* from several
 * threads, but they are executed by a single `process()` call on a single thread
 * with the calling thread's context current. A second context would therefore
 * only alias the GL object namespace - names are shared per share group - without
 * adding any parallelism. Multi-threaded *execution* is a property of APIs that
 * support it explicitly (Vulkan queues and command buffers, D3D12 command lists),
 * which is why only the Vulkan backend records into per-slot command buffers.
 * Introducing a share group is a queue-splitting decision, not a
 * context-creation one, so it belongs with a future multi-queue executor rather
 * than with a per-window `GlxContext`.
 */
#include "GlContext.hpp"
#include <glad/glx.h>

namespace KALDIGL_NS {

/**
 * @brief A GLX context for one X11 window.
 *
 * The context does not own the X11 display or the window: both belong to the
 * windowing layer and must outlive this object.
 *
 * @note Not copyable and not movable, for the same reasons as `EglContext`.
 */
class GlxContext final : public Context {
public:
	/**
	 * @brief Creates a GLX context for @p window.
	 * @param display X11 display owning the window.
	 * @param window X11 window the drawable is bound to.
	 * @param config Requested version, profile, buffer sizes; `ContextConfig::screen`
	 *        selects the X11 screen (-1 means the display's default screen).
	 * @param ownsDisplay True when this context opened @p display itself - which is what an
	 *        XCB window gets, since GLX needs a `Display*` and a connection is not one - and
	 *        therefore has to close it again. False for a display belonging to the host.
	 * @throws std::invalid_argument When @p display or @p window is null.
	 * @throws std::runtime_error When libGL/GLX, the framebuffer configuration or
	 *         the context itself cannot be obtained.
	 */
	GlxContext(::Display* display, ::Window window, const ContextConfig& config,
		    bool ownsDisplay = false);

	/** @brief Releases the context and the GLX entry points it loaded. */
	~GlxContext() override;

	GlxContext(const GlxContext&) = delete;
	GlxContext& operator=(const GlxContext&) = delete;
	GlxContext(GlxContext&&) = delete;
	GlxContext& operator=(GlxContext&&) = delete;

	/** @brief `glXMakeCurrent(display, window, context)`; throws on failure. */
	void makeCurrent() override;

	/** @brief Unbinds the context from the calling thread (best effort, never throws). */
	void releaseCurrent() noexcept override;

	/** @brief `glXSwapBuffers`; requires a current context. */
	void swapBuffers() override;

	/** @brief Always `ContextApi::GLX`. */
	ContextApi api() const noexcept override { return ContextApi::GLX; }
	/** @brief Always "GLX". */
	std::string_view apiName() const noexcept override { return contextApiName(ContextApi::GLX); }
	/** @brief The configuration this context was created with. */
	const ContextConfig& config() const noexcept override { return config_; }
	/** @brief True when a native GLX context exists. */
	bool isValid() const noexcept override { return context_ != nullptr; }

	/** @brief The raw `GLXContext`. */
	GLXContext handle() const noexcept { return context_; }
	/** @brief The `GLXFBConfig` the context was created from. */
	GLXFBConfig fbConfig() const noexcept { return fbConfig_; }
	/**
	 * @brief The X11 display this context runs on.
	 *
	 * Borrowed unless the context opened it itself, which is what happens for an XCB window
	 * (@ref Kld::WindowSystem::Xcb): GLX takes a `Display*` and an xcb connection is not one, so the
	 * context opens its own connection to the same server and closes it again on destruction.
	 */
	::Display* nativeDisplay() const noexcept { return display_; }
	/** @brief The X11 window (borrowed, not owned). */
	::Window nativeWindow() const noexcept { return window_; }

private:
	ContextConfig config_;
	::Display* display_ = nullptr;
	::Window window_ = 0;
	GLXFBConfig fbConfig_ = nullptr;
	GLXContext context_ = nullptr;
	int glxVersion_ = 0;
	/** @brief True when `display_` was opened by this context and must be closed by it. */
	bool ownsDisplay_ = false;
};

}

#endif // KALDIGLXCONTEXT_HPP
