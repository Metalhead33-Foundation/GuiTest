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
 *       pre-edit, pointer motion, buttons, the wheel, touch and gesture input, gamepad buttons
 *       and axes, and drag-and-drop negotiation (position and effects - the data handle is the
 *       host adapter's), plus the window events a host must react to (resize, move, focus,
 *       close, display scale, input language).
 */
#include <Euphemy/Media/Image/EuphPixelFormat.hpp>
#include <Kaldi/KldNativeWindow.hpp>
#include <Sepha/SephaLib.hpp>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace Sph {

/** @brief Largest UTF-8 sequence a text event can carry, in bytes. */
inline constexpr std::size_t maxTextBytes = 32;
/** @brief Largest BCP-47 language tag a @ref LanguageEvent can carry, in bytes. */
inline constexpr std::size_t maxLanguageBytes = 16;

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

/**
 * @brief How a window's pixels relate to logical pixels and to the user's text size.
 *
 * Two independent factors, because a desktop can change one without the other:
 *
 * - @ref device is the display scale: physical pixels per logical pixel, where `1.0` is the
 *   96-dpi baseline every toolkit treats as 100%. A 4K panel at 200% reports `2.0`.
 * - @ref text is the accessibility text multiplier (`1.0` = 100%, up to @ref maxTextScale). It
 *   scales font sizes and nothing else, so a user who needs larger text does not lose layout
 *   space for it.
 *
 * Both fields are guarded by @ref normaliseScale on the way in, and a backend that cannot ask
 * its system answers the default - which is exactly the behaviour of a plain 96-dpi display.
 *
 * @note Lotte's GUI has its own `Lotte::Gui::DpiScale` because Sepha sits below it and the
 *       include cannot go either way (`docs/REUSE.md` §3 case 2). The two carry the same
 *       arithmetic on purpose; a host converts one to the other with no decisions to make, the
 *       same way it maps @ref KeyCode into a widget key event.
 */
struct WindowScale {
	/** @brief Physical pixels per logical pixel; `1.0` is 96 dpi. */
	float device = 1.0f;
	/** @brief Accessibility text multiplier in `[1.0, @ref maxTextScale]`. */
	float text = 1.0f;
};

/** @brief Largest text multiplier accepted (225%), the ceiling desktop accessibility settings use. */
inline constexpr float maxTextScale = 2.25f;
/** @brief Smallest device factor accepted; guards against a broken reading. */
inline constexpr float minDeviceScale = 0.25f;
/** @brief Largest device factor accepted (1536 dpi); guards against a broken reading. */
inline constexpr float maxDeviceScale = 16.0f;

/**
 * @brief Clamps a scale into the valid range.
 * @param scale Value a backend reported.
 * @return @p scale with non-finite or non-positive fields replaced by `1.0` and both fields
 *         clamped to their ranges.
 */
inline constexpr WindowScale normaliseScale(WindowScale scale) noexcept
{
	// Written as `!(value > 0)` so a NaN fails the test too, and so the function stays usable in
	// a constant expression without <cmath>.
	if (!(scale.device > 0.0f)) {
		scale.device = 1.0f;
	}
	if (scale.device > maxDeviceScale) {
		scale.device = maxDeviceScale;
	} else if (scale.device < minDeviceScale) {
		scale.device = minDeviceScale;
	}
	if (!(scale.text > 0.0f)) {
		scale.text = 1.0f;
	}
	if (scale.text < 1.0f) {
		scale.text = 1.0f;
	} else if (scale.text > maxTextScale) {
		scale.text = maxTextScale;
	}
	return scale;
}

/**
 * @brief Converts a logical length to physical pixels for a device factor.
 * @param length Logical length; zero or negative converts to zero.
 * @param device Device factor, normally @ref WindowScale::device.
 * @return Rounded pixel count with halves rounded up; a positive length never rounds below one
 *         pixel, so a one-unit border does not vanish at a fractional scale.
 */
inline constexpr int logicalToPixels(float length, float device = 1.0f) noexcept
{
	if (!(length > 0.0f)) {
		return 0;
	}
	const float safeDevice = normaliseScale(WindowScale { device, 1.0f }).device;
	const float scaled = length * safeDevice;
	const int pixels = static_cast<int>(scaled + 0.5f);
	return pixels < 1 ? 1 : pixels;
}

/**
 * @brief Converts a physical pixel count back to logical pixels.
 * @param pixels Pixel count.
 * @param device Device factor.
 * @return Fractional logical length; no rounding, so the two directions round-trip.
 */
inline constexpr float pixelsToLogical(int pixels, float device = 1.0f) noexcept
{
	const float safeDevice = normaliseScale(WindowScale { device, 1.0f }).device;
	return static_cast<float>(pixels) / safeDevice;
}

