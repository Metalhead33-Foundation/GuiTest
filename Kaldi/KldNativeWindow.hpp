#ifndef KLDNATIVEWINDOW_HPP
#define KLDNATIVEWINDOW_HPP
/**
 * @file KldNativeWindow.hpp
 * @brief The window descriptor a host hands to a Kaldi backend.
 *
 * Every backend faces the same first problem. The host owns a window; EGL wants an
 * `EGLNativeDisplayType` plus an `EGLNativeWindowType`, GLX wants a `Display*` and a
 * `Window`, WGL an `HWND`, Direct3D an `HWND` and an `HINSTANCE`, and Vulkan a
 * platform surface create-info. `SystemWindowInfo` is that window, described once in
 * neutral terms: a `WindowSystem` tag and three `void*` handles, which each backend
 * casts back to whatever its own platform API wants.
 *
 * The handles are `void*` on purpose. This header stays free of Xlib, Wayland,
 * Windows, Android and EGL types, so every backend translation unit, Lotte and the
 * tests can include it on any host.
 *
 * @section kld_window_info_owner Who fills it, and why Kaldi cannot
 *
 * The **host** fills it. Whatever created the window already knows which system it
 * belongs to and which handles it holds, so it records that once and every backend
 * reads the same struct. Kaldi therefore performs no window-system query of its own
 * and links no windowing library: this struct *is* the contract.
 *
 * It is a plain aggregate of a scalar and pointers, so the backend C ABI can carry
 * it across `dlopen` without either side sharing a compiler, a runtime or an
 * allocator. `unsupportedReason` is a string literal (or @c nullptr); the struct
 * never owns memory and copying it is a byte copy.
 *
 * @section kld_window_info_systems The systems this names, and the ones it does not
 *
 * One enumerator per path some backend in this tree implements:
 *
 * | `WindowSystem` | `display` | `window` | `eglWindow` | Consumed by |
 * |---|---|---|---|---|
 * | `X11` | `Display*` | `Window` | - | GLX, EGL, `VK_KHR_xlib_surface` |
 * | `Xcb` | `xcb_connection_t*` | `xcb_window_t` | - | EGL (`EGL_EXT_platform_xcb`), `VK_KHR_xcb_surface`, GLX (through its own `Display*`) |
 * | `Wayland` | `wl_display*` | `wl_surface*` | `wl_egl_window*` | EGL, `VK_KHR_wayland_surface` |
 * | `Windows` | `HINSTANCE` (may be null) | `HWND` | - | WGL, EGL, Direct3D 11/12, `VK_KHR_win32_surface` |
 * | `Android` | - | `ANativeWindow*` | - | EGL, `VK_KHR_android_surface` |
 * | `Cocoa` | - | `NSWindow*` | - | nothing yet, and `unsupportedReason` says so |
 *
 * Three candidates were considered and left out, because an enumerator with no
 * consumer is a promise the tree cannot keep:
 *
 * - **iOS.** A `UIWindow`/`CAMetalLayer` drawable has no backend path in this tree
 *   (there is no Metal backend), so iOS would be `Cocoa` without even the documented
 *   "not yet" the desktop Apple path carries.
 * - **Emscripten, Haiku, and every other target nobody has written a branch for.**
 *   A host that grows one of those paths adds the enumerator together with the
 *   backend branch that reads it; the two halves are one change, not two.
 *
 * @section kld_window_info_x11_and_xcb Why both `X11` and `Xcb` exist
 *
 * They are the *same* display server reached through two client libraries, and a host has whichever
 * one it linked. Keeping them apart is what lets a window created through XCB reach a renderer
 * without a conversion: `xcb_connection_t*` is what `EGL_EXT_platform_xcb` and
 * `VK_KHR_xcb_surface` take, and a `Display*` is not - and vice versa for GLX and
 * `VK_KHR_xlib_surface`, which take a `Display*` and cannot be handed a connection.
 *
 * Both tags therefore coexist, and every consumer states what it does with the pair it was given:
 *
 * - **EGL** takes `X11` through `eglGetDisplay` and `Xcb` through `eglGetPlatformDisplay` with
 *   `EGL_PLATFORM_XCB_EXT`;
 * - **Vulkan** has a surface extension for each (`VK_KHR_xlib_surface`, `VK_KHR_xcb_surface`);
 * - **GLX** only accepts a `Display*`, so given an `Xcb` window it opens its own Xlib connection to
 *   the same server and uses the XID (XIDs are server-wide, not per connection). It closes that
 *   connection with the context.
 *
 * The one thing not to do is convert between them inside a host: an application that already has a
 * `Display*` reports `X11`, and one that already has a connection reports `Xcb`. `XGetXCBConnection`
 * and `XOpenDisplay` both work, and both cost either a second connection or a second library.
 *
 * @note Nothing here is compiled out per host. A previous revision forwarded
 * whichever window-manager struct the *windowing library* had produced, so a backend
 * only ever saw the systems that library had been built with, and the enumeration
 * itself was a set of conditional branches. The tag is a plain value now; a backend
 * built without a platform's Vulkan extension refuses at the point of use instead
 * (see `Kld::supportsSurface` in `KaldiVK/VkPlatform.hpp`).
 */
