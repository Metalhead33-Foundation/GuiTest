#ifndef LTEKEYEVENT_HPP
#define LTEKEYEVENT_HPP
/**
 * @file LteKeyEvent.hpp
 * @brief The keyboard seam: backend-neutral key codes, modifiers and one key event.
 *
 * Lotte does not include a windowing library, so a widget that needs keys (an editable text
 * field, and every control that composes one) cannot read them from SDL directly. What it can
 * do is state the vocabulary it understands, which is this header: the application maps its
 * backend's keys into @ref Lotte::Gui::KeyEvent and hands the event to the focused widget.
 * That is the same split the pointer already uses - `Widget::onClick` takes the backend's
 * button index and state byte rather than an `SDL_MouseButtonEvent`.
 *
 * @section lte_key_event_mapping What a backend has to map
 *
 * Only the *editing* subset is named: the arrows, Home/End, Backspace/Delete, Enter/Tab/Escape
 * and PageUp/PageDown. A printable character does not come through @ref Lotte::Gui::KeyCode at all - it
 * arrives as text (`TextInput::insertText`), because a key code cannot express a composed
 * character, a dead key or an IME result. SDL solves this with two events
 * (`SDL_KEYDOWN` and `SDL_TEXTINPUT`) and so does this seam.
 *
 * @section lte_key_event_modifiers Modifiers are a bitmask, not an enum
 *
 * `Shift|Control` is a real combination (select-word, select-to-line-end), so the modifiers are
 * bits with helpers, not enumerators that would need a combinatorial explosion.
 *
 * @section lte_key_event_character The printable key behind a chord
 *
 * `Control+C` produces no text event, so a field that owns the clipboard cannot learn the letter
 * from `insertText()`. @ref Lotte::Gui::KeyEvent::character carries the printable key a backend
 * saw (lowercase for letters) for exactly that case: a widget reads it together with a Control or
 * Alt bit. Typing without a chord still travels as text, because a key code cannot express a
 * composed character - the field is the shortcut's path, not text input's second path.
 */
#include <Lotte/LotteLib.hpp>
#include <cstdint>
#include <string_view>

namespace Lotte {
namespace Gui {

/** @brief A key that editing widgets understand. Printable input arrives as text instead. */
enum class KeyCode : std::uint16_t {
	Unknown,    /**< A key with no meaning here; the widget ignores it. */
	Backspace,  /**< Delete the character before the caret. */
	Delete,     /**< Delete the character after the caret. */
	Left,       /**< Move the caret one position left. */
	Right,      /**< Move the caret one position right. */
	Up,         /**< Move the caret up a line (multi-line editors). */
	Down,       /**< Move the caret down a line (multi-line editors). */
	Home,       /**< Move the caret to the start of the line. */
	End,        /**< Move the caret to the end of the line. */
	PageUp,     /**< Scroll one page up (unused by a text field, forwarded to a list). */
	PageDown,   /**< Scroll one page down. */
	Enter,      /**< Commit a line (single-line) or insert a newline (multi-line). */
	Tab,        /**< Move to the next control; an editor passes it on. */
	Escape,     /**< Cancel editing. */
	/**
	 * @brief The space bar.
	 *
	 * The one printable key with a *dialog* meaning: it activates the focused control, which is why it
	 * needs a code when every other printable character arrives as text. A backend maps it to both -
	 * the code here and the text `" "` - and an editor takes the text while a button takes the code.
	 */
	Space,
	/** @brief The menu-bar key: a bar opens its first menu, or closes the open one. */
	F10,
	/** @brief Function key 3. */
	F3
};

/** @brief One keyboard modifier bit. */
enum class KeyModifier : std::uint8_t {
	Shift = 1u << 0,   /**< Shift. */
	Control = 1u << 1, /**< Control (or Command). */
	Alt = 1u << 2,     /**< Alt (or Option). */
	Super = 1u << 3    /**< Windows/Command key. */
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

/** @brief One key press or release, in the vocabulary of @ref Lotte::Gui::KeyCode. */
struct KeyEvent {
	/** @brief Which key. */
	KeyCode code = KeyCode::Unknown;
	/**
	 * @brief The printable key behind a chord, as a lowercase ASCII code point; `0` when none.
	 *
	 * A backend fills this from the key symbol for a press (SDL's `keysym.sym`, Win32's virtual
	 * key) so `Control+C` can be recognised without a text event. It is not a second text path:
	 * an unmodified keystroke still arrives through the application's text event.
	 */
	char32_t character = 0;
	/** @brief Modifiers held while the key was pressed. */
	KeyModifiers modifiers = 0;
	/** @brief True for a press, false for a release; editors act on presses only. */
	bool pressed = true;
	/** @brief True when the backend reports this as an auto-repeat. */
	bool repeat = false;
};

/**
 * @brief Stable lower-case name of a key code, for diagnostics and test messages.
 * @param code Key code to name.
 * @return `"backspace"`, `"enter"`, ...; `"unknown"` for @ref Lotte::Gui::KeyCode::Unknown.
 */
inline constexpr std::string_view keyCodeName(KeyCode code) noexcept
{
	switch (code) {
	case KeyCode::Backspace: return "backspace";
	case KeyCode::Delete: return "delete";
	case KeyCode::Left: return "left";
	case KeyCode::Right: return "right";
	case KeyCode::Up: return "up";
	case KeyCode::Down: return "down";
	case KeyCode::Home: return "home";
	case KeyCode::End: return "end";
	case KeyCode::PageUp: return "pageUp";
	case KeyCode::PageDown: return "pageDown";
	case KeyCode::Enter: return "enter";
	case KeyCode::Tab: return "tab";
	case KeyCode::Escape: return "escape";
	case KeyCode::Space: return "space";
	case KeyCode::F10: return "f10";
	case KeyCode::F3: return "f3";
	case KeyCode::Unknown: break;
	}
	return "unknown";
}

} // namespace Gui
} // namespace Lotte

#endif // LTEKEYEVENT_HPP