/**
 * @brief Multiplies a font pixel size by the text factor.
 * @param size Font size in logical pixels.
 * @param scale Scale in force.
 * @return Size in logical pixels the text should be laid out at.
 */
inline constexpr float scaledTextSize(float size, WindowScale scale) noexcept
{
	const WindowScale safe = normaliseScale(scale);
	return size > 0.0f ? size * safe.text : 0.0f;
}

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

/**
 * @brief The physical key at a position on a standard 104-key board, whatever it types there.
 *
 * @ref KeyCode names keys whose *meaning* is layout-independent (Escape is Escape in every
 * layout). The letters, digits and punctuation are not: on AZERTY the key at the top-left of the
 * letter block types `a` where QWERTY types `q`. A game binds "the key under the middle finger of
 * the left hand", not "the key that types w", so it needs a vocabulary that says *where* and not
 * *what* - that is this enum, and it is why @ref KeyEvent carries both.
 *
 * The values are the Linux evdev codes, which are also the physical order of the 104-key layout.
 * They are picked for one practical reason: an X11 server on Linux reports `evdev + 8` as its
 * keycode, so the X backends map with a subtraction and a range check instead of a table that
 * could disagree with the server about a key. A backend on a system without evdev maps its own
 * key codes to the same enumerators.
 *
 * A host that only cares about typing uses @ref KeyEvent::code and @ref TextEvent; a host that
 * binds controls uses this and gets the same binding on every layout.
 */
enum class Scancode : std::uint16_t {
	Unknown = 0,    /**< A position this layer does not name. */

	// The escaped row, left to right.
	Escape = 1,     /**< Escape. */
	D1 = 2,         /**< The `1` key. */
	D2 = 3,         /**< The `2` key. */
	D3 = 4,         /**< The `3` key. */
	D4 = 5,         /**< The `4` key. */
	D5 = 6,         /**< The `5` key. */
	D6 = 7,         /**< The `6` key. */
	D7 = 8,         /**< The `7` key. */
	D8 = 9,         /**< The `8` key. */
	D9 = 10,        /**< The `9` key. */
	D0 = 11,        /**< The `0` key. */
	Minus = 12,     /**< The `-` key. */
	Equal = 13,     /**< The `=` key. */
	Backspace = 14, /**< Backspace. */
	Tab = 15,       /**< Tab. */

	// The top letter row.
	Q = 16,         /**< The key that types `q` on QWERTY. */
	W = 17,         /**< The key that types `w` on QWERTY. */
	E = 18,         /**< The key that types `e` on QWERTY. */
	R = 19,         /**< The key that types `r` on QWERTY. */
	T = 20,         /**< The key that types `t` on QWERTY. */
	Y = 21,         /**< The key that types `y` on QWERTY. */
	U = 22,         /**< The key that types `u` on QWERTY. */
	I = 23,         /**< The key that types `i` on QWERTY. */
	O = 24,         /**< The key that types `o` on QWERTY. */
	P = 25,         /**< The key that types `p` on QWERTY. */
	LeftBracket = 26,  /**< The `[` key. */
	RightBracket = 27, /**< The `]` key. */
	Enter = 28,        /**< Return. */
	LeftControl = 29,  /**< The left Control key itself. */

	// The home row.
	A = 30,         /**< The key that types `a` on QWERTY. */
	S = 31,         /**< The key that types `s` on QWERTY. */
	D = 32,         /**< The key that types `d` on QWERTY. */
	F = 33,         /**< The key that types `f` on QWERTY. */
	G = 34,         /**< The key that types `g` on QWERTY. */
	H = 35,         /**< The key that types `h` on QWERTY. */
	J = 36,         /**< The key that types `j` on QWERTY. */
	K = 37,         /**< The key that types `k` on QWERTY. */
	L = 38,         /**< The key that types `l` on QWERTY. */
	Semicolon = 39,    /**< The `;` key. */
	Apostrophe = 40,   /**< The `'` key. */
	Grave = 41,        /**< The `` ` `` key. */
	LeftShift = 42,    /**< The left Shift key itself. */
	Backslash = 43,    /**< The `\` key. */

