#ifndef SPHXCBWINDOW_HPP
#define SPHXCBWINDOW_HPP
/**
 * @file SphXcbWindow.hpp
 * @brief The X11 backend built on XCB, with no Xlib dependency at all.
 *
 * Same protocol as `SphX11Window`, different calls: every request returns a cookie and every
 * reply is waited for explicitly, nothing blocks behind Xlib's event queue, and the connection has
 * no process-wide state to share with anyone else.
 *
 * @section sph_xcb_window_independent No Xlib, and why that is now possible
 *
 * This backend used to open an Xlib connection on demand, because a `Kld::SystemWindowInfo` for
 * X11 carries a `Display*` and no supported API accepted a connection instead. It no longer has
 * to: Kaldi grew `Kld::WindowSystem::Xcb`, so the descriptor carries the `xcb_connection_t*` and the
 * `xcb_window_t` themselves, and every consumer that can use them does - EGL through
 * `EGL_EXT_platform_xcb`, Vulkan through `VK_KHR_xcb_surface`, and GLX by opening the Xlib
 * connection it insists on, inside KaldiGL where that requirement belongs.
 *
 * The result is a backend whose whole dependency list is `xcb` and `xcb-keysyms`: no Xlib header,
 * no Xlib link, no second connection, and none of Xlib's process-wide state.
 *
 * @section sph_xcb_window_scope Composition and limits
 *
 * XIM is a libX11 API, so this backend does not use it; dead-key and compose sequences instead
 * run through `xkbcommon-compose` (`SphTextCompose.hpp`), while XIM-only input methods remain a
 * gap of this backend. Fullscreen is an EWMH request that only a real window manager answers.
 *
 * @note This header includes no `<xcb/xcb.h>` and holds no xcb type, so `<xcb/xcb.h>`'s `Bool`,
 *       `True`, `False` and the rest stay out of every translation unit that includes
 *       `Sepha/SphWindow.hpp`.
 */
#include <Sepha/Platform/SphWindowState.hpp>
#include <Sepha/SphWindow.hpp>
#include <memory>

namespace Sph {

class XcbClipboard;

/**
 * @brief An X11 window driven through XCB.
 *
 * Construction throws when the connection cannot be opened or the window cannot be created; the
 * factory turns that into the null-window fallback.
 */
class MH_SEPHA_API XcbWindow final : public Window
{
public:
	/**
	 * @brief Connects to the server and creates the window.
	 * @param descriptor Size, position, title and mode to create it with.
	 * @throws std::runtime_error When the connection cannot be opened, the window cannot be
	 *         created, or an atom cannot be interned.
	 */
	explicit XcbWindow(const WindowDescriptor& descriptor);
	/** @brief Destroys the window, drops the Xlib connection and closes the XCB one. */
	~XcbWindow() override;

	XcbWindow(const XcbWindow&) = delete;
	XcbWindow& operator=(const XcbWindow&) = delete;
	XcbWindow(XcbWindow&&) = delete;
	XcbWindow& operator=(XcbWindow&&) = delete;

