#ifndef SPHNULLWINDOW_HPP
#define SPHNULLWINDOW_HPP
/**
 * @file SphNullWindow.hpp
 * @brief The window that exists everywhere and draws nowhere.
 *
 * `NullWindow` implements the whole @ref Sph::Window contract without touching a windowing system: it
 * records what it is told, reports the size it was created with, and produces no events of its
 * own. It is what `Sph::createWindow()` falls back to on a host with no native backend, and what
 * a host asks for *deliberately* when it wants the application to run without a window - a
 * headless capture, a server build, a unit test that drives the parts of the application that do
 * not need a drawable.
 *
 * @section sph_null_window_contract What it answers
 *
 * | Question | Answer |
 * |---|---|
 * | `backendName()` | `"null"` |
 * | `system()` | `Kld::WindowSystem::Unknown` |
 * | `isValid()` | @c false - there is no window, and that is the honest answer |
 * | `nativeWindowInfo()` | a default descriptor, so `usable()` is @c false and no backend can be built from it |
 * | `clientSize()` / `position()` | what the descriptor asked for, then whatever the host set |
 * | `scale()` | `{1.0, 1.0}` - there is no display to ask |
 * | `pollEvent()` | @c false, except one @ref Sph::EventKind::Quit after @ref Sph::NullWindow::requestClose |
 * | `waitForEvents()` | returns immediately |
 *
 * @note `waitForEvents()` deliberately does not sleep. A headless host paces itself from its own
 *       clock - a scripted run wants the next frame now, not in 16 ms - so a null window that
 *       slept would make every headless run real-time for no reason. A host that genuinely wants
 *       to idle waits itself.
 *
 * @note `injectEvent()` queues a synthetic event and `pollEvent()` drains it, so the headless
 *       step format and `Sph::InputScript` drive the real event loop through this window rather
 *       than calling handlers directly.
 */
#include <Sepha/Platform/SphWindowState.hpp>
#include <deque>
#include <Sepha/SphWindow.hpp>
#include <Sepha/Platform/SphClipboard.hpp>
#include <string>

namespace Sph {

/** @brief A window with no windowing system behind it. */
class MH_SEPHA_API NullWindow final : public Window
{
public:
	/**
	 * @brief Creates a window that records @p descriptor and owns no native resource.
	 * @param descriptor Size, position, title and mode the window starts with.
	 */
	explicit NullWindow(const WindowDescriptor& descriptor);

