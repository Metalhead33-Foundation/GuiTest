#ifndef SPHWINDOW_HPP
#define SPHWINDOW_HPP
/**
 * @file SphWindow.hpp
 * @brief The window contract every Sepha backend implements, and the input vocabulary it speaks.
 *
 * A window is the one thing an application cannot get from a graphics API. Something has to
 * create a drawable, own the surface the driver presents to, and turn the operating system's
 * events into a stream a game loop can drain. Sepha is that layer, and `Sph::Window` is its
 * whole contract: an abstract class with no state, no policy and no platform code. The
 * implementations live in `Sepha/Platform/` (`SphNullWindow` today, one per windowing system as
 * they land), and a host obtains one from `SphWindowFactory.hpp`.
 *
 * @section sph_window_kaldi The one Kaldi thing this module knows
 *
 * `nativeWindowInfo()` returns `Kld::SystemWindowInfo`, the tag-plus-handles descriptor defined
 * by `Kaldi/KldNativeWindow.hpp`. That header is header-only, so Sepha links no Kaldi library
 * and knows nothing about `Device`s, command queues or HAL versions: the window produces a
 * descriptor, Lotte passes that descriptor to whichever backend it loads, and the two halves
 * never meet.
 *
 * This is the reverse of the arrangement Sepha replaces. There, the windowing library produced
 * the descriptor and Kaldi interpreted it, which is why Kaldi depended on that library's header;
 * here the window *is* the producer, and a backend for a new system adds a `Sph::Window`
 * subclass, not a branch in Kaldi.
 *
 * @section sph_window_no_present Why there is no swapBuffers()
 *
 * A window owns a drawable, not a frame. Which call presents depends on what renders into it -
 * `GL::Context::swapBuffers()` for the GL family, the `Present`/`PresentSwapchain` commands for
 * Vulkan and Direct3D - and none of that is this module's business. A `Window` that presented
 * would have to know the graphics API, which is the coupling Sepha exists to remove.
 *
 * @section sph_window_keys_reuse What this vocabulary duplicates, and why that is allowed
 *
 * `Lotte::Gui::KeyCode`/`KeyEvent` already describe keys, so the obvious move is to hand those
 * out here instead of naming a second vocabulary. It cannot work: Lotte sits *above* Kaldi and
 * includes it, while Sepha sits below every consumer and must be usable without Lotte - either
 * direction of that include is a cycle in the layering (`docs/REUSE.md` §3.2, the layering
 * exception).
 *
 * | Need | Existing type | Why it cannot be used here |
 * |---|---|---|
 * | a named-key vocabulary | `Lotte::Gui::KeyCode` | lives above Kaldi; Sepha may not include Lotte |
 * | one key press event | `Lotte::Gui::KeyEvent` | same edge, and it is shaped for a widget |
 * | modifier bits | `Lotte::Gui::KeyModifiers` | same edge |
 *
 * The two vocabularies are therefore aligned rather than merged: identical modifier bit values,
 * the same `character` convention, and `Sph::KeyCode` a strict superset of the editing subset
 * Lotte names. A host that feeds Lotte writes one table lookup and makes no decisions
 * (`docs/REUSE.md` §1: the finding is written down instead of the duplicate being silent).
 *
 * @section sph_window_threading Threading
 *
 * A window belongs to the thread that created it. Every method, including `pollEvent()`, must be
 * called from that thread; the backends do not lock, because a window that is touched from two
 * threads is already a design error that a mutex would only hide. A host that renders on a
 * worker thread creates its window there.
 *
 * @note Input modelled here is what a GUI and a game loop consume: keys, committed text, IME
 *       pre-edit, pointer motion, buttons and the wheel, plus the window events a host must
 *       react to (resize, move, focus, close). Touch, gamepad, drag-and-drop and gesture input
 *       are not modelled yet - see the module TODO list, and note that the application this
 *       replaces has empty handlers for all of them.
 */
#include <Kaldi/KldNativeWindow.hpp>
#include <Sepha/SephaLib.hpp>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace Sph {

/** @brief Largest UTF-8 sequence a text event can carry, in bytes. */
inline constexpr std::size_t maxTextBytes = 32;

/** @brief Width and height of a drawable, in physical pixels. */
struct Extent {
	/** @brief Width in pixels. */
	int width = 0;
	/** @brief Height in pixels. */
	int height = 0;
};

