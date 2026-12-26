#ifndef SPHX11WINDOW_HPP
#define SPHX11WINDOW_HPP
/**
 * @file SphX11Window.hpp
 * @brief The X11 backend built on Xlib.
 *
 * This is the backend that hands Kaldi exactly what its own X11 code already expects: a
 * `Display*` and a `Window`, the pair `GlxContext` and `VK_KHR_xlib_surface` take. It is
 * therefore the shortest path from "the host has a window" to "a backend renders into it".
 *
 * @section sph_x11_window_why Why both Xlib and XCB exist
 *
 * `SphXcbWindow` drives the same protocol through `libxcb`. They are separate backends rather
 * than one, because the APIs are genuinely different (a synchronous call versus a cookie you
 * wait for), they have separate development packages, and a host may be built with one and not
 * the other. What they must *not* do is disagree about what an event means, so everything
 * protocol-level - the keysym table, the modifier masks, the text encoding - lives once in
 * `SphX11Keysyms.hpp` and both include it.
 *
 * The factory prefers XCB and falls back to this one; see `SphWindowFactory.hpp`.
 *
 * @section sph_x11_window_scope Input and composition
 *
 * - **XIM plus compose fallback.** When the session offers an input method, `XOpenIM`/`XCreateIC`
 *   supplies pre-edit and committed text; otherwise `xkbcommon-compose` handles dead-key sequences
 *   through the same `TextEditingEvent`/`TextEvent` pair.
 * - **No second connection.** Unlike the XCB backend, this one needs no extra display: Xlib *is*
 *   the connection.
 * - **Text encoding** uses the shared `SphX11Keysyms.hpp` table for the character/keysym mapping
 *   and `Xutf8LookupString` only while an XIM context owns the key.
 *
 * @note The header includes no Xlib header and holds no Xlib type. A `sepX11` window is the only
 *       thing in a translation unit that needs `<X11/Xlib.h>`, which keeps Xlib's `None`, `Bool`,
 *       `Status` and `Success` macros out of every file that includes `Sepha/SphWindow.hpp`.
 */
#include <Sepha/Platform/SphWindowState.hpp>
#include <Sepha/SphWindow.hpp>
#include <memory>

/** @brief Xlib's `Display`, so this header needs no `<X11/Xlib.h>`. */
struct _XDisplay;

namespace Sph {

class X11Clipboard;

/**
 * @brief An X11 window driven through Xlib.
 *
 * Construction throws when the display cannot be opened or the window cannot be created; the
 * factory turns that into the null-window fallback, and a host that wants the reason can call
 * `Sph::createNativeWindow()` itself.
 */
class MH_SEPHA_API X11Window final : public Window
{
public:
	/**
	 * @brief Opens the display and creates the window.
	 * @param descriptor Size, position, title and mode to create it with.
	 * @throws std::runtime_error When the display cannot be opened, the window cannot be created,
	 *         or the window manager atoms cannot be interned.
	 */
	explicit X11Window(const WindowDescriptor& descriptor);
	/** @brief Destroys the window and closes the display. */
	~X11Window() override;

	X11Window(const X11Window&) = delete;
	X11Window& operator=(const X11Window&) = delete;
	X11Window(X11Window&&) = delete;
	X11Window& operator=(X11Window&&) = delete;

	/** @brief Always `"x11"`. */
	const char* backendName() const noexcept override;
	/** @brief Always @ref Kld::WindowSystem::X11. */
	Kld::WindowSystem system() const noexcept override;
	/** @brief True once the window exists on the server. */
	bool isValid() const noexcept override;
	/** @brief The `Display*` and `Window` the renderer needs. */
	Kld::SystemWindowInfo nativeWindowInfo() const override;
	/** @brief Client size, as the server reports it. */
	Extent clientSize() const override;
	/** @brief The monitor-local scale (XRandR when available, otherwise `Xft.dpi`). */
	WindowScale scale() const override;
	/** @brief Asks the server to resize the client area. */
	void resize(const Extent& size) override;
	/** @brief Client origin, translated to root coordinates. */
	Position position() const override;
	/** @brief Asks the window manager to move the window. */
	void move(const Position& position) override;
	/** @brief Sets the ICCCM title and the EWMH `_NET_WM_NAME`. */
	void setTitle(std::string_view title) override;
	/** @brief Maps the window and flushes the request. */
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
	/** @brief Swaps in a 1x1 blank cursor, or restores the default one. */
	void setCursorVisible(bool visible) override;
	/** @brief Selects a standard Xcursor / cursorfont hardware cursor shape. */
	void setCursorShape(PointerCursorShape shape) override;
	/** @brief Returns the cursor shape last selected. */
	PointerCursorShape cursorShape() const override;
	/** @brief Installs a custom premultiplied RGBA8 hardware cursor via Xcursor. */
	bool setCustomCursor(const CursorBitmap& bitmap) override;
	/** @brief Clears any custom cursor and restores the active @ref PointerCursorShape. */
	void clearCustomCursor() override;
	/** @brief True while a custom hardware cursor is active. */
	bool hasCustomCursor() const override;
	void setRelativePointerMode(bool enabled) override;
	/** @brief True while relative pointer mode was last requested. */
	bool isRelativePointerMode() const override;
	/** @brief Toggles composition and moves the input-context focus with it. */
	void setTextInputEnabled(bool enabled) override;
	/** @brief True when XIM answered `XOpenIM` or a compose table is available. */
	bool supportsTextComposition() const override;
	/** @brief Updates the XIM candidate-window spot location. */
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
	/** @brief Waits on the display connection, then drains. */
	void waitForEvents(int timeoutMilliseconds) override;
	/** @brief Arms the application-side close. */
	void requestClose() override;

private:
	/** @brief Xlib state that must not appear in this header. */
	struct Impl;
	/** @brief Display, atoms, event queues and pointer bookkeeping. */
	std::unique_ptr<Impl> impl_;
	/** @brief Clipboard adapter; created lazily by @ref clipboard. */
	std::unique_ptr<X11Clipboard> clipboard_;
	/** @brief Size, position, title and the mode flags. */
	WindowState state_;
};

}
#endif // SPHX11WINDOW_HPP