	/** @brief Always `"xcb"`. */
	const char* backendName() const noexcept override;
	/** @brief Always @ref Kld::WindowSystem::X11. */
	Kld::WindowSystem system() const noexcept override;
	/** @brief True once the window exists on the server. */
	bool isValid() const noexcept override;
	/** @brief The `xcb_connection_t*` and the `xcb_window_t` a renderer creates its surface from. */
	Kld::SystemWindowInfo nativeWindowInfo() const override;
	/** @brief Client size, from a geometry round trip. */
	Extent clientSize() const override;
	/** @brief The monitor-local scale (XRandR when available, otherwise `Xft.dpi`). */
	WindowScale scale() const override;
	/** @brief Asks the server to resize the client area. */
	void resize(const Extent& size) override;
	/** @brief Client origin, from the same geometry reply. */
	Position position() const override;
	/** @brief Asks the window manager to move the window. */
	void move(const Position& position) override;
	/** @brief Sets the ICCCM title and the EWMH `_NET_WM_NAME`. */
	void setTitle(std::string_view title) override;
	/** @brief Maps the window. */
	void show() override;
	/** @brief Unmaps the window. */
	void hide() override;
	/** @brief Whether the server currently has the window mapped. */
	bool isVisible() const override;
	/** @brief Asks the window manager for fullscreen through `_NET_WM_STATE`. */
	void setFullscreen(bool fullscreen) override;
	/** @brief Whether fullscreen was the last mode requested. */
	bool isFullscreen() const override;
	/** @brief Selects windowed, borderless, or exclusive fullscreen (`_NET_WM_BYPASS_COMPOSITOR`). */
	void setFullscreenMode(FullscreenMode mode) override;
	/** @brief Returns the fullscreen mode last requested. */
	FullscreenMode fullscreenMode() const override;
	/** @brief Creates a 1x1 blank cursor and selects it, or restores the default. */
	void setCursorVisible(bool visible) override;
	/** @brief Selects a standard `xcb-cursor` / cursorfont hardware cursor shape. */
	void setCursorShape(PointerCursorShape shape) override;
	/** @brief Returns the cursor shape last selected. */
	PointerCursorShape cursorShape() const override;
	/** @brief Installs a custom premultiplied RGBA8 hardware cursor via XRender. */
	bool setCustomCursor(const CursorBitmap& bitmap) override;
	/** @brief Clears any custom cursor and restores the active @ref PointerCursorShape. */
	void clearCustomCursor() override;
	/** @brief True while a custom hardware cursor is active. */
	bool hasCustomCursor() const override;
	void setRelativePointerMode(bool enabled) override;
	/** @brief True while relative pointer mode was last requested. */
	bool isRelativePointerMode() const override;
	/** @brief Gates text composition and resets an in-progress sequence when disabled. */
	void setTextInputEnabled(bool enabled) override;
	/** @brief True when `xkbcommon-compose` loaded a compose table. */
	bool supportsTextComposition() const override;
	/** @brief Updates the `xcb-imdkit` XIM candidate-window spot location. */
	void setTextInputCursor(const TextInputCursor& cursor) override;
	/** @brief Returns the active XKB keyboard layout as a BCP-47 tag. */
	std::string_view inputLanguage() const override;
	/** @brief Records the owner and sets WM_TRANSIENT_FOR on the native window. */
	void setOwner(Window* owner) override;
	/** @brief The owner last set, or null. */
	Window* owner() const override;
	/** @brief Records modality and updates `_NET_WM_STATE_MODAL` on the native window. */
	void setModal(bool modal) override;
	/** @brief True while the window was asked to be modal. */
	bool isModal() const override;
	/** @brief The X11/XCB clipboard adapter for this window, created on first use. */
	Clipboard* clipboard() override;
	/** @brief Starts an XDND drag through the clipboard adapter. */
	bool beginNativeDrag(const ClipboardPayload& payload, DragDropEffects allowedEffects) override;
	/** @brief Queues an already-translated event for the next poll. */
	void injectEvent(const Event& event) override;
	/** @brief Drains one translated event, without blocking. */
	bool pollEvent(Event& event) override;
	/** @brief Waits on the connection socket, then drains. */
	void waitForEvents(int timeoutMilliseconds) override;
	/** @brief Arms the application-side close. */
	void requestClose() override;

private:
	/** @brief xcb and Xlib state that must not appear in this header. */
	struct Impl;
	/** @brief Connection, atoms, event queues and pointer bookkeeping. */
	std::unique_ptr<Impl> impl_;
	/** @brief Clipboard adapter; created lazily by @ref clipboard. */
	std::unique_ptr<XcbClipboard> clipboard_;
	/** @brief Size, position, title and the mode flags. */
	WindowState state_;
};

}
#endif // SPHXCBWINDOW_HPP