/**
 * @brief Top-left corner of a window, in the windowing system's screen coordinates.
 *
 * A negative component means "let the system place the window", which is the only portable way
 * to ask for centring: every system centres differently and none of them guarantees it.
 */
struct Position {
	/** @brief Horizontal offset in screen pixels. */
	int x = -1;
	/** @brief Vertical offset in screen pixels. */
	int y = -1;
};

// ─────────────────────────────────────────────────────────────────────────────
// Input vocabulary
// ─────────────────────────────────────────────────────────────────────────────

/**
 * @brief A key with a name of its own.
 *
 * Printable characters do not travel through this enum - they arrive as @ref TextEvent, because
 * a key code cannot express a composed character, a dead key or an IME result. What remains is
 * the set a backend can name without knowing the layout: the editing keys, the arrows, the
 * function keys, the modifier keys and the locks. A printable key that is also a shortcut
 * (`Control+C`) reports the character it stands for through @ref KeyEvent::character.
 */
enum class KeyCode : std::uint16_t {
	Unknown,     /**< A key this layer does not name; a host ignores it. */
	Escape,      /**< Escape. */
	Enter,       /**< Return or the keypad's Enter. */
	Tab,         /**< Tab (a backend with `Shift` reports BackTab as Tab plus the modifier). */
	Backspace,   /**< Backspace. */
	Delete,      /**< Delete (forward delete). */
	Insert,      /**< Insert. */
	Home,        /**< Home. */
	End,         /**< End. */
	PageUp,      /**< Page up. */
	PageDown,    /**< Page down. */
	Left,        /**< Left arrow. */
	Right,       /**< Right arrow. */
	Up,          /**< Up arrow. */
	Down,        /**< Down arrow. */
	Space,       /**< Space; the one printable key that is also a dialog key. */
	F1,          /**< Function key 1. */
	F2,          /**< Function key 2. */
	F3,          /**< Function key 3. */
	F4,          /**< Function key 4. */
	F5,          /**< Function key 5. */
	F6,          /**< Function key 6. */
	F7,          /**< Function key 7. */
	F8,          /**< Function key 8. */
	F9,          /**< Function key 9. */
	F10,         /**< Function key 10. */
	F11,         /**< Function key 11. */
	F12,         /**< Function key 12. */
	LeftShift,   /**< The left Shift key itself. */
	RightShift,  /**< The right Shift key itself. */
	LeftControl, /**< The left Control key itself. */
	RightControl,/**< The right Control key itself. */
	LeftAlt,     /**< The left Alt (Option) key itself. */
	RightAlt,    /**< The right Alt (AltGr) key itself. */
	LeftSuper,   /**< The left Windows/Command/Super key itself. */
	RightSuper,  /**< The right Windows/Command/Super key itself. */
	CapsLock,    /**< Caps Lock. */
	NumLock,     /**< Num Lock. */
	ScrollLock,  /**< Scroll Lock. */
	PrintScreen, /**< Print Screen. */
	Pause,       /**< Pause/Break. */
	Menu         /**< The context-menu key. */
};

/** @brief One keyboard modifier bit; the values match `Lotte::Gui::KeyModifier`. */
enum class KeyModifier : std::uint8_t {
	Shift = 1u << 0,   /**< Shift is held. */
	Control = 1u << 1, /**< Control (or Command) is held. */
	Alt = 1u << 2,     /**< Alt (or Option) is held. */
	Super = 1u << 3    /**< Windows/Command/Super is held. */
};

/** @brief Bitmask of @ref KeyModifier values. */
using KeyModifiers = std::uint8_t;

/**
 * @brief True when every bit of @p modifier is set in @p modifiers.
 * @param modifiers Mask to test.
 * @param modifier Modifier to look for.
 */
inline constexpr bool hasModifier(KeyModifiers modifiers, KeyModifier modifier) noexcept
{
	return (modifiers & static_cast<KeyModifiers>(modifier)) != 0;
}

/** @brief A mouse button; the order is the one a host indexes a per-button table with. */
enum class MouseButton : std::uint8_t {
	Left,   /**< Primary button. */
	Middle, /**< Middle button (wheel click). */
	Right,  /**< Secondary button. */
	Extra1, /**< First extra button ("back"). */
	Extra2  /**< Second extra button ("forward"). */
};

