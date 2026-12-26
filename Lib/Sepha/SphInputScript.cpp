/**
 * @file SphInputScript.cpp
 * @brief Implements SphInputScript.hpp: the tokenizer, the name tables and the replay loop.
 */
#include <Sepha/SphInputScript.hpp>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>

namespace Sph {
namespace {

/** @brief A name a script can use for a physical key. */
struct ScancodeEntry {
	/** @brief Lower-case name, as it appears in the script. */
	std::string_view name;
	/** @brief The position it means. */
	Scancode scancode;
};

/** @brief Every name `key` accepts besides the single letters, the digits and `f1`..`f12`. */
constexpr ScancodeEntry kScancodeNames[] = {
	{ "escape", Scancode::Escape }, { "esc", Scancode::Escape },
	{ "minus", Scancode::Minus }, { "equal", Scancode::Equal },
	{ "backspace", Scancode::Backspace }, { "tab", Scancode::Tab },
	{ "leftbracket", Scancode::LeftBracket }, { "rightbracket", Scancode::RightBracket },
	{ "enter", Scancode::Enter }, { "lctrl", Scancode::LeftControl },
	{ "semicolon", Scancode::Semicolon }, { "apostrophe", Scancode::Apostrophe },
	{ "grave", Scancode::Grave }, { "lshift", Scancode::LeftShift },
	{ "backslash", Scancode::Backslash }, { "comma", Scancode::Comma },
	{ "period", Scancode::Period }, { "slash", Scancode::Slash },
	{ "rshift", Scancode::RightShift }, { "kpmultiply", Scancode::KpMultiply },
	{ "lalt", Scancode::LeftAlt }, { "space", Scancode::Space },
	{ "caps", Scancode::CapsLock }, { "numlock", Scancode::NumLock },
	{ "scrolllock", Scancode::ScrollLock }, { "kpenter", Scancode::KpEnter },
	{ "rctrl", Scancode::RightControl }, { "kpdivide", Scancode::KpDivide },
	{ "printscreen", Scancode::PrintScreen }, { "ralt", Scancode::RightAlt },
	{ "home", Scancode::Home }, { "up", Scancode::Up }, { "pageup", Scancode::PageUp },
	{ "left", Scancode::Left }, { "right", Scancode::Right }, { "end", Scancode::End },
	{ "down", Scancode::Down }, { "pagedown", Scancode::PageDown },
	{ "insert", Scancode::Insert }, { "delete", Scancode::Delete },
	{ "pause", Scancode::Pause }, { "lsuper", Scancode::LeftSuper },
	{ "rsuper", Scancode::RightSuper }, { "menu", Scancode::Menu }
};

/** @brief The letter block, alphabetical so that the lookup is a subtraction. */
constexpr Scancode kLetters[26] = {
	Scancode::A, Scancode::B, Scancode::C, Scancode::D, Scancode::E, Scancode::F, Scancode::G,
	Scancode::H, Scancode::I, Scancode::J, Scancode::K, Scancode::L, Scancode::M, Scancode::N,
	Scancode::O, Scancode::P, Scancode::Q, Scancode::R, Scancode::S, Scancode::T, Scancode::U,
	Scancode::V, Scancode::W, Scancode::X, Scancode::Y, Scancode::Z
};

/** @brief Resolves a lower-case key name, or @ref Scancode::Unknown. */
Scancode scancodeFromName(std::string_view name) noexcept
{
	if (name.size() == 1) {
		const char character = name[0];
		if (character >= 'a' && character <= 'z') {
			return kLetters[character - 'a'];
		}
		if (character >= '0' && character <= '9') {
			// The digit row runs D1..D9 and then D0, which is where the discontinuity is.
			const int digit = character - '0';
			return static_cast<Scancode>(static_cast<int>(Scancode::D1) + (digit + 9) % 10);
		}
	}
	if (name.size() >= 2 && name.size() <= 3 && name[0] == 'f'
	    && std::isdigit(static_cast<unsigned char>(name[1]))) {
		const int index = std::atoi(std::string(name.substr(1)).c_str());
		if (index >= 1 && index <= 10) {
			return static_cast<Scancode>(static_cast<int>(Scancode::F1) + index - 1);
		}
		if (index == 11) {
			return Scancode::F11;
		}
		if (index == 12) {
			return Scancode::F12;
		}
	}
	for (const ScancodeEntry& entry : kScancodeNames) {
		if (entry.name == name) {
			return entry.scancode;
		}
	}
	return Scancode::Unknown;
}

/**
 * @brief The named @ref KeyCode a position also has, if it has one.
 *
 * Letters and digits deliberately answer @ref KeyCode::Unknown: they are exactly the keys whose
 * *meaning* depends on the layout, which is why the script names them by position.
 */
KeyCode keyCodeForScancode(Scancode scancode) noexcept
{
	switch (scancode) {
		case Scancode::Escape: return KeyCode::Escape;
		case Scancode::Enter: case Scancode::KpEnter: return KeyCode::Enter;
		case Scancode::Tab: return KeyCode::Tab;
		case Scancode::Backspace: return KeyCode::Backspace;
		case Scancode::Delete: return KeyCode::Delete;
		case Scancode::Insert: return KeyCode::Insert;
		case Scancode::Home: return KeyCode::Home;
		case Scancode::End: return KeyCode::End;
		case Scancode::PageUp: return KeyCode::PageUp;
		case Scancode::PageDown: return KeyCode::PageDown;
		case Scancode::Left: return KeyCode::Left;
		case Scancode::Right: return KeyCode::Right;
		case Scancode::Up: return KeyCode::Up;
		case Scancode::Down: return KeyCode::Down;
		case Scancode::Space: return KeyCode::Space;
		case Scancode::LeftShift: return KeyCode::LeftShift;
		case Scancode::RightShift: return KeyCode::RightShift;
		case Scancode::LeftControl: return KeyCode::LeftControl;
		case Scancode::RightControl: return KeyCode::RightControl;
		case Scancode::LeftAlt: return KeyCode::LeftAlt;
		case Scancode::RightAlt: return KeyCode::RightAlt;
		case Scancode::LeftSuper: return KeyCode::LeftSuper;
		case Scancode::RightSuper: return KeyCode::RightSuper;
		case Scancode::CapsLock: return KeyCode::CapsLock;
		case Scancode::NumLock: return KeyCode::NumLock;
		case Scancode::ScrollLock: return KeyCode::ScrollLock;
		case Scancode::PrintScreen: return KeyCode::PrintScreen;
		case Scancode::Pause: return KeyCode::Pause;
		case Scancode::Menu: return KeyCode::Menu;
		default: break;
	}
	// F1..F10 and F11/F12 are contiguous in both enums, so two runs cover the block.
	const int value = static_cast<int>(scancode);
	const int first = static_cast<int>(Scancode::F1);
	if (value >= first && value <= first + 9) {
		return static_cast<KeyCode>(static_cast<int>(KeyCode::F1) + value - first);
	}
	if (value == static_cast<int>(Scancode::F11)) {
		return KeyCode::F11;
	}
	if (value == static_cast<int>(Scancode::F12)) {
		return KeyCode::F12;
	}
	return KeyCode::Unknown;
}

/** @brief Maps a button name to the pointer button, or throws naming the line. */
MouseButton buttonFromName(std::string_view name, std::size_t line)
{
	if (name == "left") {
		return MouseButton::Left;
	}
	if (name == "middle") {
		return MouseButton::Middle;
	}
	if (name == "right") {
		return MouseButton::Right;
	}
	if (name == "extra1" || name == "back") {
		return MouseButton::Extra1;
	}
	if (name == "extra2" || name == "forward") {
		return MouseButton::Extra2;
	}
	throw std::invalid_argument("input script line " + std::to_string(line)
				    + ": unknown mouse button `" + std::string(name) + "`");
}

/** @brief Maps a touch phase name, or throws naming the line. */
TouchPhase touchPhaseFromName(std::string_view name, std::size_t line)
{
	if (name == "down" || name == "began" || name == "begin") {
		return TouchPhase::Began;
	}
	if (name == "move" || name == "moved") {
		return TouchPhase::Moved;
	}
	if (name == "up" || name == "ended" || name == "end") {
		return TouchPhase::Ended;
	}
	if (name == "cancel" || name == "cancelled" || name == "canceled") {
		return TouchPhase::Cancelled;
	}
	throw std::invalid_argument("input script line " + std::to_string(line)
				    + ": unknown touch phase `" + std::string(name) + "`");
}

/** @brief Maps a gamepad button name, or throws naming the line. */
GamepadButton gamepadButtonFromName(std::string_view name, std::size_t line)
{
	if (name == "a") return GamepadButton::A;
	if (name == "b") return GamepadButton::B;
	if (name == "x") return GamepadButton::X;
	if (name == "y") return GamepadButton::Y;
	if (name == "back" || name == "select") return GamepadButton::Back;
	if (name == "start") return GamepadButton::Start;
	if (name == "guide" || name == "home") return GamepadButton::Guide;
	if (name == "lstick" || name == "leftstick") return GamepadButton::LeftStick;
	if (name == "rstick" || name == "rightstick") return GamepadButton::RightStick;
	if (name == "lb" || name == "leftshoulder" || name == "l1") {
		return GamepadButton::LeftShoulder;
	}
	if (name == "rb" || name == "rightshoulder" || name == "r1") {
		return GamepadButton::RightShoulder;
	}
	if (name == "up" || name == "dpadup") return GamepadButton::DpadUp;
	if (name == "down" || name == "dpaddown") return GamepadButton::DpadDown;
	if (name == "left" || name == "dpadleft") return GamepadButton::DpadLeft;
	if (name == "right" || name == "dpadright") return GamepadButton::DpadRight;
	throw std::invalid_argument("input script line " + std::to_string(line)
				    + ": unknown gamepad button `" + std::string(name) + "`");
}

/** @brief Maps a gamepad axis name, or throws naming the line. */
GamepadAxis gamepadAxisFromName(std::string_view name, std::size_t line)
{
	if (name == "lx" || name == "leftx") return GamepadAxis::LeftX;
	if (name == "ly" || name == "lefty") return GamepadAxis::LeftY;
	if (name == "rx" || name == "rightx") return GamepadAxis::RightX;
	if (name == "ry" || name == "righty") return GamepadAxis::RightY;
	if (name == "lt" || name == "lefttrigger") return GamepadAxis::LeftTrigger;
	if (name == "rt" || name == "righttrigger") return GamepadAxis::RightTrigger;
	throw std::invalid_argument("input script line " + std::to_string(line)
				    + ": unknown gamepad axis `" + std::string(name) + "`");
}

/** @brief Maps a gesture kind name, or throws naming the line. */
GestureKind gestureKindFromName(std::string_view name, std::size_t line)
{
	if (name == "tap") return GestureKind::Tap;
	if (name == "doubletap" || name == "double_tap") return GestureKind::DoubleTap;
	if (name == "longpress" || name == "long_press") return GestureKind::LongPress;
	if (name == "pan") return GestureKind::Pan;
	if (name == "pinch") return GestureKind::Pinch;
	if (name == "rotate") return GestureKind::Rotate;
	if (name == "swipe") return GestureKind::Swipe;
	throw std::invalid_argument("input script line " + std::to_string(line)
				    + ": unknown gesture `" + std::string(name) + "`");
}

/** @brief One word of a line, and whether it came from a quoted string. */
struct Token {
	/** @brief The text, with escapes already resolved. */
	std::string text;
	/** @brief True when the script wrote it between double quotes. */
	bool quoted = false;
};

/** @brief Splits one line into tokens; a `#` outside a string starts a comment. */
std::vector<Token> tokenize(std::string_view line, std::size_t lineNumber)
{
	std::vector<Token> tokens;
	std::size_t index = 0;
	while (index < line.size()) {
		const char character = line[index];
		if (character == ' ' || character == '\t' || character == '\r') {
			++index;
			continue;
		}
		if (character == '#') {
			break;
		}
		Token token;
		if (character == '"') {
			token.quoted = true;
			++index;
			bool closed = false;
			while (index < line.size()) {
				const char inner = line[index++];
				if (inner == '"') {
					closed = true;
					break;
				}
				if (inner == '\\' && index < line.size()) {
					const char escaped = line[index++];
					switch (escaped) {
						case 'n': token.text.push_back('\n'); break;
						case 't': token.text.push_back('\t'); break;
						case '\\': token.text.push_back('\\'); break;
						case '"': token.text.push_back('"'); break;
						default: token.text.push_back(escaped); break;
					}
					continue;
				}
				token.text.push_back(inner);
			}
			if (!closed) {
				throw std::invalid_argument("input script line " + std::to_string(lineNumber)
							    + ": unterminated string");
			}
		} else {
			while (index < line.size() && line[index] != ' ' && line[index] != '\t'
			       && line[index] != '\r' && line[index] != '#') {
				token.text.push_back(line[index++]);
			}
		}
		tokens.push_back(std::move(token));
	}
	return tokens;
}

/** @brief Throws unless the line has at least @p count tokens. */
void requireTokens(const std::vector<Token>& tokens, std::size_t count, std::size_t line)
{
	if (tokens.size() < count) {
		throw std::invalid_argument("input script line " + std::to_string(line) + ": `"
					    + tokens[0].text + "` needs " + std::to_string(count - 1)
					    + " argument(s)");
	}
}

/** @brief Parses an integer argument, or throws naming the line. */
int asInt(const Token& token, std::size_t line)
{
	try {
		std::size_t consumed = 0;
		const int value = std::stoi(token.text, &consumed);
		if (consumed == token.text.size()) {
			return value;
		}
	} catch (const std::exception&) {
	}
	throw std::invalid_argument("input script line " + std::to_string(line) + ": `" + token.text
				    + "` is not an integer");
}

/** @brief Parses a floating-point argument, or throws naming the line. */
float asFloat(const Token& token, std::size_t line)
{
	try {
		std::size_t consumed = 0;
		const float value = std::stof(token.text, &consumed);
		if (consumed == token.text.size()) {
			return value;
		}
	} catch (const std::exception&) {
	}
	throw std::invalid_argument("input script line " + std::to_string(line) + ": `" + token.text
				    + "` is not a number");
}

/** @brief Parses a `+`-separated list of drag effects, or throws naming the line. */
DragDropEffects effectsFromToken(const Token& token, std::size_t line)
{
	DragDropEffects effects = 0;
	std::string_view remaining = token.text;
	while (!remaining.empty()) {
		const std::size_t plus = remaining.find('+');
		const std::string_view part = remaining.substr(0, plus);
		DragDropEffect effect = DragDropEffect::None;
		if (!parseDragDropEffect(part, effect)) {
			throw std::invalid_argument("input script line " + std::to_string(line) + ": `"
						    + std::string(part) + "` is not a drag effect");
		}
		effects = static_cast<DragDropEffects>(effects | static_cast<DragDropEffects>(effect));
		if (plus == std::string_view::npos) {
			break;
		}
		remaining = remaining.substr(plus + 1);
	}
	return effects;
}

}

InputScript InputScript::parse(std::string_view text)
{
	InputScript script;
	std::size_t lineNumber = 0;
	std::size_t begin = 0;
	while (begin <= text.size()) {
		std::size_t end = text.find('\n', begin);
		const bool last = end == std::string_view::npos;
		if (last) {
			end = text.size();
		}
		const std::string_view line = text.substr(begin, end - begin);
		++lineNumber;
		begin = end + 1;

		const std::vector<Token> tokens = tokenize(line, lineNumber);
		if (tokens.empty()) {
			if (last) {
				break;
			}
			continue;
		}

		const std::string& command = tokens[0].text;
		InputStep step;
		if (command == "key") {
			requireTokens(tokens, 2, lineNumber);
			const Scancode scancode = scancodeFromName(tokens[1].text);
			if (scancode == Scancode::Unknown) {
				throw std::invalid_argument("input script line " + std::to_string(lineNumber)
							    + ": unknown key `" + tokens[1].text + "`");
			}
			bool pressed = true;
			if (tokens.size() >= 3) {
				if (tokens[2].text == "up" || tokens[2].text == "release") {
					pressed = false;
				} else if (tokens[2].text != "down" && tokens[2].text != "press") {
					throw std::invalid_argument(
						"input script line " + std::to_string(lineNumber)
						+ ": expected `down` or `up`, got `" + tokens[2].text
						+ "`");
				}
			}
			step.kind = InputStep::Kind::Event;
			step.event.kind = EventKind::Key;
			step.event.key.code = keyCodeForScancode(scancode);
			step.event.key.scancode = scancode;
			step.event.key.pressed = pressed;
		} else if (command == "text" || command == "textediting") {
			// Committed text and a pre-edit have the same shape here; only the event kind and the
			// payload type differ, and the caret is -1 because a script has no IME to ask.
			requireTokens(tokens, 2, lineNumber);
			const std::string& bytes = tokens[1].text;
			if (bytes.size() > maxTextBytes) {
				throw std::invalid_argument(
					"input script line " + std::to_string(lineNumber) + ": `"
					+ bytes.substr(0, 12) + "...` does not fit in " 
					+ std::to_string(maxTextBytes) + " bytes");
			}
			if (command == "text") {
				step.kind = InputStep::Kind::Event;
				step.event.kind = EventKind::Text;
				std::memcpy(step.event.text.text, bytes.data(), bytes.size());
				step.event.text.length = static_cast<std::uint8_t>(bytes.size());
			} else {
				step.kind = InputStep::Kind::Event;
				step.event.kind = EventKind::TextEditing;
				std::memcpy(step.event.textEditing.text, bytes.data(), bytes.size());
				step.event.textEditing.length = static_cast<std::uint8_t>(bytes.size());
				// Optional pre-edit caret in bytes; a script has no IME, so omitting it keeps the
				// default `-1` ("the system reports none").
				if (tokens.size() >= 3) {
					step.event.textEditing.cursor = asInt(tokens[2], lineNumber);
				}
			}
		} else if (command == "dragenter" || command == "dragover" || command == "drop") {
			requireTokens(tokens, 4, lineNumber);
			step.kind = InputStep::Kind::Event;
			step.event.kind = command == "dragenter" ? EventKind::DragEnter
				: (command == "dragover" ? EventKind::DragOver : EventKind::Drop);
			step.event.drag.x = asInt(tokens[1], lineNumber);
			step.event.drag.y = asInt(tokens[2], lineNumber);
			step.event.drag.allowed = effectsFromToken(tokens[3], lineNumber);
			if (tokens.size() >= 5) {
				step.event.drag.proposed = effectsFromToken(tokens[4], lineNumber);
			}
		} else if (command == "dragleave") {
			step.kind = InputStep::Kind::Event;
			step.event.kind = EventKind::DragLeave;
		} else if (command == "language") {
			requireTokens(tokens, 2, lineNumber);
			const std::string& tag = tokens[1].text;
			if (tag.size() > maxLanguageBytes) {
				throw std::invalid_argument("input script line " + std::to_string(lineNumber)
					+ ": language tag does not fit in "
					+ std::to_string(maxLanguageBytes) + " bytes");
			}
			step.kind = InputStep::Kind::Event;
			step.event.kind = EventKind::Window;
			step.event.window.kind = WindowEventKind::InputLanguageChanged;
			std::memcpy(step.event.window.language.language, tag.data(), tag.size());
			step.event.window.language.length = static_cast<std::uint8_t>(tag.size());
		} else if (command == "move") {
			requireTokens(tokens, 3, lineNumber);
			step.kind = InputStep::Kind::Event;
			step.event.kind = EventKind::MouseMove;
			step.event.mouseMove.x = asInt(tokens[1], lineNumber);
			step.event.mouseMove.y = asInt(tokens[2], lineNumber);
		} else if (command == "rawmove") {
			requireTokens(tokens, 3, lineNumber);
			step.kind = InputStep::Kind::Event;
			step.event.kind = EventKind::MouseMove;
			step.event.mouseMove.raw = true;
			step.event.mouseMove.rawDx = asFloat(tokens[1], lineNumber);
			step.event.mouseMove.rawDy = asFloat(tokens[2], lineNumber);
			step.event.mouseMove.dx = static_cast<int>(std::lround(step.event.mouseMove.rawDx));
			step.event.mouseMove.dy = static_cast<int>(std::lround(step.event.mouseMove.rawDy));
		} else if (command == "click") {
			step.kind = InputStep::Kind::Event;
			step.event.kind = EventKind::MouseButton;
			step.event.mouseButton.pressed = true;
			if (tokens.size() >= 2) {
				step.event.mouseButton.button = buttonFromName(tokens[1].text, lineNumber);
			}
			if (tokens.size() >= 3) {
				if (tokens[2].text == "up" || tokens[2].text == "release") {
					step.event.mouseButton.pressed = false;
				} else if (tokens[2].text != "down" && tokens[2].text != "press") {
					throw std::invalid_argument(
						"input script line " + std::to_string(lineNumber)
						+ ": expected `down` or `up`, got `" + tokens[2].text
						+ "`");
				}
			}
		} else if (command == "wheel") {
			requireTokens(tokens, 3, lineNumber);
			step.kind = InputStep::Kind::Event;
			step.event.kind = EventKind::MouseWheel;
			step.event.mouseWheel.deltaX = asFloat(tokens[1], lineNumber);
			step.event.mouseWheel.deltaY = asFloat(tokens[2], lineNumber);
		} else if (command == "touch") {
			requireTokens(tokens, 5, lineNumber);
			step.kind = InputStep::Kind::Event;
			step.event.kind = EventKind::Touch;
			step.event.touch.phase = touchPhaseFromName(tokens[1].text, lineNumber);
			step.event.touch.id = static_cast<std::uint32_t>(asInt(tokens[2], lineNumber));
			step.event.touch.x = asInt(tokens[3], lineNumber);
			step.event.touch.y = asInt(tokens[4], lineNumber);
			if (tokens.size() >= 6) {
				step.event.touch.pressure = asFloat(tokens[5], lineNumber);
			}
		} else if (command == "gamepad") {
			requireTokens(tokens, 3, lineNumber);
			step.kind = InputStep::Kind::Event;
			if (tokens[1].text == "connect" || tokens[1].text == "disconnect") {
				step.event.kind = EventKind::GamepadDevice;
				step.event.gamepadDevice.connected = (tokens[1].text == "connect");
				step.event.gamepadDevice.pad =
					static_cast<std::uint32_t>(asInt(tokens[2], lineNumber));
			} else if (tokens[1].text == "button") {
				requireTokens(tokens, 4, lineNumber);
				step.event.kind = EventKind::GamepadButton;
				step.event.gamepadButton.button =
					gamepadButtonFromName(tokens[2].text, lineNumber);
				if (tokens[3].text == "up" || tokens[3].text == "release") {
					step.event.gamepadButton.pressed = false;
				} else if (tokens[3].text == "down"
					   || tokens[3].text == "press") {
					step.event.gamepadButton.pressed = true;
				} else {
					throw std::invalid_argument(
						"input script line " + std::to_string(lineNumber)
						+ ": expected `down` or `up`, got `"
						+ tokens[3].text + "`");
				}
				if (tokens.size() >= 5) {
					step.event.gamepadButton.pad =
						static_cast<std::uint32_t>(
							asInt(tokens[4], lineNumber));
				}
			} else if (tokens[1].text == "axis") {
				requireTokens(tokens, 4, lineNumber);
				step.event.kind = EventKind::GamepadAxis;
				step.event.gamepadAxis.axis =
					gamepadAxisFromName(tokens[2].text, lineNumber);
				step.event.gamepadAxis.value = asFloat(tokens[3], lineNumber);
				if (tokens.size() >= 5) {
					step.event.gamepadAxis.pad =
						static_cast<std::uint32_t>(
							asInt(tokens[4], lineNumber));
				}
			} else {
				throw std::invalid_argument(
					"input script line " + std::to_string(lineNumber)
					+ ": expected `button`, `axis`, `connect`, or `disconnect`, got `"
					+ tokens[1].text + "`");
			}
		} else if (command == "gesture") {
			requireTokens(tokens, 4, lineNumber);
			step.kind = InputStep::Kind::Event;
			step.event.kind = EventKind::Gesture;
			step.event.gesture.kind = gestureKindFromName(tokens[1].text, lineNumber);
			step.event.gesture.x = asInt(tokens[2], lineNumber);
			step.event.gesture.y = asInt(tokens[3], lineNumber);
			if (step.event.gesture.kind == GestureKind::Pan
			    || step.event.gesture.kind == GestureKind::Swipe) {
				requireTokens(tokens, 6, lineNumber);
				step.event.gesture.deltaX = asFloat(tokens[4], lineNumber);
				step.event.gesture.deltaY = asFloat(tokens[5], lineNumber);
			} else if (step.event.gesture.kind == GestureKind::Pinch) {
				requireTokens(tokens, 5, lineNumber);
				step.event.gesture.scale = asFloat(tokens[4], lineNumber);
				step.event.gesture.fingers = 2;
			} else if (step.event.gesture.kind == GestureKind::Rotate) {
				requireTokens(tokens, 5, lineNumber);
				step.event.gesture.rotation = asFloat(tokens[4], lineNumber);
				step.event.gesture.fingers = 2;
			}
		} else if (command == "resize") {
			requireTokens(tokens, 3, lineNumber);
			step.kind = InputStep::Kind::Resize;
			step.size = Extent { asInt(tokens[1], lineNumber), asInt(tokens[2], lineNumber) };
		} else if (command == "window_move") {
			requireTokens(tokens, 3, lineNumber);
			step.kind = InputStep::Kind::MoveWindow;
			step.position = Position { asInt(tokens[1], lineNumber),
						   asInt(tokens[2], lineNumber) };
		} else if (command == "wait") {
			requireTokens(tokens, 2, lineNumber);
			step.kind = InputStep::Kind::Wait;
			step.milliseconds = asInt(tokens[1], lineNumber);
			if (step.milliseconds < 0) {
				throw std::invalid_argument("input script line "
							    + std::to_string(lineNumber)
							    + ": `wait` needs a non-negative duration");
			}
		} else if (command == "close") {
			step.kind = InputStep::Kind::Close;
		} else {
			throw std::invalid_argument("input script line " + std::to_string(lineNumber)
						    + ": unknown command `" + command + "`");
		}
		script.steps_.push_back(step);
		if (last) {
			break;
		}
	}
	return script;
}

void InputScript::play(Window& window) const
{
	for (const InputStep& step : steps_) {
		switch (step.kind) {
			case InputStep::Kind::Event:
				window.injectEvent(step.event);
				break;
			case InputStep::Kind::Wait:
				window.waitForEvents(step.milliseconds);
				break;
			case InputStep::Kind::Resize:
				window.resize(step.size);
				break;
			case InputStep::Kind::MoveWindow:
				window.move(step.position);
				break;
			case InputStep::Kind::Close:
				window.requestClose();
				break;
		}
	}
}

}
