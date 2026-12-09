/**
 * @file SphWindowFactory.cpp
 * @brief Selects the native window backend, or reports that this build has none.
 */
#include "SphWindowFactory.hpp"
#include <Sepha/Platform/SphNullWindow.hpp>
#if defined(MH_SEPHA_HAS_ANDROID)
#include <Sepha/Platform/SphAndroidWindow.hpp>
#endif
#if defined(MH_SEPHA_HAS_WAYLAND)
#include <Sepha/Platform/SphWaylandWindow.hpp>
#endif
#if defined(MH_SEPHA_HAS_WIN32)
#include <Sepha/Platform/SphWin32Window.hpp>
#endif
#if defined(MH_SEPHA_HAS_COCOA)
#include <Sepha/Platform/SphCocoaWindow.hpp>
#endif
#if defined(MH_SEPHA_HAS_XCB)
#include <Sepha/Platform/SphXcbWindow.hpp>
#endif
#if defined(MH_SEPHA_HAS_X11)
#include <Sepha/Platform/SphX11Window.hpp>
#endif
#include <cstdlib>
#include <exception>
#include <stdexcept>

namespace Sph {
namespace {

/**
 * @brief Backend this build selected, or empty when it selected none.
 *
 * The name below is what this *build* prefers, which is not always what a session gets: a Unix
 * host can carry several backends, and `createNativeWindow()` then asks the environment
 * (`WAYLAND_DISPLAY`, then `DISPLAY`) which compositor is actually running. The window's own
 * `backendName()` is always the authoritative answer.
 */
#if defined(MH_SEPHA_HAS_WIN32)
constexpr std::string_view selectedBackend = "win32";
#elif defined(MH_SEPHA_HAS_COCOA)
constexpr std::string_view selectedBackend = "cocoa";
#elif defined(MH_SEPHA_HAS_ANDROID)
constexpr std::string_view selectedBackend = "android";
#elif defined(MH_SEPHA_HAS_WAYLAND)
constexpr std::string_view selectedBackend = "wayland";
#elif defined(MH_SEPHA_HAS_XCB)
constexpr std::string_view selectedBackend = "xcb";
#elif defined(MH_SEPHA_HAS_X11)
constexpr std::string_view selectedBackend = "x11";
#else
constexpr std::string_view selectedBackend {};
#endif

}

std::string_view nativeBackendName() noexcept
{
	return selectedBackend;
}

bool nativeBackendAvailable() noexcept
{
	return !selectedBackend.empty();
}

std::unique_ptr<Window> createNativeWindow(const WindowDescriptor& descriptor)
{
#if defined(MH_SEPHA_HAS_WIN32)
	return std::make_unique<Win32Window>(descriptor);
#elif defined(MH_SEPHA_HAS_ANDROID)
	// An Android window *is* the activity surface, so there is nothing to create from a
	// descriptor: the host constructs `Sph::AndroidWindow` from the `ANativeWindow` it was given.
	(void)descriptor;
	throw std::runtime_error(
		"Sph: Android has no window to create; construct Sph::AndroidWindow from the activity "
		"surface instead");
#elif defined(MH_SEPHA_HAS_COCOA)
	return std::make_unique<CocoaWindow>(descriptor);
#else
	// On a Unix desktop the *session* decides, not the build: a host can carry both an X11 and a
	// Wayland backend, and only the environment knows which compositor is running. This is the same
	// rule the windowing libraries apply, and it is why the compile-time order below is a fallback
	// rather than the answer.
#  if defined(MH_SEPHA_HAS_WAYLAND) && (defined(MH_SEPHA_HAS_XCB) || defined(MH_SEPHA_HAS_X11))
	if (std::getenv("WAYLAND_DISPLAY") != nullptr) {
		return std::make_unique<WaylandWindow>(descriptor);
	}
#  endif
#  if defined(MH_SEPHA_HAS_XCB)
	return std::make_unique<XcbWindow>(descriptor);
#  elif defined(MH_SEPHA_HAS_X11)
	return std::make_unique<X11Window>(descriptor);
#  elif defined(MH_SEPHA_HAS_WAYLAND)
	return std::make_unique<WaylandWindow>(descriptor);
#  else
	(void)descriptor;
	// No backend is compiled in: this build cannot create a native window at all.
	return nullptr;
#  endif
#endif
}

std::unique_ptr<Window> createNullWindow(const WindowDescriptor& descriptor)
{
	return std::make_unique<NullWindow>(descriptor);
}

std::unique_ptr<Window> createWindow(const WindowDescriptor& descriptor)
{
	try {
		if (std::unique_ptr<Window> native = createNativeWindow(descriptor)) {
			return native;
		}
	} catch (const std::exception&) {
		// The backend exists but this session cannot provide it - no DISPLAY, no server, no
		// permission. That is the case the null window exists for, and `isValid()` reports it.
	}
	return createNullWindow(descriptor);
}

}