/** @brief What happened to the window itself. */
enum class WindowEventKind : std::uint8_t {
	Resized,    /**< The drawable changed size; @ref WindowEvent::size holds the new extent. */
	Moved,      /**< The window moved; @ref WindowEvent::position holds the new corner. */
	FocusGained,/**< The window became the keyboard focus. */
	FocusLost,  /**< The window lost the keyboard focus; hosts release held keys here. */
	Exposed,    /**< The drawable must be redrawn after being uncovered. */
	Minimized,  /**< The window was iconified. */
	Restored    /**< The window came back from the iconified state. */
};

/** @brief One window-state change. */
struct WindowEvent {
	/** @brief Which change. */
	WindowEventKind kind = WindowEventKind::Exposed;
	/** @brief New client size, valid for @ref WindowEventKind::Resized. */
	Extent size {};
	/** @brief New screen position, valid for @ref WindowEventKind::Moved. */
	Position position {};
};

/** @brief One key press or release. */
struct KeyEvent {
	/** @brief Which key, from the named set. */
	KeyCode code = KeyCode::Unknown;
	/**
	 * @brief The character the key stands for, as a Unicode code point; `0` when it has none.
	 *
	 * Filled for a press, lower-case for letters. It exists so a host can recognise `Control+C`
	 * without a text event - the character has already been consumed by the chord and will never
	 * arrive as text. It is not a second text path: unmodified typing travels as @ref TextEvent.
	 */
	char32_t character = 0;
	/** @brief Modifiers held while the key was pressed. */
	KeyModifiers modifiers = 0;
	/** @brief True for a press, false for a release. */
	bool pressed = true;
	/** @brief True when the system repeated the key rather than the user pressing it again. */
	bool repeat = false;
};

/** @brief Committed text, already composed; this is what an editor inserts. */
struct TextEvent {
	/** @brief UTF-8 bytes; not null-terminated, @ref length is authoritative. */
	char text[maxTextBytes] = {};
	/** @brief Number of valid bytes in @ref text. */
	std::uint8_t length = 0;
};

/**
 * @brief An in-progress composition (IME pre-edit), which has not been committed yet.
 *
 * A host shows it as an overlay or an underline under the caret; it is replaced wholesale by the
 * next pre-edit and replaced by a @ref TextEvent when the composition is accepted.
 */
struct TextEditingEvent {
	/** @brief UTF-8 bytes of the pre-edit string; not null-terminated. */
	char text[maxTextBytes] = {};
	/** @brief Number of valid bytes in @ref text. */
	std::uint8_t length = 0;
	/** @brief Caret offset inside @ref text, in bytes; `-1` when the system reports none. */
	std::int32_t cursor = -1;
};

/** @brief Pointer motion, in client coordinates with the origin at the top-left corner. */
struct MouseMoveEvent {
	/** @brief Horizontal position in client pixels. */
	int x = 0;
	/** @brief Vertical position in client pixels. */
	int y = 0;
	/** @brief Horizontal delta since the previous motion. */
	int dx = 0;
	/** @brief Vertical delta since the previous motion. */
	int dy = 0;
	/** @brief Modifiers held during the motion. */
	KeyModifiers modifiers = 0;
};

/** @brief A pointer button press or release. */
struct MouseButtonEvent {
	/** @brief Horizontal position in client pixels. */
	int x = 0;
	/** @brief Vertical position in client pixels. */
	int y = 0;
	/** @brief Which button. */
	MouseButton button = MouseButton::Left;
	/** @brief True for a press, false for a release. */
	bool pressed = true;
	/** @brief Consecutive clicks this event completes (`2` for a double click). */
	std::uint8_t clicks = 1;
	/** @brief Modifiers held during the click. */
	KeyModifiers modifiers = 0;
};

/** @brief Wheel or trackpad scrolling. */
struct MouseWheelEvent {
	/** @brief Horizontal position in client pixels when the wheel moved. */
	int x = 0;
	/** @brief Vertical position in client pixels when the wheel moved. */
	int y = 0;
	/**
	 * @brief Horizontal scroll amount, in notches; positive is right.
	 *
	 * One detent of a wheel is exactly `1.0`; a precise device (a trackpad) reports the fraction
	 * it produced, which is why this is not an integer.
	 */
	float deltaX = 0.0f;
	/** @brief Vertical scroll amount, in notches; positive is away from the user. */
	float deltaY = 0.0f;
	/** @brief Modifiers held during the scroll. */
	KeyModifiers modifiers = 0;
};