	/** @brief Always `"null"`. */
	const char* backendName() const noexcept override;
	/** @brief Always @ref Kld::WindowSystem::Unknown. */
	Kld::WindowSystem system() const noexcept override;
	/** @brief Always @c false: no native window exists. */
	bool isValid() const noexcept override;
	/** @brief A default descriptor, so `usable()` is @c false. */
	Kld::SystemWindowInfo nativeWindowInfo() const override;
	/** @brief The size the host last asked for. */
	Extent clientSize() const override;
	/** @brief Records @p size and, on a visible window, forgets nothing else. */
	void resize(const Extent& size) override;
	/** @brief The position the host last asked for. */
	Position position() const override;
	/** @brief Records @p position. */
	void move(const Position& position) override;
	/** @brief Copies @p title into the window. */
	void setTitle(std::string_view title) override;
	/** @brief Marks the window visible. */
	void show() override;
	/** @brief Marks the window hidden. */
	void hide() override;
	/** @brief Whether @ref show was the last visibility call. */
	bool isVisible() const override;
	/** @brief Records the mode; nothing changes size, because nothing is drawn. */
	void setFullscreen(bool fullscreen) override;
	/** @brief Whether fullscreen was the last mode asked for. */
	bool isFullscreen() const override;
	/** @brief Records the requested fullscreen mode and updates @ref isFullscreen. */
	void setFullscreenMode(FullscreenMode mode) override;
	/** @brief Returns the fullscreen mode last requested. */
	FullscreenMode fullscreenMode() const override;
	/** @brief Records the request; there is no pointer to hide. */
	void setCursorVisible(bool visible) override;
	/** @brief Records the selected cursor shape. */
	void setCursorShape(PointerCursorShape shape) override;
	/** @brief Returns the cursor shape last recorded. */
	PointerCursorShape cursorShape() const override;
	/** @brief Validates and records custom cursor dimensions and clamped hotspot. */
	bool setCustomCursor(const CursorBitmap& bitmap) override;
	/** @brief Clears the recorded custom cursor. */
	void clearCustomCursor() override;
	/** @brief True while a custom cursor is recorded. */
	bool hasCustomCursor() const override;
	/** @brief Dimensions of the last accepted custom cursor bitmap. */
	Extent customCursorSize() const noexcept { return state_.customCursorSize; }
	/** @brief Clamped hotspot of the last accepted custom cursor bitmap. */
	Position customCursorHotspot() const noexcept { return state_.customCursorHotspot; }
	/** @brief Records the relative pointer request for headless verification. */
	void setRelativePointerMode(bool enabled) override;
	/** @brief True while relative pointer mode was last requested. */
	bool isRelativePointerMode() const override;
	/** @brief Records the request; there is no input method to notify. */
	void setTextInputEnabled(bool enabled) override;
	/** @brief Always false here: this backend has no input method wired up. */
	bool supportsTextComposition() const override;
	/** @brief Records @p cursor so a host/test can read back the candidate-window anchor. */
	void setTextInputCursor(const TextInputCursor& cursor) override;
	/** @brief The keyboard input language tag recorded in the window state. */
	std::string_view inputLanguage() const override;
	/** @brief Records @p owner so a host/test can read the ownership link back. */
	void setOwner(Window* owner) override;
	/** @brief The owner last recorded, or null. */
	Window* owner() const override;
	/** @brief Records the modality request; there is no native modality to apply. */
	void setModal(bool modal) override;
	/** @brief True when the host asked for a modal window. */
	bool isModal() const override;
	/** @brief Returns the recording clipboard adapter. */
	Clipboard* clipboard() override { return &clipboardService_; }
	/** @brief Records the native drag payload and allowed effects. */
	bool beginNativeDrag(const ClipboardPayload& payload, DragDropEffects allowedEffects) override;
	/** @brief Payload of the last @ref beginNativeDrag call. */
	[[nodiscard]] const ClipboardPayload& lastDragPayload() const noexcept { return dragPayload_; }
	/** @brief Allowed effects of the last @ref beginNativeDrag call. */
	[[nodiscard]] DragDropEffects lastDragAllowed() const noexcept { return dragAllowed_; }
	/** @brief True while the last native drag is still active. */
	[[nodiscard]] bool nativeDragActive() const noexcept { return nativeDragActive_; }
	/** @brief Queues an already-translated event for the next poll. */
	void injectEvent(const Event& event) override;
	/** @brief Reports one @ref EventKind::Quit after @ref requestClose, then @c false. */
	bool pollEvent(Event& event) override;
	/** @brief Returns immediately; see the file block on why it does not sleep. */
	void waitForEvents(int timeoutMilliseconds) override;
	/** @brief Arms the single @ref EventKind::Quit that @ref pollEvent reports next. */
	void requestClose() override;

	/** @brief The title the window currently holds. */
	const std::string& title() const noexcept { return state_.title; }
	/** @brief Whether the pointer was last asked to be visible. */
	bool isCursorVisible() const noexcept { return state_.cursorVisible; }
	/** @brief Whether platform text input was last asked to be on. */
	bool isTextInputEnabled() const noexcept { return state_.textInputEnabled; }
	/** @brief The composition cursor the host last reported. */
	const TextInputCursor& textInputCursor() const noexcept { return state_.textInputCursor; }
	/** @brief Records the keyboard input language tag; see @ref Window::inputLanguage. */
	void setInputLanguage(std::string_view language);

private:
	/** @brief Size, position, title and the mode flags, shared with every backend. */
	WindowState state_;
	/**
	 * @brief Events a host injected, waiting for the next poll.
	 *
	 * A null window has no system to ask, so this queue is the only source it has - which
	 * makes it the one backend where `injectEvent()` is the whole event stream rather than
	 * a scripted overlay on a real one.
	 */
	std::deque<Event> ready_;
	NullClipboard clipboardService_;
	ClipboardPayload dragPayload_;
	DragDropEffects dragAllowed_ = 0;
	bool nativeDragActive_ = false;
};

}
#endif // SPHNULLWINDOW_HPP