	// The bottom letter row.
	Z = 44,         /**< The key that types `z` on QWERTY. */
	X = 45,         /**< The key that types `x` on QWERTY. */
	C = 46,         /**< The key that types `c` on QWERTY. */
	V = 47,         /**< The key that types `v` on QWERTY. */
	B = 48,         /**< The key that types `b` on QWERTY. */
	N = 49,         /**< The key that types `n` on QWERTY. */
	M = 50,         /**< The key that types `m` on QWERTY. */
	Comma = 51,     /**< The `,` key. */
	Period = 52,    /**< The `.` key. */
	Slash = 53,     /**< The `/` key. */
	RightShift = 54,   /**< The right Shift key itself. */
	KpMultiply = 55,   /**< Keypad `*`. */
	LeftAlt = 56,      /**< The left Alt (Option) key itself. */
	Space = 57,        /**< Space. */
	CapsLock = 58,     /**< Caps Lock. */
	// Function keys and the system row.
	F1 = 59,        /**< Function key 1. */
	F2 = 60,        /**< Function key 2. */
	F3 = 61,        /**< Function key 3. */
	F4 = 62,        /**< Function key 4. */
	F5 = 63,        /**< Function key 5. */
	F6 = 64,        /**< Function key 6. */
	F7 = 65,        /**< Function key 7. */
	F8 = 66,        /**< Function key 8. */
	F9 = 67,        /**< Function key 9. */
	F10 = 68,       /**< Function key 10. */
	NumLock = 69,   /**< Num Lock. */
	ScrollLock = 70,/**< Scroll Lock. */
	F11 = 87,       /**< Function key 11. */
	F12 = 88,       /**< Function key 12. */

	// The keypad.
	KpEnter = 96,   /**< Keypad Enter. */
	RightControl = 97, /**< The right Control key itself. */
	KpDivide = 98,  /**< Keypad `/`. */
	PrintScreen = 99,/**< Print Screen. */
	RightAlt = 100, /**< The right Alt (AltGr) key itself. */

	// The navigation block, in its physical arrangement.
	Home = 102,     /**< Home. */
	Up = 103,       /**< Up arrow. */
	PageUp = 104,   /**< Page Up. */
	Left = 105,     /**< Left arrow. */
	Right = 106,    /**< Right arrow. */
	End = 107,      /**< End. */
	Down = 108,     /**< Down arrow. */
	PageDown = 109, /**< Page Down. */
	Insert = 110,   /**< Insert. */
	Delete = 111,   /**< Delete (forward delete). */

	// The system keys beside the right Super key.
	Pause = 119,     /**< Pause/Break. */
	LeftSuper = 125, /**< The left Windows/Command/Super key itself. */
	RightSuper = 126,/**< The right Windows/Command/Super key itself. */
	Menu = 127       /**< The context-menu key. */
};

/**
 * @brief True when @p scancode names a position, rather than reporting @ref Scancode::Unknown.
 * @param scancode Value to test.
 */
inline constexpr bool isNamedScancode(Scancode scancode) noexcept
{
	if (scancode == Scancode::Unknown) {
		return false;
	}
	// Every enumerator above sits in one of these runs; the gaps are the keys a 104-key board
	// does not have, which evdev reserves for the console and ACPI ranges.
	const auto value = static_cast<std::uint16_t>(scancode);
	return (value >= 1 && value <= 88) || (value >= 96 && value <= 111) || value == 119
		|| (value >= 125 && value <= 127);
}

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

/** @brief Standard system cursor shapes.
 *
 * The six editing/navigation shapes match `Lotte::Gui::PointerCursor` directly (kept separate
 * because Sepha sits below Lotte, `docs/REUSE.md` §3.2).
 */
enum class PointerCursorShape : std::uint8_t {
	Arrow,            /**< Standard arrow pointer. */
	Text,             /**< I-beam over selectable/editable text. */
	Hand,             /**< Pointing hand for links or buttons. */
	Crosshair,        /**< Precision crosshair. */
	Wait,             /**< Busy/wait spinner. */
	Progress,         /**< Working in background (arrow + spinner). */
	ResizeHorizontal, /**< Horizontal resize / splitter. */
	ResizeVertical,   /**< Vertical resize / splitter. */
	ResizeNwSe,       /**< Diagonal resize (top-left to bottom-right). */
	ResizeNeSw,       /**< Diagonal resize (top-right to bottom-left). */
	ResizeAll,        /**< Four-way move cursor. */
	NotAllowed        /**< Action unavailable / forbidden. */
};

/** @brief Non-owning RGBA8 bitmap and hotspot for a custom hardware cursor. */
struct CursorBitmap {
	int width = 0;  /**< Width in pixels; must be positive. */
	int height = 0; /**< Height in pixels; must be positive. */
	int hotspotX = 0; /**< Active click column in `[0, width - 1]`. */
	int hotspotY = 0; /**< Active click row in `[0, height - 1]`. */
	/** @brief Row-major straight-alpha RGBA8 pixels (`width * height` entries). */
	std::span<const Euph::Media::Image::PixelRGBA_U8> pixels;

	/**
	 * @brief Reports whether the dimensions and pixel buffer describe a usable cursor.
	 * @return True when dimensions are positive and `pixels` holds at least `width * height` texels.
	 */
	[[nodiscard]] constexpr bool valid() const noexcept
	{
		return width > 0 && height > 0
			&& pixels.size() >= static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
	}
};