/** @brief What one drained event is about; it selects the payload of @ref Event. */
enum class EventKind : std::uint8_t {
	None,        /**< Nothing, which @ref Window::pollEvent reports as @c false rather than as this. */
	Quit,        /**< The window asked to be closed; the host should tear it down. */
	Window,      /**< A @ref WindowEvent - resize, move, focus, expose or iconify. */
	Key,         /**< A @ref KeyEvent. */
	Text,        /**< A @ref TextEvent - text that has been committed. */
	TextEditing, /**< A @ref TextEditingEvent - an IME composition in progress. */
	MouseMove,   /**< A @ref MouseMoveEvent. */
	MouseButton, /**< A @ref MouseButtonEvent. */
	MouseWheel   /**< A @ref MouseWheelEvent. */
};

/**
 * @brief One event, tagged by @ref kind.
 *
 * A backend fills @ref kind and the payload it names; every other payload keeps its default
 * value and must be ignored. There is no reuse of storage between events, so a host that keeps
 * a copy keeps a complete one.
 *
 * @note The payloads are ordinary members rather than a union, which is the opposite of the
 *       choice `Kld::GfxOp` makes. A command record is stored by the thousand, so its union pays
 *       for itself; an event is drained one at a time into a stack variable, and a union would
 *       cost the plain `Event event;` declaration - payload members with default initialisers
 *       delete the union's default constructor - in exchange for a size nobody measures.
 */
struct Event {
	/** @brief Which payload below is meaningful. */
	EventKind kind = EventKind::None;
	/** @brief Window state change, valid when @ref kind is @ref EventKind::Window. */
	WindowEvent window;
	/** @brief Key press or release, valid when @ref kind is @ref EventKind::Key. */
	KeyEvent key;
	/** @brief Committed text, valid when @ref kind is @ref EventKind::Text. */
	TextEvent text;
	/** @brief IME pre-edit, valid when @ref kind is @ref EventKind::TextEditing. */
	TextEditingEvent textEditing;
	/** @brief Pointer motion, valid when @ref kind is @ref EventKind::MouseMove. */
	MouseMoveEvent mouseMove;
	/** @brief Pointer button, valid when @ref kind is @ref EventKind::MouseButton. */
	MouseButtonEvent mouseButton;
	/** @brief Wheel scrolling, valid when @ref kind is @ref EventKind::MouseWheel. */
	MouseWheelEvent mouseWheel;
};

/** @brief What a host asks for when it creates a window. */
struct WindowDescriptor {
	/** @brief Window title; a backend copies it, so a temporary is fine. */
	std::string_view title = "Sepha";
	/** @brief Initial client size, in physical pixels. */
	Extent size { 1280, 720 };
	/** @brief Initial position; a negative component asks the system to place the window. */
	Position position {};
	/** @brief Ask for a frame the user can resize. */
	bool resizable = true;
	/** @brief Create the window fullscreen. */
	bool fullscreen = false;
	/** @brief Create the window hidden; @ref Window::show reveals it. */
	bool hidden = false;
};

/**
 * @brief The window contract: one drawable, one event stream, no graphics API.
 *
 * Every method is pure virtual on purpose. The class holds no state and makes no decisions -
 * what a window remembers, and which system call answers each question, is entirely the
 * backend's business - so a new platform is a new subclass in `Sepha/Platform/` and nothing
 * else changes. A host never names a backend type: it asks `Sph::createWindow()` for a
 * @ref Window and drives it through this interface.
 *
 * Ownership is the caller's: the factory returns a `std::unique_ptr<Window>`, and destroying it
 * closes and frees the native window. The @ref nativeWindowInfo descriptor a graphics backend is
 * built from is borrowed from this object and dies with it, which is the same lifetime rule
 * `Kaldi/KldNativeWindow.hpp` states from the other side.
 *
 * @note A window does not present frames and does not know what renders into it; the
 *       `sph_window_no_present` section of this file says why that is deliberate.
 */
class MH_SEPHA_API Window
{
public:
	/** @brief Closes the native window, if there is one. */
	virtual ~Window() = default;

	/** @brief Short, stable backend name: `"null"`, `"x11"`, `"wayland"`, `"win32"`, ... */
	virtual const char* backendName() const noexcept = 0;

