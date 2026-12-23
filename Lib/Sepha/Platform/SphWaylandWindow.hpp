#ifndef SPHWAYLANDWINDOW_HPP
#define SPHWAYLANDWINDOW_HPP
/**
 * @file SphWaylandWindow.hpp
 * @brief The Wayland backend.
 *
 * Wayland is the platform where the *client* does the work: there is no window manager to ask, so a
 * window is a `wl_surface` plus the roles the client attaches to it. This backend speaks the
 * `xdg-shell` protocol directly - `xdg_surface` for the surface role and the configure/acknowledge
 * cycle, `xdg_toplevel` for the title, the size and fullscreen - and `wl_seat` for input, with
 * `xkbcommon` turning the compositor's keymap into keysyms the way an X11 client would.
 *
 * @section sph_wayland_configure The configure cycle, and why `show()` is not one
 *
 * A Wayland surface is not visible until the client commits a buffer, and its size is not the
 * client's to pick: the compositor sends `xdg_toplevel.configure` with an extent, the client
 * acknowledges it, and only then does it have a frame to draw into. So the descriptor's size is a
 * *hint* (sent as min/max content size), the real size arrives as a `WindowEventKind::Resized`
 * event, and `show()`/`hide()` commit an empty buffer or unmap the surface
 * rather than doing anything the compositor would have to agree with.
 *
 * @section sph_wayland_egl The EGL wrapper
 *
 * `nativeWindowInfo()` fills `eglWindow` as well as `window`: EGL on Wayland wants a
 * `wl_egl_window` around the `wl_surface`, and that wrapper has to be resized whenever the
 * compositor reconfigures the surface. Creating it here - rather than in the renderer - is what
 * lets `Kld::WindowSystem::Wayland` describe a complete drawable in one struct.
 *
 * @note **Not validated.** `Sepha.pro` compiles this file when `wayland-client`, `wayland-egl`,
 *       `xkbcommon` and `wayland-protocols` are all present, which is the case on this repository's
 *       host - so it is *built* here - but there is no compositor to run it against on an X11
 *       machine, so its behaviour is reviewed rather than exercised. */
#include <Sepha/Platform/SphWindowState.hpp>
#include <Sepha/SphWindow.hpp>
#include <memory>

namespace Sph {

/** @brief A window driven by the `xdg-shell` Wayland protocol. */
class MH_SEPHA_API WaylandWindow final : public Window
{
public:
	/**
	 * @brief Connects to the compositor, binds the globals and creates the surface.
	 * @param descriptor Size (a hint), title and mode to create it with.
	 * @throws std::runtime_error When there is no compositor, a required global is missing, or the
	 *         `wl_egl_window` cannot be created.
	 */
	explicit WaylandWindow(const WindowDescriptor& descriptor);
	/** @brief Destroys every protocol object and disconnects. */
	~WaylandWindow() override;

	WaylandWindow(const WaylandWindow&) = delete;
	WaylandWindow& operator=(const WaylandWindow&) = delete;
	WaylandWindow(WaylandWindow&&) = delete;
	WaylandWindow& operator=(WaylandWindow&&) = delete;

	/** @brief Always `"wayland"`. */
	const char* backendName() const noexcept override;
	/** @brief Always @ref Kld::WindowSystem::Wayland. */
	Kld::WindowSystem system() const noexcept override;
	/** @brief True once the compositor has configured the surface. */
	bool isValid() const noexcept override;
	/** @brief `wl_display*`, `wl_surface*` and the `wl_egl_window*` around it. */
	Kld::SystemWindowInfo nativeWindowInfo() const override;
	/** @brief Size the compositor last configured, in pixels. */
	Extent clientSize() const override;
	/** @brief The entered output's integer scale or the compositor's fractional preferred scale. */
	WindowScale scale() const override;
	/** @brief Asks for a new size through `xdg_toplevel.set_min_size`/`set_max_size`. */
	void resize(const Extent& size) override;
	/** @brief Always `{0, 0}`: a Wayland client does not know where it is. */
	Position position() const override;
	/** @brief Bookkeeping only: a compositor places windows, not the client. */
	void move(const Position& position) override;
	/** @brief Sets the toplevel title. */
	void setTitle(std::string_view title) override;
	/** @brief Commits the surface so the compositor maps it. */
	void show() override;
	/** @brief Attaches a null buffer and commits, which unmaps the surface. */
	void hide() override;
	/** @brief Whether the surface is mapped and not hidden. */
	bool isVisible() const override;
	/** @brief Asks the compositor for fullscreen through `xdg_toplevel`. */
	void setFullscreen(bool fullscreen) override;
	/** @brief Whether fullscreen was the last mode requested. */
	bool isFullscreen() const override;
	/** @brief Bookkeeping only: the cursor is the compositor's, chosen by the toolkit. */
	void setCursorVisible(bool visible) override;
	/** @brief Gates @ref TextEvent delivery. */
	void setTextInputEnabled(bool enabled) override;
	/** @brief True when the compositor offered `zwp_text_input_v3` (the IM is the compositor's). */
	bool supportsTextComposition() const override;
	/** @brief Starts a Wayland data-device drag of @p payload using the last input serial. */
	bool beginNativeDrag(const ClipboardPayload& payload, DragDropEffects allowedEffects) override;
	/** @brief The data-device selection adapter (`wl_data_device.set_selection` / `wl_data_offer`). */
	Clipboard* clipboard() override;
	/** @brief Places the input method's candidate window next to the caret (`zwp_text_input_v3`). */
	void setTextInputCursor(const TextInputCursor& cursor) override;
	/** @brief Sets or clears the parent toplevel (`xdg_toplevel.set_parent`). */
	void setOwner(Window* owner) override;
	Window* owner() const override;
	/** @brief Records modality; xdg-shell has no modal request, so only the flag changes. */
	void setModal(bool modal) override;
	bool isModal() const override;
	/** @brief Queues an already-translated event for the next poll. */
	void injectEvent(const Event& event) override;
	/** @brief Dispatches pending protocol events and drains one translated event. */
	bool pollEvent(Event& event) override;
	/** @brief Waits on the connection socket, then dispatches. */
	void waitForEvents(int timeoutMilliseconds) override;
	/** @brief Requests a close through `xdg_toplevel.close`, which also produces the event. */
	void requestClose() override;

private:
	/** @brief The `Clipboard` adapter over the data-device selection. */
	class WaylandClipboard;
	/** @brief Protocol objects, the xkb state and the event queue. */
	struct Impl;
	/** @brief Wayland and xkbcommon state that must not appear in this header. */
	std::unique_ptr<Impl> impl_;
	/** @brief The clipboard adapter, created on first @ref clipboard() call. */
	std::unique_ptr<Clipboard> clipboard_;
	/** @brief Size, position, title and the mode flags. */
	WindowState state_;
};

}
#endif // SPHWAYLANDWINDOW_HPP
