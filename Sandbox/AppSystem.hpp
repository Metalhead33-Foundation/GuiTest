#ifndef APPSYSTEM_HPP
#define APPSYSTEM_HPP
/**
 * @file AppSystem.hpp
 * @brief The application shell: one window, one event loop, one clock.
 *
 * Everything here used to be an SDL binding - an `SDL_Window`, a `SDL_PollEvent` switch over 34
 * event types, and a hand-written translation from `SDL_SysWMinfo` to the descriptor Kaldi reads.
 * The window is a `Sph::Window` now, so the descriptor comes from the object that created the
 * drawable (`Sph::Window::nativeWindowInfo()`), the event vocabulary is Sepha's, and this class
 * is only the loop that drains it.
 *
 * @section appsystem_handlers What a subclass has to answer
 *
 * Eight required callbacks, plus optional touch, gamepad and gesture hooks with default no-op
 * implementations. Sepha models keys, committed text, IME pre-edit, pointer motion, buttons, the
 * wheel, drag-and-drop, touch, gamepad, gestures and the window's own state changes; the optional
 * hooks let a host opt in without forcing every application to grow empty handlers.
 *
 * @section appsystem_clock The clock
 *
 * The loop is variable rate and measures itself. `AppSystem::deltaTime` is the wall-clock length of
 * the frame being processed, clamped to `AppSystem::maxDeltaSeconds`, and it is handed to both
 * `AppSystem::updateLogic` and `AppSystem::render` so nothing has to re-derive it or guess a tick
 * rate.
 */
#include <Kaldi/KldNativeWindow.hpp>
#include <Sepha/SphWindow.hpp>
#include <chrono>
#include <memory>
#include <string>
#include <glm/glm.hpp>