	/** @brief Windowing system this window belongs to, as a Kaldi backend will interpret it. */
	virtual Kld::WindowSystem system() const noexcept = 0;

	/**
	 * @brief True when a native window really exists behind this object.
	 *
	 * The invariant every backend keeps is that this agrees with `nativeWindowInfo().usable()`,
	 * so a host has one question with one answer. @ref NullWindow reports @c false, which is how
	 * a host learns it is running without a window rather than with a broken one - and the rest
	 * of the interface still works, so it needs no branch around it.
	 */
	virtual bool isValid() const noexcept = 0;

	/**
	 * @brief The descriptor a Kaldi backend is created from.
	 *
	 * Valid for the lifetime of the window and untouched by moving, resizing or going
	 * fullscreen: the handles name the drawable, and the extent travels separately
	 * (`MhRenderingDeviceCreationInfo` for creation, @ref WindowEventKind::Resized afterwards).
	 * @return Borrowed handles; `usable()` is false when there is no drawable.
	 */
	virtual Kld::SystemWindowInfo nativeWindowInfo() const = 0;

	/**
	 * @brief Current client size, in physical pixels.
	 * @return The extent a renderer should be configured with right now.
	 */
	virtual Extent clientSize() const = 0;

	/**
	 * @brief Asks the system to resize the client area.
	 * @param size Wanted size in pixels; a backend may apply a constraint and report the real
	 *        result through a @ref WindowEventKind::Resized event.
	 */
	virtual void resize(const Extent& size) = 0;

	/**
	 * @brief Current screen position of the window's top-left corner.
	 * @return The corner in screen pixels; `{-1, -1}` when the backend cannot tell.
	 */
	virtual Position position() const = 0;

	/**
	 * @brief Asks the system to move the window.
	 * @param position Wanted corner in screen pixels.
	 */
	virtual void move(const Position& position) = 0;

	/**
	 * @brief Sets the title the window manager shows.
	 * @param title UTF-8 text; the backend copies it.
	 */
	virtual void setTitle(std::string_view title) = 0;

	/** @brief Makes the window visible, and asks for the focus where the system allows it. */
	virtual void show() = 0;

	/** @brief Hides the window without destroying it. */
	virtual void hide() = 0;

	/** @brief True while the window is mapped and visible. */
	virtual bool isVisible() const = 0;

	/**
	 * @brief Enters or leaves fullscreen.
	 * @param fullscreen True for fullscreen, false to restore the windowed geometry.
	 *
	 * The drawable changes size either way, so the new extent reaches the host as a
	 * @ref WindowEventKind::Resized event and not as a return value here.
	 */
	virtual void setFullscreen(bool fullscreen) = 0;

	/** @brief True while the window is fullscreen. */
	virtual bool isFullscreen() const = 0;

	/**
	 * @brief Shows or hides the system pointer over the client area.
	 * @param visible False hides it, for a host that draws its own cursor.
	 */
	virtual void setCursorVisible(bool visible) = 0;

	/**
	 * @brief Turns platform text input (IME, dead keys) on or off.
	 * @param enabled True while a text field has the focus.
	 *
	 * Systems only compose text for a window that asked for it, and leaving it on permanently is
	 * how an input method ends up eating a game's keystrokes.
	 */
	virtual void setTextInputEnabled(bool enabled) = 0;

	/**
	 * @brief Drains one pending event, without blocking.
	 * @param event Receives the event when one is available; untouched otherwise.
	 * @return True when @p event was filled, false when the queue is empty.
	 */
	virtual bool pollEvent(Event& event) = 0;

	/**
	 * @brief Waits until an event arrives or @p timeoutMilliseconds passes.
	 * @param timeoutMilliseconds Maximum wait; a negative value waits indefinitely.
	 *
	 * Only useful when the window owns the loop's clock - an idle editor, not a game - so a host
	 * that polls every frame never calls it. Events that arrive during the wait are queued and
	 * drained by @ref pollEvent as usual.
	 */
	virtual void waitForEvents(int timeoutMilliseconds) = 0;

	/**
	 * @brief Asks the window to report @ref EventKind::Quit on the next poll.
	 *
	 * The application-side close path: a "Quit" menu item, a scripted run, a unit test. The
	 * window manager's own close button produces the same event without this call.
	 */
	virtual void requestClose() = 0;
};

}
#endif // SPHWINDOW_HPP
