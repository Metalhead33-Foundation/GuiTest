#ifndef SPHXCBWINDOW_HPP
#define SPHXCBWINDOW_HPP
/**
 * @file SphXcbWindow.hpp
 * @brief The X11 backend built on XCB.
 *
 * Same protocol as `SphX11Window`, different calls: every request returns a cookie and every
 * reply is waited for explicitly, nothing blocks behind Xlib's event queue, and the connection has
 * no process-wide state to share with anyone else.
 *
 * @section sph_xcb_window_why_xlib Why this backend still links libX11
 *
 * A `Kld::SystemWindowInfo` for X11 carries a `Display*`, because that is what GLX and
 * `VK_KHR_xlib_surface` take. An XCB connection is not a `Display*` and converting one into the
 * other is not a cast - so this backend opens an **Xlib connection on demand, for the renderer
 * only** (`nativeWindowInfo()`), and does all of its own work through XCB: window creation,
 * properties, the event loop, input and the pointer.
 *
 * The gain is real but bounded, and it is worth stating plainly: input and window management no
 * longer touch Xlib's global state (its display list, its error handler, its IO error handler);
 * the drawable still needs an Xlib connection to be rendered into. A backend that dropped Xlib
 * completely would need Kaldi to grow a `VK_KHR_xcb_surface` or an EGL-xcb path - which is a
 * Kaldi change, not a Sepha one, and is on the module TODO list.
 *
 * @section sph_xcb_window_scope What is deliberately missing
 *
 * The same gaps as the Xlib backend, for the same reasons: no XIM (so `setTextInputEnabled()` is
 * bookkeeping), text derived from the keysym rather than from a compose table, and fullscreen as
 * an EWMH request that only a real window manager answers.
 *
 * @note This header includes no `<xcb/xcb.h>` and holds no xcb type, so `<xcb/xcb.h>`'s `Bool`,
 *       `True`, `False` and the rest stay out of every translation unit that includes
 *       `Sepha/SphWindow.hpp`.
 */
#include <Sepha/Platform/SphWindowState.hpp>
#include <Sepha/SphWindow.hpp>
#include <memory>

namespace Sph {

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
	/** @brief The `Display*` (opened on demand) and the XID. */
	Kld::SystemWindowInfo nativeWindowInfo() const override;
	/** @brief Client size, from a geometry round trip. */
	Extent clientSize() const override;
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
	/** @brief Creates a 1x1 blank cursor and selects it, or restores the default. */
	void setCursorVisible(bool visible) override;
	/** @brief Bookkeeping only: composition is not wired up yet. */
	void setTextInputEnabled(bool enabled) override;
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
	/** @brief Size, position, title and the mode flags. */
	WindowState state_;
};

}
#endif // SPHXCBWINDOW_HPP
