#ifndef SPHSCANCODE_HPP
#define SPHSCANCODE_HPP
/**
 * @file SphScancode.hpp
 * @brief Small shared helpers for translating platform key positions to @ref Sph::Scancode.
 */
#include <Sepha/SphWindow.hpp>
#include <cstdint>

namespace Sph {

/** @brief Maps a Linux evdev key code to the matching named physical position. */
inline Scancode scancodeFromEvdev(std::uint32_t code) noexcept
{
	if (code > 0xffffu) {
		return Scancode::Unknown;
	}
	const auto candidate = static_cast<Scancode>(static_cast<std::uint16_t>(code));
	return isNamedScancode(candidate) ? candidate : Scancode::Unknown;
}

/**
 * @brief Physical position implied by a named @ref KeyCode.
 *
 * Printable keys have no layout-independent meaning here, so their @ref KeyCode is
 * @ref KeyCode::Unknown and the caller supplies the platform's position code instead.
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
		const auto offset = static_cast<std::uint16_t>(code)
			- static_cast<std::uint16_t>(KeyCode::F1);
		return offset < 10
			? static_cast<Scancode>(static_cast<std::uint16_t>(Scancode::F1) + offset)
			: static_cast<Scancode>(static_cast<std::uint16_t>(Scancode::F11)
						+ (offset - 10));
	}
	return Scancode::Unknown;
}

} // namespace Sph

#endif // SPHSCANCODE_HPP