class AppSystem
{
public:
	/** @brief The window this application owns; never null, but maybe not native. */
	typedef std::unique_ptr<Sph::Window> uWindow;
private:
	AppSystem(const AppSystem& cpy) = delete; // Disable copy constructor
	AppSystem& operator=(const AppSystem& cpy) = delete; // Disable copy assignment operator
protected:
	uWindow window;
	/**
	 * @brief Native handles of @ref window, read once from the window itself.
	 *
	 * This is the descriptor a Kaldi backend is created from. It used to be translated here from
	 * whatever window-manager struct the windowing library produced, because that library was
	 * the only thing that knew; Sepha's window *is* the producer, so this is a copy of
	 * `window->nativeWindowInfo()` taken while the window is alive and borrowed by the renderer
	 * exactly as before.
	 */
	Kld::SystemWindowInfo windowInfo {};
	virtual void initialize() = 0;
	/**
	 * @brief Advances the simulation by one frame.
	 * @param deltaSeconds Wall-clock time the previous frame took, already clamped.
	 *
	 * The tick is *variable*: a frame that took 33 ms advances everything that
	 * accumulates (a caret blink, a fade, an animation) by twice what a 16 ms frame
	 * does, so the playground runs at the same speed on a slow machine as on a fast
	 * one instead of running at half speed. @ref deltaTime is the same value, for a
	 * subclass that wants it during @ref render as well.
	 */
	virtual void updateLogic(float deltaSeconds) = 0;
	/** @brief Draws one frame; @p deltaSeconds is the same value @ref updateLogic got. */
	virtual void render(float deltaSeconds) = 0;
	// ── Input callbacks. One per thing Sepha models, and nothing else. ──
	/** @brief A key was pressed or released; @c code is named or @c character carries the key. */
	virtual void handleKeyboardEvent(const Sph::KeyEvent& event) = 0;
	/** @brief The pointer moved, in client pixels. */
	virtual void handleMouseMotionEvent(const Sph::MouseMoveEvent& event) = 0;
	/** @brief A pointer button was pressed or released, with the modifiers held. */
	virtual void handleMouseButtonEvent(const Sph::MouseButtonEvent& event) = 0;
	/** @brief The wheel turned; a precise device reports fractions of a notch. */
	virtual void handleMouseWheelEvent(const Sph::MouseWheelEvent& event) = 0;
	/** @brief Committed text arrived - what an editor inserts. */
	virtual void handleTextInputEvent(const Sph::TextEvent& event) = 0;
	/** @brief An input method is composing; the text has not been committed yet. */
	virtual void handleTextEditingEvent(const Sph::TextEditingEvent& event) = 0;
	/** @brief The window was resized, moved, focused, uncovered or iconified. */
	virtual void handleWindowEvent(const Sph::WindowEvent& event) = 0;
	/**
	 * @brief The window asked to be closed - its close box, or @ref Sph::Window::requestClose.
	 *
	 * No payload: what "close" means is the application's decision, and the only thing the
	 * window knows is that the loop should stop.
	 */
	virtual void handleQuitEvent() = 0;
	/** @brief A touch point changed; default ignores it. */
	virtual void handleTouchEvent(const Sph::TouchEvent&) {}
	/** @brief A gamepad button changed; default ignores it. */
	virtual void handleGamepadButtonEvent(const Sph::GamepadButtonEvent&) {}
	/** @brief A gamepad axis moved; default ignores it. */
	virtual void handleGamepadAxisEvent(const Sph::GamepadAxisEvent&) {}
	/** @brief A platform gesture was recognised; default ignores it. */
	virtual void handleGestureEvent(const Sph::GestureEvent&) {}
	/**
	 * @brief Drains the window's event queue, dispatching every event it holds.
	 * @return False when a quit was handled, so the loop should stop.
	 *
	 * Exposed to subclasses because it is the *only* way an event reaches the callbacks. A
	 * scripted run can therefore `Sph::Window::injectEvent()` a synthetic event and then call
	 * this, which is what makes a headless step prove the real dispatch path instead of a
	 * parallel one beside it.
	 */
	bool drainEvents();
	/** @brief Applies one event to the matching callback. */
	void dispatchEvent(const Sph::Event& event);
	/**
	 * @brief Wall-clock length of the frame being processed, in seconds.
	 *
	 * Clamped to @ref maxDeltaSeconds so that a stall - a breakpoint, a debugger pause, a
	 * swapped-out process - cannot teleport an animated value. A frame that really did take
	 * longer than that is indistinguishable from a hitch, and pretending otherwise makes the
	 * first frame after a pause jump.
	 */
	float deltaTime = 0.0f;
	/** @brief Upper bound @ref deltaTime is clamped to, in seconds (a quarter of a second). */
	static constexpr float maxDeltaSeconds = 0.25f;
	/** @brief Asks the window to report a quit on the next poll. */
	void requestQuit() { if (window) window->requestClose(); }
	/** @brief Shows or hides the window system's pointer; a host drawing its own hides it. */
	void setSystemCursorVisible(bool visible) { if (window) window->setCursorVisible(visible); }
	/** @brief Turns platform text composition on or off for the window. */
	void setTextInputEnabled(bool enabled) { if (window) window->setTextInputEnabled(enabled); }
	/** @brief Current client size in pixels, or `{0, 0}` when there is no drawable. */
	Sph::Extent clientSize() const { return window ? window->clientSize() : Sph::Extent {}; }
	/** @brief Enters or leaves fullscreen; a no-op without a drawable. */
	void setFullscreen(bool fullscreen) { if (window) window->setFullscreen(fullscreen); }
public:
	// Regular constructors
	virtual ~AppSystem() = default;
	/**
	 * @brief Creates the application's window.
	 * @param title Caption the window manager shows; copied.
	 * @param offsetX Screen position; a negative value asks the system to place it.
	 * @param offsetY Screen position; a negative value asks the system to place it.
	 * @param width Initial client width in pixels.
	 * @param height Initial client height in pixels.
	 * @param fullscreen Create the window fullscreen.
	 *
	 * The window is created through `Sph::createWindow`, which never returns null: a build with
	 * no backend, or a session with no display, gets a window that reports `isValid() == false`
	 * and the application still runs. That is what makes the playground usable on a build
	 * machine, where "no drawable" is the normal case rather than an error.
	 */
	AppSystem(const std::string& title, int offsetX, int offsetY, int width, int height,
			  bool fullscreen);
	void run();
	const int width, height;
};

#endif // APPSYSTEM_HPP
