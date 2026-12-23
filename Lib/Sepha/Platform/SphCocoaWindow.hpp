#ifndef SPHCOCOAWINDOW_HPP
#define SPHCOCOAWINDOW_HPP
/**
 * @file SphCocoaWindow.hpp
 * @brief The macOS backend, built on `NSWindow` and `NSEvent`.
 *
 * Cocoa is the platform where a window and its input are the same object graph: the window owns a
 * content view, the view is in the responder chain, and events arrive at whichever object is first
 * responder. This backend keeps that edge out of the C++ interface by installing one **local event
 * monitor** (`+[NSEvent addLocalMonitorForEventsMatchingMask:handler:]`) and translating the events
 * whose window is its own; the monitor is a document-wide hook that needs no view subclass and no
 * change to the host's responder chain.
 *
 * @section sph_cocoa_window_units Points, pixels and the backing store
 *
 * AppKit measures in *points*, a renderer in *pixels*, and on a Retina display they differ by the
 * backing scale factor. `clientSize()` therefore answers in pixels (`convertRectToBacking`), which
 * is what `Kld::SystemWindowInfo`'s consumers configure themselves with, while the descriptor's
 * request is converted the other way around so that a caller asking for 1280x720 pixels gets them.
 *
 * @section sph_cocoa_window_text Text input
 *
 * `NSEvent.characters` is already the composed string for the current input source, so it is what
 * becomes a @ref Sph::TextEvent - dead keys and IME results included - and `charactersIgnoringModifiers`
 * supplies the chord character. Command is carried in the `Super` modifier bit, because on macOS
 * that is what a shortcut is spelled with.
 *
 * @note **Not compiled on this repository's build host.** `Sepha.pro` adds this file inside a
 *       `macx` scope only, so it is reviewed rather than built.
 */
#include <Sepha/Platform/SphWindowState.hpp>
#include <Sepha/SphWindow.hpp>
#include <memory>

namespace Sph {

class CocoaClipboard;

/** @brief A window driven by an AppKit event monitor. */
class MH_SEPHA_API CocoaWindow final : public Window
{
public:
	/**
	 * @brief Brings up `NSApplication` and creates the window.
	 * @param descriptor Size (in pixels), position, title and mode to create it with.
	 * @throws std::runtime_error When the window cannot be created.
	 */
	explicit CocoaWindow(const WindowDescriptor& descriptor);
	/** @brief Closes the window and removes the event monitor. */
	~CocoaWindow() override;

	CocoaWindow(const CocoaWindow&) = delete;
	CocoaWindow& operator=(const CocoaWindow&) = delete;
	CocoaWindow(CocoaWindow&&) = delete;
	CocoaWindow& operator=(CocoaWindow&&) = delete;

	/** @brief Always `"cocoa"`. */
	const char* backendName() const noexcept override;
	/** @brief Always @ref Kld::WindowSystem::Cocoa. */
	Kld::WindowSystem system() const noexcept override;
	/** @brief True once the `NSWindow` exists. */
	bool isValid() const noexcept override;
	/**
	 * @brief The `NSWindow*` as the drawable.
	 *
	 * The handle is supplied exactly as on every other backend, and `usable()` says so. Whether
	 * any *renderer* can use it is the renderer's answer, not this layer's: Kaldi has no Cocoa
	 * path yet (`VkPlatform::surfaceExtensionName` returns null for
	 * @ref Kld::WindowSystem::Cocoa), so it refuses at the point of use with its own message. That
	 * is the separation this module exists for - a window that knows what a Metal backend is would
	 * be the coupling we removed.
	 */
	Kld::SystemWindowInfo nativeWindowInfo() const override;
	/** @brief Content size in pixels. */
	Extent clientSize() const override;
	/** @brief The window's backing scale factor and the text multiplier the host last set. */
	WindowScale scale() const override;
	/** @brief Resizes the content area (the size is in pixels). */
	void resize(const Extent& size) override;
	/** @brief Content origin in screen points. */
	Position position() const override;
	/** @brief Moves the window's top-left corner. */
	void move(const Position& position) override;
	/** @brief Sets the window title. */
	void setTitle(std::string_view title) override;
	/** @brief Orders the window front and makes it key. */
	void show() override;
	/** @brief Orders the window out. */
	void hide() override;
	/** @brief Whether the window is on screen. */
	bool isVisible() const override;
	/** @brief Enters or leaves AppKit's fullscreen space. */
	void setFullscreen(bool fullscreen) override;
	/** @brief Whether fullscreen was the last mode requested. */
	bool isFullscreen() const override;
	/** @brief Hides or restores the arrow cursor over the content area. */
	void setCursorVisible(bool visible) override;
	/** @brief Gates @ref Sph::TextEvent delivery, as on every other backend. */
	void setTextInputEnabled(bool enabled) override;
	/** @brief Moves the caret rectangle the input method anchors its candidate window to. */
	void setTextInputCursor(const TextInputCursor& cursor) override;
	/** @brief Always false here: this backend has no input method wired up. */
	bool supportsTextComposition() const override;
	/** @brief The Cocoa clipboard adapter, created on first use. */
	Clipboard* clipboard() override;
	/** @brief Starts an `NSDraggingSession` drag of @p payload from the content view. */
	bool beginNativeDrag(const ClipboardPayload& payload, DragDropEffects allowedEffects) override;
	/** @brief Attaches/detaches this window as a child of @p owner. */
	void setOwner(Window* owner) override;
	Window* owner() const override;
	/** @brief Presents the window as a sheet over its owner, or ends that sheet. */
	void setModal(bool modal) override;
	bool isModal() const override;
	/** @brief Queues an already-translated event for the next poll. */
	void injectEvent(const Event& event) override;
	/** @brief Drains the monitor's queue. */
	bool pollEvent(Event& event) override;
	/** @brief Pumps the run loop for at most @p timeoutMilliseconds. */
	void waitForEvents(int timeoutMilliseconds) override;
	/** @brief Closes the window, which produces @ref EventKind::Quit. */
	void requestClose() override;

private:
	/** @brief `NSWindow`, the monitor token and the event queue. */
	struct Impl;
	/** @brief AppKit state that must not appear in this header. */
	std::unique_ptr<Impl> impl_;
	/** @brief Clipboard adapter; created lazily by @ref clipboard. */
	std::unique_ptr<CocoaClipboard> clipboard_;
	/** @brief Size, position, title and the mode flags. */
	WindowState state_;
};

}
#endif // SPHCOCOAWINDOW_HPP