/** @brief A mouse button; the order is the one a host indexes a per-button table with. */
enum class MouseButton : std::uint8_t {
	Left,   /**< Primary button. */
	Middle, /**< Middle button (wheel click). */
	Right,  /**< Secondary button. */
	Extra1, /**< First extra button ("back"). */
	Extra2  /**< Second extra button ("forward"). */
};

/** @brief A keyboard input-language tag, such as `"en-US"` or `"zh-Hans-CN"`. */
struct LanguageEvent {
	/** @brief BCP-47 tag bytes; not null-terminated, @ref length is authoritative. */
	char language[maxLanguageBytes] = {};
	/** @brief Number of valid bytes in @ref language. */
	std::uint8_t length = 0;
};

/** @brief What happened to the window itself. */
enum class WindowEventKind : std::uint8_t {
	Resized,    /**< The drawable changed size; @ref WindowEvent::size holds the new extent. */
	Moved,      /**< The window moved; @ref WindowEvent::position holds the new corner. */
	FocusGained,/**< The window became the keyboard focus. */
	FocusLost,  /**< The window lost the keyboard focus; hosts release held keys here. */
	Exposed,    /**< The drawable must be redrawn after being uncovered. */
	Minimized,  /**< The window was iconified. */
	Maximized,  /**< The window was maximized. */
	Restored,   /**< The window came back from the iconified or maximized state. */
	Occluded,   /**< Window visibility/occlusion changed; @ref WindowEvent::occluded holds the state. */
	ScaleChanged, /**< The display or text scale changed; @ref WindowEvent::scale holds the new value. */
	InputLanguageChanged /**< The keyboard input language changed; @ref WindowEvent::language holds the tag. */
};

/** @brief One window-state change. */
struct WindowEvent {
	/** @brief Which change. */
	WindowEventKind kind = WindowEventKind::Exposed;
	/** @brief New client size, valid for @ref WindowEventKind::Resized. */
	Extent size {};
	/** @brief New screen position, valid for @ref WindowEventKind::Moved. */
	Position position {};
	/** @brief New display and text scale, valid for @ref WindowEventKind::ScaleChanged. */
	WindowScale scale {};
	/** @brief New keyboard input language, valid for @ref WindowEventKind::InputLanguageChanged. */
	LanguageEvent language {};
	/** @brief True when fully occluded/hidden, valid for @ref WindowEventKind::Occluded. */
	bool occluded = false;
};

/** @brief Fullscreen presentation policy requested for a window. */
enum class FullscreenMode : std::uint8_t {
	Windowed,             /**< Normal decorated window. */
	BorderlessFullscreen, /**< Fullscreen covering the monitor without bypassing the compositor. */
	ExclusiveFullscreen   /**< Fullscreen requesting compositor bypass where supported. */
};

