/**
 * @file SphWindowFactory.cpp
 * @brief Selects the native window backend, or reports that this build has none.
 */
#include "SphWindowFactory.hpp"
#include <Sepha/Platform/SphNullWindow.hpp>
#if defined(MH_SEPHA_HAS_ANDROID)
#include <Sepha/Platform/SphAndroidWindow.hpp>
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
#include <exception>
#include <stdexcept>

namespace Sph {
namespace {

/**
 * @brief Backend this build selected, or empty when it selected none.
 *
 * The order is stated once, here. Win32, Cocoa and Android are exclusive in practice, so their
 * position only matters on a host that compiles two of them. On the X11 hosts XCB wins over
 * Xlib because it carries no Xlib global state - except where a renderer needs a `Display*`,
 * which is why the XCB backend keeps one for the descriptor only.
 */
#if defined(MH_SEPHA_HAS_WIN32)
constexpr std::string_view selectedBackend = "win32";
#elif defined(MH_SEPHA_HAS_COCOA)
constexpr std::string_view selectedBackend = "cocoa";
#elif defined(MH_SEPHA_HAS_ANDROID)
constexpr std::string_view selectedBackend = "android";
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
#if defined(MH_SEPHA_HAS_ANDROID)
	// An Android window *is* the activity surface, so there is nothing to create from a
	// descriptor: the host constructs `Sph::AndroidWindow` from the `ANativeWindow` it was
	// given. The factory says so instead of inventing a window the system does not have.
	(void)descriptor;
	throw std::runtime_error(
		"Sph: Android has no window to create; construct Sph::AndroidWindow from the "
		"activity surface instead");
#elif defined(MH_SEPHA_HAS_WIN32)
	return std::make_unique<Win32Window>(descriptor);
#elif defined(MH_SEPHA_HAS_COCOA)
	return std::make_unique<CocoaWindow>(descriptor);
#elif defined(MH_SEPHA_HAS_XCB)
	return std::make_unique<XcbWindow>(descriptor);
#elif defined(MH_SEPHA_HAS_X11)
	return std::make_unique<X11Window>(descriptor);
#else
	(void)descriptor;
	// No backend is compiled in: this build cannot create a native window at all.
	return nullptr;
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
