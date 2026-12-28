#ifndef SPHX11KEYSYMS_HPP
#define SPHX11KEYSYMS_HPP
/**
 * @file SphX11Keysyms.hpp
 * @brief X11 keysyms to Sepha's key vocabulary, written once for the Xlib and XCB backends.
 *
 * The two X11 backends speak different APIs and deliver the same protocol: an event carries a
 * *keycode*, the server's keyboard mapping turns that into a *keysym*, and the keysym is what
 * means "Escape" or "the letter a". Only the middle step differs (`XkbKeycodeToKeysym` versus
 * `xcb_key_symbols_get_keysym`), so the table that answers "what is this key" belongs in one
 * header rather than in two translation units - which is what `docs/REUSE.md` asks for.
 *
 * Nothing here includes Xlib or xcb: the keysym values are protocol constants, so naming them
 * locally keeps this header usable from any translation unit without pulling Xlib's `None`,
 * `Bool`, `Status` and `Success` macros into it.
 *
 * @section sph_x11_keysyms_text Text comes from the keysym, not from the locale
 *
 * A key press produces up to two characters, and they are not the same one:
 *
 * - `X11KeyTranslation::character` is the *chord* character - lower-case for letters, so
 *   `Control+C` is recognisable even though the chord consumed the text (the same convention
 *   `Lotte::Gui::KeyEvent::character` uses);
 * - `X11KeyTranslation::text` is what the key would insert, and it is suppressed entirely
 *   while Control, Alt or Super is held, because a chord is not typing.
 *
 * Both are derived from the keysym the server already shifted for us. Dead-key and IME
 * composition are layered on top by `SphTextCompose.hpp` (xkbcommon-compose) and, for Xlib,
 * XIM; this header remains a pure keysym table with no Xlib or xcb dependency.
 */
#include <Sepha/SphWindow.hpp>
#include <cstdint>