/** @brief One key press or release. */
struct KeyEvent {
	/** @brief Which key, from the named set. */
	KeyCode code = KeyCode::Unknown;
	/**
	 * @brief The physical key that produced this, independent of the keyboard layout.
	 *
	 * @ref code names keys whose meaning does not change with the layout; this names the
	 * *position*, so a binding written against it follows the key and not the letter printed on
	 * it. A host that wants both - a shortcut that must survive AZERTY, and a text field that
	 * must not - reads `code` when it is named and this otherwise.
	 */
	Scancode scancode = Scancode::Unknown;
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
 * next pre-edit and replaced by a @ref TextEvent when the composition is accepted. The lifecycle
 * is the stream of events, not a flag:
 *
 * - a non-empty pre-edit starts or updates a composition;
 * - an empty pre-edit (`length == 0`) ends a composition **without** a commit (a cancellation);
 * - a @ref TextEvent after a non-empty pre-edit commits it (and is also how text arrives with
 *   no composition at all).
 *
 * `Lotte::Gui::TextInput` mirrors exactly this pair with `setCompositionText()` and
 * `commitComposition()`; a host adapter translates one into the other.
 */
struct TextEditingEvent {
	/** @brief UTF-8 bytes of the pre-edit string; not null-terminated. */
	char text[maxTextBytes] = {};
	/** @brief Number of valid bytes in @ref text; zero ends the composition without a commit. */
	std::uint8_t length = 0;
	/** @brief Caret offset inside @ref text, in bytes; `-1` when the system reports none. */
	std::int32_t cursor = -1;
};

/**
 * @brief Where the system's candidate window should point while composing, in client pixels.
 *
 * The anchor is the caret's rectangle: an input method places its candidate list next to it.
 * A backend with no candidate window ignores it; `setTextInputCursor()` is best-effort.
 */
struct TextInputCursor {
	/** @brief Caret's left edge in client pixels. */
	int x = 0;
	/** @brief Caret's top edge in client pixels. */
	int y = 0;
	/** @brief Caret's height in pixels; zero means "the system's default". */
	int height = 0;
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
	/** @brief Unaccelerated fractional horizontal delta when @ref raw is true. */
	float rawDx = 0.0f;
	/** @brief Unaccelerated fractional vertical delta when @ref raw is true. */
	float rawDy = 0.0f;
	/** @brief True when this event carries unaccelerated raw pointer motion. */
	bool raw = false;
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

/** @brief Lifecycle phase of one touch point. */
enum class TouchPhase : std::uint8_t {
	Began,     /**< A finger touched the surface. */
	Moved,     /**< A finger moved while down. */
	Ended,     /**< A finger lifted. */
	Cancelled  /**< The gesture was cancelled by the system. */
};

/** @brief One touch point, in client pixels with the origin at the top-left corner. */
struct TouchEvent {
	/** @brief Platform pointer/finger id; stable for the lifetime of the touch. */
	std::uint32_t id = 0;
	/** @brief Horizontal position in client pixels. */
	int x = 0;
	/** @brief Vertical position in client pixels. */
	int y = 0;
	/** @brief Normalised pressure in `0..1`; zero when the device reports none. */
	float pressure = 0.0f;
	/** @brief What happened to this touch point. */
	TouchPhase phase = TouchPhase::Began;
	/** @brief Modifiers held when the touch changed. */
	KeyModifiers modifiers = 0;
};

/** @brief Standard gamepad buttons, in a platform-independent order. */
enum class GamepadButton : std::uint16_t {
	A,             /**< Bottom face button (Cross on PlayStation). */
	B,             /**< Right face button (Circle). */
	X,             /**< Left face button (Square). */
	Y,             /**< Top face button (Triangle). */
	Back,          /**< Select / Back / Share. */
	Start,         /**< Start / Options. */
	Guide,         /**< Home / Guide / PS button. */
	LeftStick,     /**< Left stick click. */
	RightStick,    /**< Right stick click. */
	LeftShoulder,  /**< Left bumper / L1. */
	RightShoulder, /**< Right bumper / R1. */
	DpadUp,        /**< D-pad up. */
	DpadDown,      /**< D-pad down. */
	DpadLeft,      /**< D-pad left. */
	DpadRight,     /**< D-pad right. */
	Count          /**< Number of buttons; not a real button. */
};

/** @brief Standard gamepad axes, in a platform-independent order. */
enum class GamepadAxis : std::uint16_t {
	LeftX,        /**< Left stick horizontal, `-1..1`. */
	LeftY,        /**< Left stick vertical, `-1..1`. */
	RightX,       /**< Right stick horizontal, `-1..1`. */
	RightY,       /**< Right stick vertical, `-1..1`. */
	LeftTrigger,  /**< Left trigger, `0..1`. */
	RightTrigger, /**< Right trigger, `0..1`. */
	Count         /**< Number of axes; not a real axis. */
};

/** @brief A gamepad button press or release. */
struct GamepadButtonEvent {
	/** @brief Zero-based pad identifier. */
	std::uint32_t pad = 0;
	/** @brief Which button changed. */
	GamepadButton button = GamepadButton::A;
	/** @brief True for a press, false for a release. */
	bool pressed = false;
};

/** @brief A gamepad axis value. */
struct GamepadAxisEvent {
	/** @brief Zero-based pad identifier. */
	std::uint32_t pad = 0;
	/** @brief Which axis moved. */
	GamepadAxis axis = GamepadAxis::LeftX;
	/** @brief Current value; sticks are `-1..1`, triggers `0..1`. */
	float value = 0.0f;
};

/** @brief A gamepad connection or disconnection notification. */
struct GamepadDeviceEvent {
	/** @brief Zero-based pad identifier. */
	std::uint32_t pad = 0;
	/** @brief True when the pad became available, false when it disconnected. */
	bool connected = false;
};

/** @brief High-level gesture kinds a platform recognizer can report. */
enum class GestureKind : std::uint8_t {
	Tap,        /**< Single tap. */
	DoubleTap,  /**< Double tap. */
	LongPress,  /**< Press and hold. */
	Pan,        /**< Translation drag. */
	Pinch,      /**< Two-finger zoom. */
	Rotate,     /**< Two-finger rotation. */
	Swipe       /**< Directional flick. */
};

/** @brief One recognised gesture. */
struct GestureEvent {
	/** @brief Which gesture was recognised. */
	GestureKind kind = GestureKind::Tap;
	/** @brief Horizontal position in client pixels. */
	int x = 0;
	/** @brief Vertical position in client pixels. */
	int y = 0;
	/** @brief Horizontal pan/swipe delta in pixels. */
	float deltaX = 0.0f;
	/** @brief Vertical pan/swipe delta in pixels. */
	float deltaY = 0.0f;
	/** @brief Relative pinch scale (`1.0` is no change). */
	float scale = 1.0f;
	/** @brief Rotation in radians, positive counter-clockwise. */
	float rotation = 0.0f;
	/** @brief Number of fingers involved. */
	std::uint8_t fingers = 1;
	/** @brief Modifiers held during the gesture. */
	KeyModifiers modifiers = 0;
};

/** @brief One effect a drag-and-drop transfer can perform, as a bit. */
enum class DragDropEffect : std::uint8_t {
	None = 0,        /**< No effect; also the empty mask. */
	Copy = 1u << 0,  /**< The data is copied to the target. */
	Move = 1u << 1,  /**< The data is moved to the target. */
	Link = 1u << 2   /**< A link to the data is created. */
};

/** @brief Bitmask of @ref DragDropEffect values. */
using DragDropEffects = std::uint8_t;

/** @brief Combines two effects. */
inline constexpr DragDropEffects operator|(DragDropEffect left, DragDropEffect right) noexcept
{
	return static_cast<DragDropEffects>(static_cast<DragDropEffects>(left)
		| static_cast<DragDropEffects>(right));
}
/** @brief Combines a mask with an effect. */
inline constexpr DragDropEffects operator|(DragDropEffects left, DragDropEffect right) noexcept
{
	return static_cast<DragDropEffects>(left | static_cast<DragDropEffects>(right));
}
/** @brief True when @p effects contains @p effect. */
inline constexpr bool hasDragDropEffect(DragDropEffects effects, DragDropEffect effect) noexcept
{
	return (effects & static_cast<DragDropEffects>(effect)) != 0;
}

/// @brief Name of one effect (`"copy"`, `"move"`, `"link"`), or `"none"` for an empty mask.
inline const char* dragDropEffectName(DragDropEffect effect) noexcept
{
	switch (effect) {
		case DragDropEffect::Copy: return "copy";
		case DragDropEffect::Move: return "move";
		case DragDropEffect::Link: return "link";
		case DragDropEffect::None: break;
	}
	return "none";
}

/// @brief Parses one effect name; false and @ref DragDropEffect::None when unknown.
inline bool parseDragDropEffect(std::string_view name, DragDropEffect& effect) noexcept
{
	if (name == "copy") { effect = DragDropEffect::Copy; return true; }
	if (name == "move") { effect = DragDropEffect::Move; return true; }
	if (name == "link") { effect = DragDropEffect::Link; return true; }
	if (name == "none") { effect = DragDropEffect::None; return true; }
	effect = DragDropEffect::None;
	return false;
}

/**
 * @brief One drag-and-drop event: where the pointer is and which effects are allowed.
 *
 * The data being dragged is not in this struct: an OS adapter hands the platform's own data
 * handle to the host, which turns it into a `Lotte::Gui::DataObject` and drives
 * `Lotte::Gui::DragDropManager`. This payload is the position and the effect negotiation the
 * window layer owns.
 */
struct DragEvent {
	/** @brief Horizontal position in client pixels. */
	int x = 0;
	/** @brief Vertical position in client pixels. */
	int y = 0;
	/** @brief Effects the drag source allows. */
	DragDropEffects allowed = 0;
	/** @brief Effect the source proposes for the current modifiers; zero when none. */
	DragDropEffects proposed = 0;
};

/** @brief What one drained event is about; it selects the payload of @ref Event. */
enum class EventKind : std::uint8_t {
	None,        /**< Nothing, which @ref Window::pollEvent reports as @c false rather than as this. */
	Quit,        /**< The window asked to be closed; the host should tear it down. */
	Window,      /**< A @ref WindowEvent - resize, move, focus, expose, iconify, display scale or language. */
	Key,         /**< A @ref KeyEvent. */
	Text,        /**< A @ref TextEvent - text that has been committed. */
	TextEditing, /**< A @ref TextEditingEvent - an IME composition in progress. */
	DragEnter,   /**< A drag entered the window; @ref Event::drag. */
	DragOver,    /**< A drag moved over the window; @ref Event::drag. */
	DragLeave,   /**< A drag left the window; @ref Event::drag. */
	Drop,        /**< A drag was dropped in the window; @ref Event::drag. */
	MouseMove,   /**< A @ref MouseMoveEvent. */
	MouseButton, /**< A @ref MouseButtonEvent. */
	MouseWheel,  /**< A @ref MouseWheelEvent. */
	Touch,       /**< A @ref TouchEvent. */
	GamepadButton, /**< A @ref GamepadButtonEvent. */
	GamepadAxis,   /**< A @ref GamepadAxisEvent. */
	GamepadDevice, /**< A @ref GamepadDeviceEvent (hotplug connect/disconnect). */
	Gesture        /**< A @ref GestureEvent. */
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
	/** @brief Drag/drop position and effects, valid for the drag event kinds. */
	DragEvent drag;
	/** @brief Pointer motion, valid when @ref kind is @ref EventKind::MouseMove. */
	MouseMoveEvent mouseMove;
	/** @brief Pointer button, valid when @ref kind is @ref EventKind::MouseButton. */
	MouseButtonEvent mouseButton;
	/** @brief Wheel scrolling, valid when @ref kind is @ref EventKind::MouseWheel. */
	MouseWheelEvent mouseWheel;
	/** @brief Touch point, valid when @ref kind is @ref EventKind::Touch. */
	TouchEvent touch;
	/** @brief Gamepad button, valid when @ref kind is @ref EventKind::GamepadButton. */
	GamepadButtonEvent gamepadButton;
	/** @brief Gamepad axis, valid when @ref kind is @ref EventKind::GamepadAxis. */
	GamepadAxisEvent gamepadAxis;
	/** @brief Gamepad hotplug change, valid when @ref kind is @ref EventKind::GamepadDevice. */
	GamepadDeviceEvent gamepadDevice;
	/** @brief Gesture, valid when @ref kind is @ref EventKind::Gesture. */
	GestureEvent gesture;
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
 * Every method is pure virtual on purpose, apart from the best-effort ones whose absence must not
 * stop a backend from compiling: `setRelativePointerMode()` (best effort by nature),
 * `setTextInputCursor()` (candidate-window anchor), `scale()` (whose default is the honest answer
 * of a 96-dpi display) and `inputLanguage()` (empty while the backend cannot tell). The class
 * holds no state and makes no
 * decisions - what a window remembers, and which system call answers each question, is entirely
 * the backend's business - so a new platform is a new subclass in `Sepha/Platform/` and nothing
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
class Clipboard;
struct ClipboardPayload;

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
	 * @brief The display and text scale this window is currently under.
	 *
	 * The default is `{1.0, 1.0}`, which is what a backend that cannot ask its system knows.
	 * A backend that can observe a change reports it through
	 * @ref WindowEventKind::ScaleChanged as well, so a host that keeps a `WindowScale` of its
	 * own - a GUI viewport, a font cache - has one path to update from.
	 */
	virtual WindowScale scale() const { return WindowScale {}; }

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
	 * @brief Selects windowed, borderless-fullscreen or exclusive-fullscreen mode.
	 * @param mode Desired presentation mode.
	 */
	virtual void setFullscreenMode(FullscreenMode mode)
	{
		setFullscreen(mode != FullscreenMode::Windowed);
	}