#include <cstdint>
#include <string_view>

namespace Kld {

/** @brief Windowing system the handles of a @ref SystemWindowInfo belong to. */
enum class WindowSystem : uint8_t {
	/** @brief Nothing usable: no drawable was supplied, or the system is unhandled. */
	Unknown,
	/** @brief X11: `display` is a `Display*`, `window` a `Window`. */
	X11,
	/** @brief XCB: `display` is an `xcb_connection_t*`, `window` an `xcb_window_t`. */
	Xcb,
	/** @brief Wayland: `display` is a `wl_display*`, `window` a `wl_surface*`. */
	Wayland,
	/** @brief Win32: `display` is an `HINSTANCE` (may be null), `window` an `HWND`. */
	Windows,
	/** @brief Android: `window` is an `ANativeWindow*`. */
	Android,
	/** @brief macOS/Cocoa: `window` is an `NSWindow*` (no backend path yet). */
	Cocoa
};

/** @brief Stable, human-readable name of a window system. */
constexpr std::string_view windowSystemName(WindowSystem system) noexcept
{
	switch (system) {
		case WindowSystem::Unknown: return "unknown";
		case WindowSystem::X11: return "X11";
		case WindowSystem::Xcb: return "XCB";
		case WindowSystem::Wayland: return "Wayland";
		case WindowSystem::Windows: return "Win32";
		case WindowSystem::Android: return "Android";
		case WindowSystem::Cocoa: return "Cocoa";
	}
	return "unknown";
}

/**
 * @brief Native handles of one window, tagged with the system that produced them.
 *
 * `display` is the *connection* handle (X11 display, Wayland display, `HINSTANCE`),
 * `window` the drawable. Both are borrowed: the windowing layer owns them, and they
 * must outlive whatever backend object is created from them.
 */
struct SystemWindowInfo {
	/** @brief Windowing system the handles belong to. */
	WindowSystem system = WindowSystem::Unknown;
	/** @brief Connection/display handle, or @c nullptr when the platform has none. */
	void* display = nullptr;
	/** @brief Drawable handle; @c nullptr when the host could not supply one. */
	void* window = nullptr;
	/**
	 * @brief Alternate drawable for EGL, when the platform distinguishes them.
	 *
	 * Only Wayland does: Vulkan wants the `wl_surface`, EGL wants a
	 * `wl_egl_window` wrapper around it. Null everywhere else, and null on Wayland
	 * when the host has no wrapper - EGL then receives @ref window, which most
	 * drivers accept and none promise.
	 */
	void* eglWindow = nullptr;
	/**
	 * @brief Why the window cannot be used; @c nullptr or empty when it can.
	 *
	 * A string literal with static storage duration, so the struct never owns
	 * memory. A host sets it for a system this tree has no path for (Cocoa today).
	 */
	const char* unsupportedReason = nullptr;

	/** @brief True when @ref unsupportedReason carries text. */
	bool hasUnsupportedReason() const noexcept
	{
		return unsupportedReason != nullptr && *unsupportedReason != '\0';
	}

	/** @brief True when a drawable was supplied and no platform gap was reported. */
	bool usable() const noexcept { return window != nullptr && !hasUnsupportedReason(); }

	/** @brief The drawable an EGL implementation should use (falls back to @ref window). */
	void* eglDrawable() const noexcept { return eglWindow != nullptr ? eglWindow : window; }
};

}
#endif // KLDNATIVEWINDOW_HPP