namespace Sph {
namespace x11 {

/** @brief Keysym values this layer names; the X11 protocol's own constants. */
namespace keysym {
inline constexpr std::uint32_t Escape = 0xff1b;       /**< Escape. */
inline constexpr std::uint32_t Return = 0xff0d;       /**< Return. */
inline constexpr std::uint32_t KpEnter = 0xff8d;      /**< Keypad Enter. */
inline constexpr std::uint32_t Tab = 0xff09;          /**< Tab. */
inline constexpr std::uint32_t Backspace = 0xff08;    /**< Backspace. */
inline constexpr std::uint32_t Delete = 0xffff;       /**< Delete. */
inline constexpr std::uint32_t Insert = 0xff63;       /**< Insert. */
inline constexpr std::uint32_t Home = 0xff50;         /**< Home. */
inline constexpr std::uint32_t End = 0xff57;          /**< End. */
inline constexpr std::uint32_t PageUp = 0xff55;       /**< Page Up. */
inline constexpr std::uint32_t PageDown = 0xff56;     /**< Page Down. */
inline constexpr std::uint32_t Left = 0xff51;         /**< Left arrow. */
inline constexpr std::uint32_t Up = 0xff52;           /**< Up arrow. */
inline constexpr std::uint32_t Right = 0xff53;        /**< Right arrow. */
inline constexpr std::uint32_t Down = 0xff54;         /**< Down arrow. */
inline constexpr std::uint32_t Space = 0x0020;        /**< Space. */
inline constexpr std::uint32_t ShiftLeft = 0xffe1;    /**< Left Shift. */
inline constexpr std::uint32_t ShiftRight = 0xffe2;   /**< Right Shift. */
inline constexpr std::uint32_t ControlLeft = 0xffe3;  /**< Left Control. */
inline constexpr std::uint32_t ControlRight = 0xffe4; /**< Right Control. */
inline constexpr std::uint32_t AltLeft = 0xffe9;      /**< Left Alt. */
inline constexpr std::uint32_t AltRight = 0xffea;     /**< Right Alt (AltGr). */
inline constexpr std::uint32_t SuperLeft = 0xffeb;    /**< Left Super. */
inline constexpr std::uint32_t SuperRight = 0xffec;   /**< Right Super. */
inline constexpr std::uint32_t CapsLock = 0xffe5;     /**< Caps Lock. */
inline constexpr std::uint32_t NumLock = 0xff7f;      /**< Num Lock. */
inline constexpr std::uint32_t ScrollLock = 0xff14;   /**< Scroll Lock. */
inline constexpr std::uint32_t Print = 0xff61;        /**< Print Screen. */
inline constexpr std::uint32_t Pause = 0xff13;        /**< Pause/Break. */
inline constexpr std::uint32_t Menu = 0xff67;         /**< Context-menu key. */
inline constexpr std::uint32_t F1 = 0xffbe;           /**< F1; F2..F12 follow consecutively. */
}

/**
 * @brief Keysym of the n-th function key.
 * @param index One-based function key number, 1..12.
 * @return The keysym of that function key.
 */
inline constexpr std::uint32_t functionKeyKeysym(int index) noexcept
{
	return keysym::F1 + std::uint32_t(index - 1);
}

// ─────────────────────────────────────────────────────────────────────────────
// Modifier state
// ─────────────────────────────────────────────────────────────────────────────

/** @brief X11 modifier bit: Shift. */
inline constexpr std::uint32_t shiftMask = 1u << 0;
/** @brief X11 modifier bit: Lock (Caps Lock). */
inline constexpr std::uint32_t lockMask = 1u << 1;
/** @brief X11 modifier bit: Control. */
inline constexpr std::uint32_t controlMask = 1u << 2;
/** @brief X11 modifier bit: Mod1, which every mainstream server binds to Alt. */
inline constexpr std::uint32_t mod1Mask = 1u << 3;
/** @brief X11 modifier bit: Mod4, which the desktops bind to the Super/Windows key. */
inline constexpr std::uint32_t mod4Mask = 1u << 6;
/** @brief X11 modifier bit: Mod5, bound to ISO_Level3_Shift (AltGr). */
inline constexpr std::uint32_t mod5Mask = 1u << 7;

/**
 * @brief Translates the server's modifier state into Sepha's bits.
 * @param state X11 modifier mask taken from the event.
 * @return The Shift/Control/Alt/Super bits that are set.
 */
inline KeyModifiers modifiersFromState(std::uint32_t state) noexcept
{
	KeyModifiers modifiers = 0;
	if ((state & shiftMask) != 0) modifiers |= static_cast<KeyModifiers>(KeyModifier::Shift);
	if ((state & controlMask) != 0) modifiers |= static_cast<KeyModifiers>(KeyModifier::Control);
	if ((state & mod1Mask) != 0) modifiers |= static_cast<KeyModifiers>(KeyModifier::Alt);
	if ((state & mod4Mask) != 0) modifiers |= static_cast<KeyModifiers>(KeyModifier::Super);
	return modifiers;
}

/**
 * @brief True when this chord consumes the text a key would otherwise insert.
 * @param modifiers Modifiers held during the press.
 * @return True when Control, Alt or Super is held.
 */
inline bool chordConsumesText(KeyModifiers modifiers) noexcept
{
	const KeyModifiers chord = static_cast<KeyModifiers>(KeyModifier::Control)
		| static_cast<KeyModifiers>(KeyModifier::Alt)
		| static_cast<KeyModifiers>(KeyModifier::Super);
	return (modifiers & chord) != 0;
}

/// @brief Maps an X11/BUTTON number (1/2/3 left/middle/right, 8 extra) to Sepha's button.
inline MouseButton mouseButtonFromNumber(std::uint32_t button) noexcept
{
	switch (button) {
		case 1: return MouseButton::Left;
		case 2: return MouseButton::Middle;
		case 3: return MouseButton::Right;
		case 8: return MouseButton::Extra1;
		default: return MouseButton::Extra2;
	}
}


// ─────────────────────────────────────────────────────────────────────────────
// Key translation
// ─────────────────────────────────────────────────────────────────────────────

/** @brief What one keysym means in Sepha's vocabulary. */
struct X11KeyTranslation {
	/** @brief The named key, or @ref KeyCode::Unknown for a printable one. */
	KeyCode code = KeyCode::Unknown;
	/** @brief Chord character: the code point this key stands for, lower-case for letters. */
	char32_t character = 0;
	/** @brief The code point this key would insert; `0` when it types nothing. */
	char32_t text = 0;
};

/**
 * @brief Translates one keysym into a key code, a chord character and a text character.
 * @param keysym Keysym the server produced for the key, already shifted by the layout.
 * @return The translation; an unhandled keysym yields @ref KeyCode::Unknown and no characters.
 */
inline X11KeyTranslation translateKeysym(std::uint32_t keysym) noexcept
{
	X11KeyTranslation key;
	switch (keysym) {
		case keysym::Escape: key.code = KeyCode::Escape; return key;
		case keysym::Return: key.code = KeyCode::Enter; return key;
		case keysym::KpEnter: key.code = KeyCode::Enter; return key;
		case keysym::Tab: key.code = KeyCode::Tab; return key;
		case keysym::Backspace: key.code = KeyCode::Backspace; return key;
		case keysym::Delete: key.code = KeyCode::Delete; return key;
		case keysym::Insert: key.code = KeyCode::Insert; return key;
		case keysym::Home: key.code = KeyCode::Home; return key;
		case keysym::End: key.code = KeyCode::End; return key;
		case keysym::PageUp: key.code = KeyCode::PageUp; return key;
		case keysym::PageDown: key.code = KeyCode::PageDown; return key;
		case keysym::Left: key.code = KeyCode::Left; return key;
		case keysym::Right: key.code = KeyCode::Right; return key;
		case keysym::Up: key.code = KeyCode::Up; return key;
		case keysym::Down: key.code = KeyCode::Down; return key;
		case keysym::Space:
			// The one printable key that is also a dialog key: it reports both, so a button
			// activates on the code and an editor takes the text.
			key.code = KeyCode::Space;
			key.character = U' ';
			key.text = U' ';
			return key;
		case keysym::ShiftLeft: key.code = KeyCode::LeftShift; return key;
		case keysym::ShiftRight: key.code = KeyCode::RightShift; return key;
		case keysym::ControlLeft: key.code = KeyCode::LeftControl; return key;
		case keysym::ControlRight: key.code = KeyCode::RightControl; return key;
		case keysym::AltLeft: key.code = KeyCode::LeftAlt; return key;
		case keysym::AltRight: key.code = KeyCode::RightAlt; return key;
		case keysym::SuperLeft: key.code = KeyCode::LeftSuper; return key;
		case keysym::SuperRight: key.code = KeyCode::RightSuper; return key;
		case keysym::CapsLock: key.code = KeyCode::CapsLock; return key;
		case keysym::NumLock: key.code = KeyCode::NumLock; return key;
		case keysym::ScrollLock: key.code = KeyCode::ScrollLock; return key;
		case keysym::Print: key.code = KeyCode::PrintScreen; return key;
		case keysym::Pause: key.code = KeyCode::Pause; return key;
		case keysym::Menu: key.code = KeyCode::Menu; return key;
		default: break;
	}
	if (keysym >= keysym::F1 && keysym <= functionKeyKeysym(12)) {
		key.code = static_cast<KeyCode>(static_cast<std::uint16_t>(KeyCode::F1)
					       + static_cast<std::uint16_t>(keysym - keysym::F1));
		return key;
	}

	// Printable: the Unicode keysym scheme first (`0x01000000 | code point`), then the two Latin
	// ranges, which is what a server produces for a plain layout.
	char32_t codepoint = 0;
	if ((keysym & 0xff000000u) == 0x01000000u) {
		codepoint = keysym & 0x00ffffffu;
	} else if (keysym >= 0x20u && keysym <= 0x7eu) {
		codepoint = keysym;
	} else if (keysym >= 0xa0u && keysym <= 0xffu) {
		codepoint = keysym; // Latin-1 shares its code points with Unicode
	}
	if (codepoint != 0) {
		// `Control+C` has to be recognisable without a text event, and it is the lower-case
		// letter that names the shortcut, so that is what the chord character carries.
		key.character = (codepoint >= U'A' && codepoint <= U'Z') ? codepoint + 32 : codepoint;
		key.text = codepoint;
	}
	return key;
}

/**
 * @brief Encodes one code point as UTF-8.
 * @param codepoint Code point to encode; `0` encodes to nothing.
 * @param out Destination buffer, at least four bytes.
 * @return Number of bytes written, 0 for a null code point.
 */
inline std::uint8_t encodeUtf8(char32_t codepoint, char* out) noexcept
{
	const std::uint32_t value = codepoint;
	if (value == 0) {
		return 0;
	}
	if (value < 0x80u) {
		out[0] = static_cast<char>(value);
		return 1;
	}
	if (value < 0x800u) {
		out[0] = static_cast<char>(0xc0u | (value >> 6));
		out[1] = static_cast<char>(0x80u | (value & 0x3fu));
		return 2;
	}
	if (value < 0x10000u) {
		out[0] = static_cast<char>(0xe0u | (value >> 12));
		out[1] = static_cast<char>(0x80u | ((value >> 6) & 0x3fu));
		out[2] = static_cast<char>(0x80u | (value & 0x3fu));
		return 3;
	}
	out[0] = static_cast<char>(0xf0u | (value >> 18));
	out[1] = static_cast<char>(0x80u | ((value >> 12) & 0x3fu));
	out[2] = static_cast<char>(0x80u | ((value >> 6) & 0x3fu));
	out[3] = static_cast<char>(0x80u | (value & 0x3fu));
	return 4;
}

// ─────────────────────────────────────────────────────────────────────────────
// Physical positions
// ─────────────────────────────────────────────────────────────────────────────

/**
 * @brief Scancode of a key whose meaning does not depend on the layout.
 * @param code Named key code to translate.
 * @return The physical position, or @ref Scancode::Unknown for an unnamed key.
 */
inline Scancode scancodeFromKeyCode(KeyCode code) noexcept
{
	switch (code) {
		case KeyCode::Escape: return Scancode::Escape;
		case KeyCode::Enter: return Scancode::Enter;
		case KeyCode::Tab: return Scancode::Tab;
		case KeyCode::Backspace: return Scancode::Backspace;
		case KeyCode::Delete: return Scancode::Delete;
		case KeyCode::Insert: return Scancode::Insert;
		case KeyCode::Home: return Scancode::Home;
		case KeyCode::End: return Scancode::End;
		case KeyCode::PageUp: return Scancode::PageUp;
		case KeyCode::PageDown: return Scancode::PageDown;
		case KeyCode::Left: return Scancode::Left;
		case KeyCode::Right: return Scancode::Right;
		case KeyCode::Up: return Scancode::Up;
		case KeyCode::Down: return Scancode::Down;
		case KeyCode::Space: return Scancode::Space;
		case KeyCode::LeftShift: return Scancode::LeftShift;
		case KeyCode::RightShift: return Scancode::RightShift;
		case KeyCode::LeftControl: return Scancode::LeftControl;
		case KeyCode::RightControl: return Scancode::RightControl;
		case KeyCode::LeftAlt: return Scancode::LeftAlt;
		case KeyCode::RightAlt: return Scancode::RightAlt;
		case KeyCode::LeftSuper: return Scancode::LeftSuper;
		case KeyCode::RightSuper: return Scancode::RightSuper;
		case KeyCode::CapsLock: return Scancode::CapsLock;
		case KeyCode::NumLock: return Scancode::NumLock;
		case KeyCode::ScrollLock: return Scancode::ScrollLock;
		case KeyCode::PrintScreen: return Scancode::PrintScreen;
		case KeyCode::Pause: return Scancode::Pause;
		case KeyCode::Menu: return Scancode::Menu;
		default: break;
	}
	if (code >= KeyCode::F1 && code <= KeyCode::F12) {
		const auto offset = static_cast<std::uint16_t>(code) - static_cast<std::uint16_t>(KeyCode::F1);
		return offset < 10 ? static_cast<Scancode>(static_cast<std::uint16_t>(Scancode::F1) + offset)
				   : static_cast<Scancode>(static_cast<std::uint16_t>(Scancode::F11)
							   + (offset - 10));
	}
	return Scancode::Unknown;
}

/**
 * @brief Scancode of the key that carries @p keysym in the unshifted level of a QWERTY layout.
 *
 * This is the fallback for an X server whose keycodes are not evdev-based, and it is also what
 * makes injected input possible without a server at all. It answers for the US layout, which is
 * the documented limit of a keysym table: a Dvorak user gets the position of the QWERTY letter
 * they typed, exactly as `SDL_Scancode` does.
 *
 * @param keysym Unshifted keysym of the key.
 * @return Its physical position, or @ref Scancode::Unknown.
 */
inline Scancode scancodeFromKeysym(std::uint32_t keysym) noexcept
{
	// The named keys first: they are the same in every layout and already have a translation.
	const X11KeyTranslation named = translateKeysym(keysym);
	if (named.code != KeyCode::Unknown) {
		const Scancode byCode = scancodeFromKeyCode(named.code);
		if (byCode != Scancode::Unknown) {
			return byCode;
		}
	}

	// A USB HID keyboard's letter block is not alphabetical, so the answer is a table. Both cases
	// name the same key, which is why `A` and `a` land in the same place.
	static constexpr Scancode kLetters[26] = {
		Scancode::A, Scancode::B, Scancode::C, Scancode::D, Scancode::E, Scancode::F,
		Scancode::G, Scancode::H, Scancode::I, Scancode::J, Scancode::K, Scancode::L,
		Scancode::M, Scancode::N, Scancode::O, Scancode::P, Scancode::Q, Scancode::R,
		Scancode::S, Scancode::T, Scancode::U, Scancode::V, Scancode::W, Scancode::X,
		Scancode::Y, Scancode::Z
	};
	if (keysym >= 0x61u && keysym <= 0x7au) { // `a`..`z`
		return kLetters[keysym - 0x61u];
	}
	if (keysym >= 0x41u && keysym <= 0x5au) { // `A`..`Z`
		return kLetters[keysym - 0x41u];
	}
	if (keysym >= 0x30u && keysym <= 0x39u) { // `0`..`9`, which run D1..D9 then D0
		const std::uint32_t digit = keysym - 0x30u;
		return static_cast<Scancode>(static_cast<std::uint16_t>(Scancode::D1) + (digit + 9u) % 10u);
	}

	switch (keysym) {
		case 0x2du: return Scancode::Minus;       // -
		case 0x3du: return Scancode::Equal;       // =
		case 0x5bu: return Scancode::LeftBracket; // [
		case 0x5du: return Scancode::RightBracket;// ]
		case 0x3bu: return Scancode::Semicolon;   // ;
		case 0x27u: return Scancode::Apostrophe;  // '
		case 0x60u: return Scancode::Grave;       // `
		case 0x5cu: return Scancode::Backslash;   // backslash
		case 0x2cu: return Scancode::Comma;       // ,
		case 0x2eu: return Scancode::Period;      // .
		case 0x2fu: return Scancode::Slash;       // /
		default: return Scancode::Unknown;
	}
}

/**
 * @brief Scancode of an X11 keycode, with the unshifted keysym as the fallback.
 *
 * An X server on Linux numbers its keycodes as `evdev + 8`, so the whole mapping is a
 * subtraction, a range check and - only when that fails, which means the server is not the one
 * this backends assumes - the keysym table.
 *
 * @param keycode The keycode from the event.
 * @param unshiftedKeysym `XkbKeycodeToKeysym`/`xcb_key_symbols_get_keysym` at level 0.
 * @return The physical position, or @ref Scancode::Unknown.
 */
inline Scancode scancodeFromX11Keycode(unsigned keycode, std::uint32_t unshiftedKeysym) noexcept
{
	/// The offset a Linux X server applies to a Linux input-event code.
	constexpr unsigned kEvdevOffset = 8;
	if (keycode > kEvdevOffset && keycode <= kEvdevOffset + 0xffu) {
		const auto candidate = static_cast<Scancode>(static_cast<std::uint16_t>(keycode - kEvdevOffset));
		if (isNamedScancode(candidate)) {
			return candidate;
		}
	}
	return scancodeFromKeysym(unshiftedKeysym);
}

}
}
#endif // SPHX11KEYSYMS_HPP