	/**
	 * @brief Returns the fullscreen mode last requested.
	 * @return Current @ref FullscreenMode.
	 */
	virtual FullscreenMode fullscreenMode() const
	{
		return isFullscreen() ? FullscreenMode::BorderlessFullscreen : FullscreenMode::Windowed;
	}

	/**
	 * @brief Shows or hides the system pointer over the client area.
	 * @param visible False hides it, for a host that draws its own cursor.
	 */
	virtual void setCursorVisible(bool visible) = 0;

	/**
	 * @brief Selects a standard OS hardware cursor shape.
	 * @param shape Cursor role to display when visible and not overridden by a custom bitmap.
	 */
	virtual void setCursorShape(PointerCursorShape shape) { (void)shape; }

	/**
	 * @brief Returns the standard cursor shape last selected on this window.
	 * @return Current @ref PointerCursorShape (defaults to @ref PointerCursorShape::Arrow).
	 */
	virtual PointerCursorShape cursorShape() const { return PointerCursorShape::Arrow; }

	/**
	 * @brief Installs a custom RGBA8 hardware cursor bitmap with hotspot.
	 * @param bitmap Pixel buffer and hotspot; invalid bitmaps are rejected.
	 * @return True when the backend installed the custom cursor, false when unsupported or invalid.
	 */
	virtual bool setCustomCursor(const CursorBitmap& bitmap)
	{
		(void)bitmap;
		return false;
	}

