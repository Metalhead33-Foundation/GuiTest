#include "Headless.hpp"
#include <array>
#include <Lotte/GFX/LteImageConvert.hpp>
#include <Euphemy/Media/Image/EuphPNG.hpp>
#include <Euphemy/Io/EuphStdfileWrapper.hpp>
#include <nlohmann/json.hpp>
#include <SDL2/SDL.h>
#include <SDL2/SDL_syswm.h>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <unistd.h>
#include <sys/types.h>
#include <sys/wait.h>
#if defined(__unix__) && !defined(__APPLE__)
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#define SANDBOX_HEADLESS_X11 1
#else
#define SANDBOX_HEADLESS_X11 0
#endif

namespace Sandbox {

namespace {

/// @brief The virtual X server this process started, or `-1`.
pid_t displayPid = -1;
/// @brief The display name it was started on, for the log line and for teardown.
std::string displayName;

/// @brief True when a server actually answers on `:number`.
///
/// The socket file is not enough: a killed server leaves one behind, and a stale socket makes every
/// later run believe the display is taken and refuse to start. Opening the display is the only test
/// that distinguishes "in use" from "left over".
bool displayReady(const std::string& number)
{
#if SANDBOX_HEADLESS_X11
	const std::string name = ":" + number;
	Display* display = XOpenDisplay(name.c_str());
	if (display == nullptr) {
		return false;
	}
	XCloseDisplay(display);
	return true;
#else
	(void)number;
	return false;
#endif
}

#if SANDBOX_HEADLESS_X11
/// @brief Swallows X protocol errors while a capture is taken; see @ref captureWindowPng.
int ignoreXErrors(Display*, XErrorEvent*)
{
	return 0;
}
#endif

/// @brief Reads a string member, or the fallback when it is absent or not a string.
std::string stringOf(const nlohmann::json& object, const char* key, const std::string& fallback)
{
	const auto found = object.find(key);
	return found != object.end() && found->is_string() ? found->get<std::string>() : fallback;
}

/// @brief Reads a two-element `[x, y]` array; anything else is the origin.
glm::fvec2 pointOf(const nlohmann::json& object, const char* key)
{
	const auto found = object.find(key);
	if (found == object.end() || !found->is_array() || found->size() != 2u) {
		return glm::fvec2(0.0f);
	}
	return glm::fvec2((*found)[0].get<float>(), (*found)[1].get<float>());
}

} // namespace

HeadlessOptions parseHeadlessArguments(int& argc, char** argv)
{
	HeadlessOptions options;
	int write = 1;
	for (int read = 1; read < argc; ++read) {
		const std::string argument = argv[read];
		if (argument == "--headless") {
			options.enabled = true;
		} else if (argument == "--out" && read + 1 < argc) {
			options.outDir = argv[++read];
		} else if (argument == "--steps" && read + 1 < argc) {
			options.stepsPath = argv[++read];
		} else {
			// Everything else is kept: `--theme` still works, and so does whatever a future mode
			// adds. Only the options this function owns are removed from the vector.
			argv[write++] = argv[read];
		}
	}
	for (int index = write; index < argc; ++index) {
		argv[index] = nullptr;
	}
	argc = write;
	return options;
}


bool ensureHeadlessDisplay(HeadlessOptions& options)
{
	(void)options;
	if (const char* existing = std::getenv("DISPLAY"); existing != nullptr && *existing != '\0') {
		SDL_Log("Headless: using the existing display %s", existing);
		return true;
	}
	// A free display number, starting from 99 and walking up: the same range `Xvfb` defaults to,
	// and low enough to stay out of the way of a desktop session.
	for (int number = 99; number < 160 && displayPid < 0; ++number) {
		const std::string numberText = std::to_string(number);
		if (displayReady(numberText)) {
			continue;
		}
		const std::string name = ":" + numberText;
		const pid_t pid = fork();
		if (pid < 0) {
			return false;
		}
		if (pid == 0) {
			// Child: exec the server. `-nolisten tcp` keeps it local, which is the whole point.
			execlp("Xvfb", "Xvfb", name.c_str(), "-screen", "0", "1280x800x24",
				   "-nolisten", "tcp", static_cast<char*>(nullptr));
			_exit(127);
		}
		for (int attempt = 0; attempt < 100 && !displayReady(numberText); ++attempt) {
			usleep(50 * 1000);
		}
		if (!displayReady(numberText)) {
			// A stale lock or socket from a killed server makes this number unusable; the next one may
			// be free, so a failure here is "try again", not "give up".
			kill(pid, SIGKILL);
			waitpid(pid, nullptr, 0);
			continue;
		}
		displayPid = pid;
		displayName = name;
	}
	if (displayPid < 0) {
		return false;
	}
	setenv("DISPLAY", displayName.c_str(), 1);
	SDL_Log("Headless: started Xvfb on %s (pid %d)", displayName.c_str(), int(displayPid));
	return true;
}

void releaseHeadlessDisplay()
{
	if (displayPid < 0) {
		return;
	}
	// SIGTERM, then reap: the socket has to be gone before the next run picks the same number.
	kill(displayPid, SIGTERM);
	for (int attempt = 0; attempt < 40; ++attempt) {
		int status = 0;
		if (waitpid(displayPid, &status, WNOHANG) == displayPid) {
			displayPid = -1;
			return;
		}
		usleep(25 * 1000);
	}
	kill(displayPid, SIGKILL);
	waitpid(displayPid, nullptr, 0);
	displayPid = -1;
}


std::vector<HeadlessStep> readHeadlessSteps(const std::string& path, std::string& error)
{
	std::vector<HeadlessStep> steps;
	std::ifstream input(path, std::ios::binary);
	if (!input.is_open()) {
		error = "cannot open '" + path + "'";
		return steps;
	}
	std::ostringstream collected;
	collected << input.rdbuf();
	const std::string text = collected.str();
	const nlohmann::json document = nlohmann::json::parse(text, nullptr, false);
	if (document.is_discarded() || !document.is_object()) {
		error = "'" + path + "' is not a JSON object";
		return steps;
	}
	const auto list = document.find("steps");
	if (list == document.end() || !list->is_array()) {
		error = "'" + path + "' has no \"steps\" array";
		return steps;
	}
	for (const nlohmann::json& entry : *list) {
		if (!entry.is_object()) {
			continue;
		}
		HeadlessStep step;
		if (entry.contains("move")) {
			step.kind = HeadlessStep::Kind::Move;
			step.point = pointOf(entry, "move");
		} else if (entry.contains("click")) {
			step.kind = HeadlessStep::Kind::Click;
			step.point = pointOf(entry, "click");
		} else if (entry.contains("drag")) {
			step.kind = HeadlessStep::Kind::Drag;
			const auto& drag = entry.at("drag");
			if (!drag.is_array() || drag.size() < 4 || !drag[0].is_number()
				|| !drag[1].is_number() || !drag[2].is_number() || !drag[3].is_number()) {
				continue;
			}
			step.point = glm::fvec2(float(drag[0].get<double>()), float(drag[1].get<double>()));
			step.endPoint = glm::fvec2(float(drag[2].get<double>()), float(drag[3].get<double>()));
		} else if (entry.contains("key")) {
			step.kind = HeadlessStep::Kind::Key;
			step.text = stringOf(entry, "key", std::string());
		} else if (entry.contains("press")) {
			step.kind = HeadlessStep::Kind::Press;
			step.text = stringOf(entry, "press", std::string());
		} else if (entry.contains("wait")) {
			step.kind = HeadlessStep::Kind::Wait;
			step.frames = std::max(1, entry.value("wait", 1));
		} else if (entry.contains("state")) {
			step.kind = HeadlessStep::Kind::State;
			step.text = stringOf(entry, "state", std::string("state"));
		} else if (entry.contains("frame")) {
			step.kind = HeadlessStep::Kind::Frame;
			step.text = stringOf(entry, "frame", std::string("frame"));
		} else {
			continue;
		}
		steps.push_back(std::move(step));
	}
	return steps;
}

Lotte::Gui::KeyEvent keyEventFromName(std::string_view name)
{
	Lotte::Gui::KeyEvent event;
	std::string key(name);
	if (key.rfind("shift+", 0) == 0) {
		event.modifiers = static_cast<Lotte::Gui::KeyModifiers>(Lotte::Gui::KeyModifier::Shift);
		key = key.substr(6);
	} else if (key.rfind("ctrl+", 0) == 0) {
		event.modifiers = static_cast<Lotte::Gui::KeyModifiers>(Lotte::Gui::KeyModifier::Control);
		key = key.substr(5);
	} else if (key.rfind("alt+", 0) == 0) {
		event.modifiers = static_cast<Lotte::Gui::KeyModifiers>(Lotte::Gui::KeyModifier::Alt);
		key = key.substr(4);
	}
	// A chord names its printable key by letter (`ctrl+a`): that is the one case a key code cannot
	// express, because the control chord never reaches the text input path.
	if (key.size() == 1 && key[0] >= 'a' && key[0] <= 'z') {
		event.character = char32_t(key[0]);
	}
	static const std::array<std::pair<std::string_view, Lotte::Gui::KeyCode>, 13> Names = {{
		{ "tab", Lotte::Gui::KeyCode::Tab },
		{ "enter", Lotte::Gui::KeyCode::Enter },
		{ "space", Lotte::Gui::KeyCode::Space },
		{ "f10", Lotte::Gui::KeyCode::F10 },
		{ "escape", Lotte::Gui::KeyCode::Escape },
		{ "left", Lotte::Gui::KeyCode::Left },
		{ "right", Lotte::Gui::KeyCode::Right },
		{ "up", Lotte::Gui::KeyCode::Up },
		{ "down", Lotte::Gui::KeyCode::Down },
		{ "home", Lotte::Gui::KeyCode::Home },
		{ "end", Lotte::Gui::KeyCode::End },
		{ "backspace", Lotte::Gui::KeyCode::Backspace },
		{ "delete", Lotte::Gui::KeyCode::Delete }
	}};
	for (const auto& [text, code] : Names) {
		if (key == text) {
			event.code = code;
			break;
		}
	}
	return event;
}

bool captureWindowPng(SDL_Window* window, const std::string& path, std::string& error)
{
#if SANDBOX_HEADLESS_X11
	if (window == nullptr) {
		error = "no window to capture";
		return false;
	}
	SDL_SysWMinfo info;
	SDL_VERSION(&info.version);
	if (SDL_GetWindowWMInfo(window, &info) != SDL_TRUE || info.subsystem != SDL_SYSWM_X11) {
		error = "the window is not an X11 window";
		return false;
	}
	Display* display = info.info.x11.display;
	const Window handle = info.info.x11.window;
	int windowWidth = 0;
	int windowHeight = 0;
	SDL_GetWindowSize(window, &windowWidth, &windowHeight);
	if (windowWidth <= 0 || windowHeight <= 0) {
		error = "the window has no size";
		return false;
	}
	// A capture can race a window that is being resized or remapped (toggling fullscreen does
	// exactly that), and Xlib's *default* error handler aborts the process on BadMatch. A local
	// handler turns "the window is mid-resize" into a failed attempt instead of a dead harness.
	XErrorHandler previousHandler = XSetErrorHandler(ignoreXErrors);
	XImage* image = nullptr;
	for (int attempt = 0; attempt < 5 && image == nullptr; ++attempt) {
		if (attempt > 0) {
			// The mode switch completes over a few frames; retrying is what turns a transient
			// BadMatch into the screenshot the step asked for.
			usleep(40 * 1000);
			SDL_GetWindowSize(window, &windowWidth, &windowHeight);
		}
		image = XGetImage(display, handle, 0, 0, unsigned(windowWidth),
						  unsigned(windowHeight), AllPlanes, ZPixmap);
		XSync(display, False);
	}
	if (image == nullptr) {
		// Last resort: the window may be unviewable while the mode settles, but its pixels are
		// still on the root. The window's own position is the only thing needed to crop them.
		int windowX = 0;
		int windowY = 0;
		SDL_GetWindowPosition(window, &windowX, &windowY);
		image = XGetImage(display, DefaultRootWindow(display), windowX, windowY,
						  unsigned(windowWidth), unsigned(windowHeight), AllPlanes, ZPixmap);
		XSync(display, False);
	}
	XSetErrorHandler(previousHandler);
	if (image == nullptr) {
		error = "XGetImage failed";
		return false;
	}
	// Braces, not parentheses: `Type target(w, h)` is a function declaration to a C++ parser.
	Lotte::Gfx::Rgba8Image target{unsigned(windowWidth), unsigned(windowHeight)};
	auto pixels = target.getPixels();
	for (int y = 0; y < windowHeight; ++y) {
		for (int x = 0; x < windowWidth; ++x) {
			// ZPixmap on a 24/32-bit visual holds 0x00RRGGBB. The channels are copied as they are:
			// this is a screenshot, not a colour-space decision.
			const unsigned long pixel = XGetPixel(image, x, y);
			auto& out = pixels[std::size_t(y) * std::size_t(windowWidth) + std::size_t(x)];
			out.r = std::uint8_t((pixel >> 16) & 0xFFu);
			out.g = std::uint8_t((pixel >> 8) & 0xFFu);
			out.b = std::uint8_t(pixel & 0xFFu);
			out.a = 255u;
		}
	}
	XDestroyImage(image);

	// A host file, wrapped in the standard-file device Euphemy's encoder expects: the output of a
	// test mode has to be a file the caller can open with any viewer.
	FILE* file = std::fopen(path.c_str(), "wb");
	if (file == nullptr) {
		error = "cannot open '" + path + "' for writing";
		return false;
	}
	{
		Euph::Io::StdfileWrapper device(file, Elv::Io::Mode::WRITE);
		Euph::Media::Image::PNG::encode(device,
			Euph::Media::Image::fromImageToDecodeTarget(target), 0.6f);
	}
	std::fclose(file);
	return true;
#else
	(void)window;
	(void)path;
	error = "window capture is only implemented for X11";
	return false;
#endif
}

} // namespace Sandbox
