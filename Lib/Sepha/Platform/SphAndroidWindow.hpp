#ifndef SPHANDROIDWINDOW_HPP
#define SPHANDROIDWINDOW_HPP
/**
 * @file SphAndroidWindow.hpp
 * @brief The Android backend.
 *
 * Android is the platform that breaks the shape of every other backend, and the code has to say so
 * rather than pretend otherwise: **the host owns the window**. There is no API a library can call
 * to create one - the surface belongs to an `Activity` (or to `android_native_app_glue`), it
 * arrives as an `ANativeWindow*`, it goes away when the activity is backgrounded, and it comes back
 * as a *different* pointer. Input does not arrive in a queue either: the activity receives
 * `AInputEvent`s from its own `onInputEvent` and forwards them.
 *
 * So this backend is constructed around a surface it is given, and its event loop is fed:
 *
 * @code
 * Sph::AndroidWindow window(aNativeWindow, descriptor);
 * // from the activity's input callback:
 * window.handleInputEvent(aInputEvent);
 * window.pollEvent(event);
 * @endcode
 *
 * @section sph_android_window_lifecycle What the host must do
 *
 * - **Construction**: pass the `ANativeWindow*` from `surfaceCreated`. The backend acquires its own
 *   reference, so the host may release its own afterwards.
 * - **Surface loss**: `surfaceDestroyed` means the drawable is gone. Destroy the window (or keep it
 *   for bookkeeping only, which reports `isValid() == false` after @ref Sph::AndroidWindow::invalidate).
 * - **Configuration changes**: a rotation or resize arrives as a new `ANativeWindow`; that is a new
 *   window, because the descriptor a renderer was built from names the old one.
 *
 * @section sph_android_window_no_manager What cannot be honoured
 *
 * An Android window is the activity's surface: it cannot be moved, resized independently, hidden or
 * made fullscreen by the application. Those calls are recorded in the state (so `clientSize()` and
 * `isFullscreen()` answer what the host asked for) and otherwise do nothing, which the module README
 * records as a deliberate gap rather than a bug.
 *
 * @note **Not compiled on this repository's build host.** `Sepha.pro` adds this file inside an
 *       `android` scope, and building it needs the NDK.
 */
#include <Sepha/Platform/SphWindowState.hpp>
#include <Sepha/SphWindow.hpp>
#include <Sepha/Platform/SphClipboard.hpp>
#include <deque>
#include <functional>
#include <memory>

namespace Sph {

class AndroidClipboard;

/** @brief A window wrapped around the surface an Android activity owns. */
class MH_SEPHA_API AndroidWindow final : public Window
{
public:
	/**
	 * @brief Acquires @p nativeWindow and records @p descriptor.
	 * @param nativeWindow The activity's `ANativeWindow*`, as a bare pointer so this header needs
	 *        no NDK type.
	 * @param descriptor Size, title and mode the window starts with.
	 * @throws std::runtime_error When @p nativeWindow is null.
	 */
	AndroidWindow(void* nativeWindow, const WindowDescriptor& descriptor);
	/** @brief Releases the surface reference and drops any queued events. */
	~AndroidWindow() override;

	AndroidWindow(const AndroidWindow&) = delete;
	AndroidWindow& operator=(const AndroidWindow&) = delete;
	AndroidWindow(AndroidWindow&&) = delete;
	AndroidWindow& operator=(AndroidWindow&&) = delete;

	/**
	 * @brief Translates one `AInputEvent` the host forwarded.
	 * @param inputEvent The activity's `AInputEvent*`, as a bare pointer.
	 *
	 * Called from the activity's input callback; it only queues translated events, so it is safe
	 * to call from the same thread the event loop runs on, which is what the Android input
	 * callback is.
	 */
	void handleInputEvent(const void* inputEvent);

	/** @brief Marks the surface as gone, after `surfaceDestroyed`. */
	void invalidate() noexcept;

	/** @brief Always `"android"`. */
	const char* backendName() const noexcept override;
	/** @brief Always @ref Kld::WindowSystem::Android. */
	Kld::WindowSystem system() const noexcept override;
	/** @brief True while the surface the activity gave us is alive. */
	bool isValid() const noexcept override;
	/** @brief The `ANativeWindow*` a Vulkan or EGL backend creates its surface from. */
	Kld::SystemWindowInfo nativeWindowInfo() const override;
	/** @brief Surface size in pixels. */
	Extent clientSize() const override;
	/** @brief The device density the host reported; `1.0` until it does. */
	WindowScale scale() const override;
	/**
	 * @brief Records the device density the activity reported.
	 * @param scale Density as a window scale; the device factor is normalised like any other.
	 *
	 * Android exposes no display density through the NDK surface, so the host passes the value
	 * from its own configuration and the window reports it from then on and queues a
	 * @ref Sph::WindowEventKind::ScaleChanged.
	 */
	void setScale(WindowScale scale);
	/** @brief Bookkeeping only: the activity's layout decides the size. */
	void resize(const Extent& size) override;
	/** @brief Always `{0, 0}`: the surface fills the activity. */
	Position position() const override;
	/** @brief Bookkeeping only. */
	void move(const Position& position) override;
	/** @brief Bookkeeping only: the activity's label is the title. */
	void setTitle(std::string_view title) override;
	/** @brief Bookkeeping only: the surface is visible while it exists. */
	void show() override;
	/** @brief Bookkeeping only. */
	void hide() override;
	/** @brief Whether the surface is alive and the host has not hidden it. */
	bool isVisible() const override;
	/** @brief Bookkeeping only: an activity is fullscreen by manifest, not by request. */
	void setFullscreen(bool fullscreen) override;
	/** @brief Whether fullscreen was the last mode requested. */
	bool isFullscreen() const override;
	/** @brief Bookkeeping only: the pointer belongs to the system. */
	void setCursorVisible(bool visible) override;
	/** @brief Gates the `TextEvent`s produced from `AKeyEvent`s. */
	void setTextInputEnabled(bool enabled) override;
	/** @brief Always false here: this backend has no input method wired up. */
	bool supportsTextComposition() const override;
	/** @brief Installs the host's native drag hook (Java startDragAndDrop). */
	void setNativeDragFunction(std::function<bool(const ClipboardPayload&, DragDropEffects)> function);
	bool beginNativeDrag(const ClipboardPayload& payload, DragDropEffects allowedEffects) override;
	/** @brief Host-bridge clipboard adapter, created on first use. */
	Clipboard* clipboard() override;
	/** @brief Bookkeeping only: Android has no NDK owner/modal window API. */
	void setOwner(Window* owner) override;
	Window* owner() const override;
	void setModal(bool modal) override;
	bool isModal() const override;
	/** @brief Queues an already-translated event for the next poll. */
	void injectEvent(const Event& event) override;
	/** @brief Drains one translated event. */
	bool pollEvent(Event& event) override;
	/** @brief Sleeps: Android has no event queue to wait on, the host forwards input. */
	void waitForEvents(int timeoutMilliseconds) override;
	/** @brief Queues one @ref EventKind::Quit, for the activity's back gesture. */
	void requestClose() override;

private:
	/** @brief The surface reference and the queued events. */
	struct Impl;
	/** @brief NDK state that must not appear in this header. */
	std::unique_ptr<Impl> impl_;
	/** @brief Clipboard adapter; created lazily by @ref clipboard. */
	std::unique_ptr<AndroidClipboard> clipboard_;
	std::function<bool(const ClipboardPayload&, DragDropEffects)> dragFunction_;
	/** @brief Size, position, title and the mode flags. */
	WindowState state_;
};

}
#endif // SPHANDROIDWINDOW_HPP