	/** @brief Clears any custom cursor bitmap and restores the selected @ref PointerCursorShape. */
	virtual void clearCustomCursor() {}

	/**
	 * @brief Reports whether a custom hardware cursor is currently installed.
	 * @return True while a custom cursor bitmap is active.
	 */
	virtual bool hasCustomCursor() const { return false; }

	/**
	 * @brief Asks for *relative* pointer motion: deltas with no edge to hit.
	 * @param enabled True while a first-person or third-person camera owns the pointer.
	 *
	 * An absolute pointer stops reporting at the edge of the screen, which is exactly right for an
	 * interface and useless for a camera: a view that turns with the mouse must be able to keep
	 * turning. A backend re-centres the pointer on every motion while this is on (X11 and XCB do it
	 * with a warp, Win32 with `ClipCursor`, Cocoa by disassociating the cursor), so the reported
	 * deltas keep coming and the pointer never leaves the window.
	 *
	 * **Best effort, by design.** Wayland exposes pointer confinement only through a protocol most
	 * compositors do not advertise, and Android and the null backend have no pointer at all. Those
	 * backends do nothing here, which is why this is not a pure virtual: a host has to cope with an
	 * absolute pointer anyway, and must not treat this call as a promise. A camera that turns
	 * correctly but stops at the screen edge is a worse experience than one that also grabs, and a
	 * far better one than a build that refuses to start.
	 */
	virtual void setRelativePointerMode(bool enabled) { (void)enabled; }

