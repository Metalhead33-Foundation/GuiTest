#ifndef SPHWINDOWSTATE_HPP
#define SPHWINDOWSTATE_HPP
/**
 * @file SphWindowState.hpp
 * @brief The bookkeeping every window backend keeps, and the value each field starts at.
 *
 * A backend has to remember what the *host asked for* as well as what the *system says*:
 * `show()` and `hide()` are requests, a `Resized` event is a fact, and `isVisible()` has to
 * answer for both. Six backends tracking eight fields by hand is six chances to forget one on
 * one path, so they all track this struct instead.
 *
 * It is a plain aggregate on purpose - no methods, no invariants, no policy. A backend writes
 * the field its system call changed and reads the field its accessor answers from, and the two
 * never disagree because there is only one copy of each.
 */
#include <Sepha/SphWindow.hpp>
#include <string>

namespace Sph {

/** @brief What a window backend remembers between calls. */
struct WindowState {
	/** @brief Client size the host last asked for, or the system last reported. */
	Extent size { 1280, 720 };
	/** @brief Screen position, or `{-1, -1}` while the system owns placement. */
	Position position {};
	/** @brief Title the host last set. */
	std::string title;
	/** @brief True while the window should be mapped. */
	bool visible = false;
	/** @brief True while the window should be fullscreen. */
	bool fullscreen = false;
	/** @brief Requested fullscreen mode. */
	FullscreenMode fullscreenMode = FullscreenMode::Windowed;
	/** @brief True while the window holds keyboard focus. */
	bool focused = false;
	/** @brief True while the window is iconified/minimized. */
	bool minimized = false;
	/** @brief True while the window is maximized. */
	bool maximized = false;
	/** @brief True while the window is fully occluded. */
	bool occluded = false;
	/** @brief True while the system pointer should be shown over the client area. */
	bool cursorVisible = true;
	/** @brief Standard hardware cursor shape last selected. */
	PointerCursorShape cursorShape = PointerCursorShape::Arrow;
	/** @brief True while a custom hardware cursor bitmap is installed. */
	bool customCursor = false;
	/** @brief Dimensions of the installed custom cursor bitmap. */
	Extent customCursorSize {};
	/** @brief Clamped hotspot of the installed custom cursor bitmap. */
	Position customCursorHotspot {};
	/** @brief True while relative pointer capture is requested. */
	bool relativePointerMode = false;
	/** @brief True while platform text input should be composed. */
	bool textInputEnabled = false;
	/** @brief True when a close was requested and not yet reported. */
	bool quitRequested = false;
	/** @brief Display and text scale; the 1:1 default until the backend reports something else. */
	WindowScale scale {};
	/** @brief Candidate-window anchor the host last reported, in client pixels. */
	TextInputCursor textInputCursor {};
	/** @brief Keyboard input language tag; a desktop default until the backend reports one. */
	std::string inputLanguage { "en-US" };
	/** @brief Owner window the host last asked for, or null. */
	Window* owner = nullptr;
	/** @brief True while the host asked for a modal window. */
	bool modal = false;
};

/**
 * @brief Fills the fields a creation request asks for.
 * @param descriptor What the host asked for.
 * @return The initial state; the remaining fields keep their defaults.
 */
inline WindowState windowStateFrom(const WindowDescriptor& descriptor)
{
	WindowState state;
	state.size = descriptor.size;
	state.position = descriptor.position;
	state.title.assign(descriptor.title);
	// A descriptor that asks to start hidden stays unmapped until `show()`.
	state.visible = !descriptor.hidden;
	state.fullscreen = descriptor.fullscreen;
	state.fullscreenMode = descriptor.fullscreen
		? FullscreenMode::BorderlessFullscreen : FullscreenMode::Windowed;
	return state;
}

}
#endif // SPHWINDOWSTATE_HPP
