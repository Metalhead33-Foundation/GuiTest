#ifndef SPHWIN32WINDOW_HPP
#define SPHWIN32WINDOW_HPP
/**
 * @file SphWin32Window.hpp
 * @brief The Win32 backend.
 *
 * Win32 gives a window one entry point - the `WNDPROC` callback - and everything else follows
 * from it: the messages that arrive there become Sepha's events, the styles set on the window
 * decide whether it is borderless, and the `HWND` plus its `HINSTANCE` are exactly the pair
 * Direct3D, WGL and `VK_KHR_win32_surface` ask for.
 *
 * @section sph_win32_window_text Text input arrives as WM_CHAR
 *
 * Unlike the X11 backends, Win32 does the key-to-text conversion itself: `WM_KEYDOWN` carries a
 * virtual key and `WM_CHAR` carries the character the keyboard layout produced, dead keys and IME
 * results included. Using both is what a native application does, so this backend does too: the
 * virtual key becomes a @ref Sph::KeyEvent, the character becomes a @ref Sph::TextEvent, and
 * `setTextInputEnabled()` decides whether the second one is delivered at all.
 *
 * @note **Not compiled on this repository's build host.** `Sepha.pro` only adds this backend inside
 *       a `win32` scope, so it is reviewed rather than built here - the same status the Direct3D
 *       backends have.
 */
#include <Sepha/Platform/SphWindowState.hpp>
#include <Sepha/SphWindow.hpp>
#include <memory>

namespace Sph {

class Win32Clipboard;

/** @brief A window driven by the Win32 message loop. */
class MH_SEPHA_API Win32Window final : public Window
{
public:
	/**
	 * @brief Registers the window class (once per process) and creates the window.
	 * @param descriptor Size, position, title and mode to create it with.
	 * @throws std::runtime_error When the class cannot be registered or the window cannot be
	 *         created.
	 */
	explicit Win32Window(const WindowDescriptor& descriptor);
	/** @brief Destroys the window. */
	~Win32Window() override;

	Win32Window(const Win32Window&) = delete;
	Win32Window& operator=(const Win32Window&) = delete;
	Win32Window(Win32Window&&) = delete;
	Win32Window& operator=(Win32Window&&) = delete;

	/** @brief Always `"win32"`. */
	const char* backendName() const noexcept override;
	/** @brief Always @ref Kld::WindowSystem::Windows. */
	Kld::WindowSystem system() const noexcept override;
	/** @brief True once the `HWND` exists. */
	bool isValid() const noexcept override;
	/** @brief The `HINSTANCE` as the display handle and the `HWND` as the drawable. */
	Kld::SystemWindowInfo nativeWindowInfo() const override;
	/** @brief Client area size, from `GetClientRect`. */
	Extent clientSize() const override;
	/** @brief The window's DPI over 96, and the text multiplier the host last set. */
	WindowScale scale() const override;
	/** @brief Resizes the client area with `SetWindowPos`. */
	void resize(const Extent& size) override;
	/** @brief Client origin in screen coordinates. */
	Position position() const override;
	/** @brief Moves the window with `SetWindowPos`. */
	void move(const Position& position) override;
	/** @brief Sets the caption with `SetWindowTextW`. */
	void setTitle(std::string_view title) override;
	/** @brief Shows and activates the window. */
	void show() override;
	/** @brief Hides the window. */
	void hide() override;
	/** @brief Whether the window is visible. */
	bool isVisible() const override;
	/** @brief Toggles a borderless, monitor-covering window. */
	void setFullscreen(bool fullscreen) override;
	/** @brief Whether fullscreen was the last mode requested. */
	bool isFullscreen() const override;
	/** @brief Answers `WM_SETCURSOR` with the arrow or with nothing at all. */
	void setCursorVisible(bool visible) override;
	/** @brief Enables or suppresses `WM_CHAR` to text translation. */
	void setTextInputEnabled(bool enabled) override;
	/** @brief Always false here: this backend has no input method wired up. */
	bool supportsTextComposition() const override;
	/** @brief The Win32 clipboard adapter, created on first use. */
	Clipboard* clipboard() override;
	/** @brief Runs an OLE `DoDragDrop` drag of @p payload. */
	bool beginNativeDrag(const ClipboardPayload& payload, DragDropEffects allowedEffects) override;
	/** @brief Sets or clears `GWLP_HWNDPARENT`. */
	void setOwner(Window* owner) override;
	Window* owner() const override;
	/** @brief Disables the owner while modal through `EnableWindow`. */
	void setModal(bool modal) override;
	bool isModal() const override;
	/** @brief Queues an already-translated event for the next poll. */
	void injectEvent(const Event& event) override;
	/** @brief Pumps the message queue and translates one message. */
	bool pollEvent(Event& event) override;
	/** @brief Waits for a message with `MsgWaitForMultipleObjects`. */
	void waitForEvents(int timeoutMilliseconds) override;
	/** @brief Posts `WM_CLOSE` to itself, which produces @ref EventKind::Quit. */
	void requestClose() override;

private:
	/** @brief Win32 handles and message state that must not appear in this header. */
	struct Impl;
	/** @brief `HWND`, `HINSTANCE`, the saved windowed rect and the translated-event queue. */
	std::unique_ptr<Impl> impl_;
	/** @brief Clipboard adapter; created lazily by @ref clipboard. */
	std::unique_ptr<Win32Clipboard> clipboard_;
	/** @brief Size, position, title and the mode flags. */
	WindowState state_;
};

}
#endif // SPHWIN32WINDOW_HPP