	/**
	 * @brief True while relative pointer mode was requested on this window.
	 *
	 * Backends that do not track relative pointer mode return @c false.
	 */
	virtual bool isRelativePointerMode() const { return false; }

	/**
	 * @brief Turns platform text input (IME, dead keys) on or off.
	 * @param enabled True while a text field has the focus.
	 *
	 * Systems only compose text for a window that asked for it, and leaving it on permanently is
	 * how an input method ends up eating a game's keystrokes.
	 */
	virtual void setTextInputEnabled(bool enabled) = 0;

	/**
	 * @brief True when this window can deliver @ref EventKind::TextEditing from a real input
	 *        method, rather than only committed @ref EventKind::Text.
	 *
	 * This is the honest answer to "does composition work here", and it is a per-window question
	 * because it depends on the *session* as much as on the backend: an X11 window answers true
	 * when XIM answered `XOpenIM` or when `xkbcommon-compose` loaded a compose table, so a bare
	 * `Xvfb` still supports dead-key composition through the compose table. A host that needs
	 * composition - an editor, a chat client - can therefore tell "there is no IME" from "the IME
	 * is idle", and a game can ignore the difference.
	 *
	 * False does **not** mean nothing can be typed: committed ASCII still arrives as
	 * @ref TextEvent on every backend. It means a multi-key composition cannot.
	 */
	virtual bool supportsTextComposition() const = 0;

	/**
	 * @brief Tells the system where the caret is while composing, for its candidate window.
	 * @param cursor Caret rectangle in client pixels.
	 *
	 * Best-effort like `setRelativePointerMode()`: a backend with no candidate window ignores it,
	 * and the null window records it. X11's XIM spot location, Win32's IME composition window and
	 * Wayland's `set_cursor_rectangle` are the adapters that will consume it.
	 */
	virtual void setTextInputCursor(const TextInputCursor& cursor) { (void)cursor; }

	/**
	 * @brief The keyboard input language tag in force, such as `"en-US"`; empty when unknown.
	 *
	 * A change is reported as a @ref WindowEventKind::InputLanguageChanged window event carrying
	 * the new tag; this answers what the tag is right now without waiting for an event.
	 */
	virtual std::string_view inputLanguage() const { return {}; }

	/** @brief Platform clipboard adapter for this window, or null when none is wired. */
	virtual Clipboard* clipboard() { return nullptr; }
	/** @brief Starts a native drag of @p payload with @p allowedEffects; false when unsupported. */
	virtual bool beginNativeDrag(const ClipboardPayload& payload, DragDropEffects allowedEffects)
	{
		(void)payload;
		(void)allowedEffects;
		return false;
	}

	/**
	 * @brief Makes @p owner this window's owner: it stays above it and is minimised with it.
	 * @param owner The owner window, or null to detach.
	 *
	 * Best-effort like the other optional window hints: a backend without owner support ignores
	 * it, and the null window records it. Win32 (`GWLP_HWNDPARENT`), X11 (`WM_TRANSIENT_FOR`) and
	 * Cocoa (sheet parent) are the OS adapters that consume it.
	 */
	virtual void setOwner(Window* owner) { (void)owner; }
	/** @brief The owner last set with @ref setOwner, or null. */
	virtual Window* owner() const { return nullptr; }

	/**
	 * @brief Makes this window modal over its owner: the owner accepts no input until it closes.
	 * @param modal True for modal, false for modeless.
	 *
	 * The window-layer flag only; the input blocking over a moved window (Win32 `EnableWindow`,
	 * X11 grab, Cocoa modal session) is the backend adapter's job.
	 */
	virtual void setModal(bool modal) { (void)modal; }
	/** @brief True while this window was asked to be modal; false where the backend cannot tell. */
	virtual bool isModal() const { return false; }

	/**
	 * @brief Feeds one already-translated event into this window's queue.
	 * @param event Event to report from the next @ref pollEvent.
	 *
	 * The scripting hook: a recorded run, a demo, a tutorial or a unit test can drive a window
	 * without a human, and the backend needs no platform support for it. It injects *after*
	 * translation, so it proves what a host does with an event and not what the system sends -
	 * `Sepha/Platform/` tests that use real server input instead are the ones that prove the
	 * translation.
	 */
	virtual void injectEvent(const Event& event) = 0;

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
