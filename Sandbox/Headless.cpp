#include "Headless.hpp"
#include <Euphemy/Io/EuphFile.hpp>
#include "Log.hpp"
#include <array>
#include <Lotte/GFX/LteImageConvert.hpp>
#include <Lotte/GFX/LteShadowStability.hpp>
#include <Euphemy/Media/Image/EuphImageConvert.hpp>
#include <Euphemy/Media/Image/EuphPNG.hpp>
#include <Euphemy/Io/EuphStdfileWrapper.hpp>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>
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
		} else if (argument == "--fixed-dt" && read + 1 < argc) {
			options.fixedDelta = std::max(0.0f, std::strtof(argv[++read], nullptr));
		} else if (argument == "--shadow-report" && read + 1 < argc) {
			options.shadowReportDir = argv[++read];
		} else if (argument == "--report" && read + 1 < argc) {
			options.shadowReportPath = argv[++read];
		} else if (argument == "--profile") {
			options.profile = true;
		} else if (argument == "--graph-materials") {
			options.graphMaterials = true;
		} else if (argument == "--ssd") {
			options.screenSpaceDisplacement = true;
		} else if (argument == "--ssd-scale" && read + 1 < argc) {
			options.screenSpaceDisplacement = true;
			options.screenSpaceDisplacementScale = std::max(0.0f, std::strtof(argv[++read], nullptr));
		} else if (argument.rfind("--renderer=", 0) == 0) {
			std::string value = argument.substr(11);
			std::transform(value.begin(), value.end(), value.begin(),
				[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			options.renderer = std::move(value);
		} else if (argument == "--renderer" && read + 1 < argc) {
			std::string value = argv[++read];
			std::transform(value.begin(), value.end(), value.begin(),
				[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			options.renderer = std::move(value);
		} else if (argument == "--backend" && read + 1 < argc) {
			std::string value = argv[++read];
			std::string lower = value;
			std::transform(lower.begin(), lower.end(), lower.begin(),
				[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			if (lower == "vulkan" || lower == "vk") {
				options.backendLibrary = "libKaldiVK.so";
			} else if (lower == "gl" || lower == "opengl") {
				options.backendLibrary = "libKaldiGL.so";
			} else if (lower == "gles" || lower == "gles2" || lower == "gles3") {
				options.backendLibrary = "libKaldiGLES.so";
			} else if (lower == "d3d11" || lower == "dx11") {
				options.backendLibrary = "libKaldiD3D11.so";
			} else if (lower == "d3d12" || lower == "dx12") {
				options.backendLibrary = "libKaldiD3D12.so";
			} else {
				options.backendLibrary = std::move(value);
			}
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
		Sandbox::log("Headless: using the existing display %s", existing);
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
	Sandbox::log("Headless: started Xvfb on %s (pid %d)", displayName.c_str(), int(displayPid));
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
	Euph::Io::File input(path.c_str(), Elv::Io::Mode::READ);
	if (!input.isValid()) {
		error = "cannot open '" + path + "'";
		return steps;
	}
	std::string text(input.size(), '\0');
	if (!text.empty())
		text.resize(input.read(text.data(), 1, text.size()));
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
		} else if (entry.contains("camera")) {
			const auto& camera = entry.at("camera");
			if (!camera.is_object()) {
				continue;
			}
			step.kind = HeadlessStep::Kind::Camera;
			const auto position = camera.find("position");
			if (position != camera.end() && position->is_array() && position->size() == 3u
				&& (*position)[0].is_number() && (*position)[1].is_number()
				&& (*position)[2].is_number()) {
				step.cameraPosition = glm::fvec3((*position)[0].get<float>(),
					(*position)[1].get<float>(), (*position)[2].get<float>());
				step.hasCameraPosition = true;
			}
			if (camera.contains("yaw") && camera["yaw"].is_number()) {
				step.cameraYaw = camera["yaw"].get<float>();
				step.hasCameraYaw = true;
			}
			if (camera.contains("pitch") && camera["pitch"].is_number()) {
				step.cameraPitch = camera["pitch"].get<float>();
				step.hasCameraPitch = true;
			}
			if (camera.contains("fov") && camera["fov"].is_number()) {
				step.cameraFov = camera["fov"].get<float>();
				step.hasCameraFov = true;
			}
			if (!step.hasCameraPosition && !step.hasCameraYaw && !step.hasCameraPitch
				&& !step.hasCameraFov) {
				continue;
			}
		} else if (entry.contains("wait")) {
			step.kind = HeadlessStep::Kind::Wait;
			step.frames = std::max(1, entry.value("wait", 1));
		} else if (entry.contains("waitScene")) {
			step.kind = HeadlessStep::Kind::WaitScene;
			// The value is an optional frame budget; `true` uses the default, a number overrides it,
			// and zero means "until the process ends or the scene reports a failure".
			const auto& value = entry["waitScene"];
			step.frames = value.is_number_integer()
				? std::max(0, value.get<int>()) : 120000;
		} else if (entry.contains("quit")) {
			step.kind = HeadlessStep::Kind::Quit;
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
	static const std::array<std::pair<std::string_view, Lotte::Gui::KeyCode>, 14> Names = {{
		{ "tab", Lotte::Gui::KeyCode::Tab },
		{ "enter", Lotte::Gui::KeyCode::Enter },
		{ "space", Lotte::Gui::KeyCode::Space },
		{ "f10", Lotte::Gui::KeyCode::F10 },
		{ "f3", Lotte::Gui::KeyCode::F3 },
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

Sph::KeyEvent sephaKeyEventOf(const Lotte::Gui::KeyEvent& event)
{
	// Explicit rather than a cast, for the same reason `GameSystem`'s `guiKeyCodeOf()` is: the two
	// vocabularies are aligned, not shared, and `Sph::KeyCode` is a superset - so the enumerators
	// do not line up and a cast would be a coincidence rather than a mapping.
	Sph::KeyEvent key;
	switch (event.code) {
		case Lotte::Gui::KeyCode::Backspace: key.code = Sph::KeyCode::Backspace; break;
		case Lotte::Gui::KeyCode::Delete: key.code = Sph::KeyCode::Delete; break;
		case Lotte::Gui::KeyCode::Left: key.code = Sph::KeyCode::Left; break;
		case Lotte::Gui::KeyCode::Right: key.code = Sph::KeyCode::Right; break;
		case Lotte::Gui::KeyCode::Up: key.code = Sph::KeyCode::Up; break;
		case Lotte::Gui::KeyCode::Down: key.code = Sph::KeyCode::Down; break;
		case Lotte::Gui::KeyCode::Home: key.code = Sph::KeyCode::Home; break;
		case Lotte::Gui::KeyCode::End: key.code = Sph::KeyCode::End; break;
		case Lotte::Gui::KeyCode::PageUp: key.code = Sph::KeyCode::PageUp; break;
		case Lotte::Gui::KeyCode::PageDown: key.code = Sph::KeyCode::PageDown; break;
		case Lotte::Gui::KeyCode::Enter: key.code = Sph::KeyCode::Enter; break;
		case Lotte::Gui::KeyCode::Tab: key.code = Sph::KeyCode::Tab; break;
		case Lotte::Gui::KeyCode::Escape: key.code = Sph::KeyCode::Escape; break;
		case Lotte::Gui::KeyCode::Space: key.code = Sph::KeyCode::Space; break;
		case Lotte::Gui::KeyCode::F10: key.code = Sph::KeyCode::F10; break;
		case Lotte::Gui::KeyCode::F3: key.code = Sph::KeyCode::F3; break;
		case Lotte::Gui::KeyCode::Unknown: break;
	}
	// The 3D controls bind scancodes, not printable characters (`Scancode::W` is the key under
	// the finger on AZERTY too). The headless `press` step names a printable key, so translate the
	// six movement letters here in addition to the GUI key codes above.
	switch (event.character) {
		case U'w': key.scancode = Sph::Scancode::W; break;
		case U'a': key.scancode = Sph::Scancode::A; break;
		case U's': key.scancode = Sph::Scancode::S; break;
		case U'd': key.scancode = Sph::Scancode::D; break;
		case U'q': key.scancode = Sph::Scancode::Q; break;
		case U'e': key.scancode = Sph::Scancode::E; break;
		default: break;
	}
	// The modifier masks are the same four bits in the same order, so this one *is* a cast.
	key.modifiers = static_cast<Sph::KeyModifiers>(event.modifiers);
	key.character = event.character;
	// A scripted step stands for what a press does; the GUI acts on presses, and a release would
	// only repeat the same answer.
	key.pressed = true;
	key.repeat = false;
	return key;
}


bool captureWindowPng(Sph::Window& window, const std::string& path, std::string& error)
{
#if SANDBOX_HEADLESS_X11
	if (!window.isValid()) {
		error = "the window has no drawable";
		return false;
	}
	const Kld::SystemWindowInfo info = window.nativeWindowInfo();
	const Sph::Extent extent = window.clientSize();
	int windowWidth = extent.width;
	int windowHeight = extent.height;
	if (windowWidth <= 0 || windowHeight <= 0) {
		error = "the window has no size";
		return false;
	}
	// A `Display*` and the drawable's XID. An X11 window already carries both; an XCB window
	// carries the connection instead and no Xlib object at all - Sepha's XCB backend links no
	// Xlib by design - so this opens its own connection for the one call that needs one. XIDs are
	// server-wide (they are not per connection), so both connections address the same drawable.
	Display* display = nullptr;
	bool ownsDisplay = false;
	switch (info.system) {
		case Kld::WindowSystem::X11:
			display = static_cast<Display*>(info.display);
			break;
		case Kld::WindowSystem::Xcb:
			display = XOpenDisplay(nullptr);
			ownsDisplay = true;
			break;
		default:
			error = std::string("the window belongs to ") + std::string(Kld::windowSystemName(info.system))
				+ ", and a capture needs an X11-family one";
			return false;
	}
	if (display == nullptr) {
		error = "cannot open a display for the capture";
		return false;
	}
	// Every exit below has to give the connection back, so it is closed by scope rather than by
	// six copies of the same line.
	struct DisplayCloser {
		Display* display;
		bool owns;
		~DisplayCloser() { if (owns && display != nullptr) XCloseDisplay(display); }
	} closer{ display, ownsDisplay };
	const Window handle = static_cast<Window>(reinterpret_cast<std::uintptr_t>(info.window));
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
			const Sph::Extent retry = window.clientSize();
			if (retry.width > 0 && retry.height > 0) {
				windowWidth = retry.width;
				windowHeight = retry.height;
			}
		}
		image = XGetImage(display, handle, 0, 0, unsigned(windowWidth),
						  unsigned(windowHeight), AllPlanes, ZPixmap);
		XSync(display, False);
	}
	if (image == nullptr) {
		// Last resort: the window may be unviewable while the mode settles, but its pixels are
		// still on the root. The window's own position is the only thing needed to crop them.
		const Sph::Position origin = window.position();
		image = XGetImage(display, DefaultRootWindow(display), origin.x, origin.y,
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
	// The pixel layout is the *visual's*: a 24/32-bit visual holds 0x00RRGGBB, a 30-bit one (a
	// ten-bit presentation, `[Graphics] bTenBitOutput`) packs ten bits per channel behind its own
	// masks. Decode through the image's masks and scale each channel to eight bits, so a capture
	// of either visual is the same picture.
	const auto channelToByte = [](unsigned long pixel, unsigned long mask) -> std::uint8_t {
		if (mask == 0ul) {
			return 0u;
		}
		unsigned shift = 0u;
		while (((mask >> shift) & 1ul) == 0ul) {
			++shift;
		}
		const unsigned long field = (pixel & mask) >> shift;
		const unsigned long maximum = mask >> shift;
		return maximum == 0ul ? 0u
							  : std::uint8_t((field * 255ul + maximum / 2ul) / maximum);
	};
	for (int y = 0; y < windowHeight; ++y) {
		for (int x = 0; x < windowWidth; ++x) {
			// The channels are copied as they are: this is a screenshot, not a colour-space
			// decision.
			const unsigned long pixel = XGetPixel(image, x, y);
			auto& out = pixels[std::size_t(y) * std::size_t(windowWidth) + std::size_t(x)];
			out.r = channelToByte(pixel, image->red_mask);
			out.g = channelToByte(pixel, image->green_mask);
			out.b = channelToByte(pixel, image->blue_mask);
			out.a = 255u;
		}
	}
	XDestroyImage(image);

	// A host file through Euphemy's device wrapper: the output of a test mode has to be a file
	// the caller can open with any viewer.
	Euph::Io::File device(path.c_str(), Elv::Io::Mode::WRITE);
	if (!device.isValid()) {
		error = "cannot open '" + path + "' for writing";
		return false;
	}
	Euph::Media::Image::PNG::encode(device,
		Euph::Media::Image::fromImageToDecodeTarget(target), 0.6f);
	device.flush();
	return true;
#else
	(void)window;
	(void)path;
	error = "window capture is only implemented for X11";
	return false;
#endif
}

bool writeShadowReport(const std::string& frameDirectory, const std::string& outputPath,
					   std::string& error)
{
	std::vector<std::filesystem::path> files;
	std::error_code directoryError;
	for (const auto& entry :
		 std::filesystem::directory_iterator(frameDirectory, directoryError)) {
		if (directoryError)
			break;
		const std::filesystem::path& path = entry.path();
		if (path.extension() == ".png")
			files.push_back(path);
	}
	if (directoryError) {
		error = "cannot read frame directory '" + frameDirectory + "': "
			+ directoryError.message();
		return false;
	}
	std::sort(files.begin(), files.end());
	if (files.empty()) {
		error = "no PNG frames in '" + frameDirectory + "'";
		return false;
	}

	std::uint32_t width = 0;
	std::uint32_t height = 0;
	std::vector<std::vector<float>> lumaFrames;
	lumaFrames.reserve(files.size());
	for (const std::filesystem::path& path : files) {
		Euph::Io::File device(path.string().c_str(), Elv::Io::Mode::READ);
		if (!device.isValid()) {
			error = "cannot open '" + path.string() + "'";
			return false;
		}
		Euph::Media::Image::DecodeTarget decoded;
		try {
			Euph::Media::Image::PNG::decode(device, decoded);
		} catch (const std::exception& exception) {
			error = std::string("cannot decode '") + path.string() + "': " + exception.what();
			return false;
		}
		const auto rgba = Euph::Media::Image::toRgba8(decoded);
		if (!rgba) {
			error = "frame '" + path.string() + "' is not a usable RGBA8 image";
			return false;
		}
		const Euph::Media::Image::ImageView view = rgba->toImageView();
		if (view.width == 0 || view.height == 0) {
			error = "frame '" + path.string() + "' has zero extents";
			return false;
		}
		if (width == 0) {
			width = view.width;
			height = view.height;
		} else if (view.width != width || view.height != height) {
			error = "frame sizes do not match across '" + frameDirectory + "'";
			return false;
		}
		const auto pixels = rgba->getPixels();
		std::vector<float> luma(pixels.size());
		for (std::size_t index = 0; index < pixels.size(); ++index) {
			luma[index] = (0.2126f * float(pixels[index].r)
				+ 0.7152f * float(pixels[index].g)
				+ 0.0722f * float(pixels[index].b)) / 255.0f;
		}
		lumaFrames.push_back(std::move(luma));
	}
	std::vector<std::span<const float>> spans;
	spans.reserve(lumaFrames.size());
	for (const std::vector<float>& frame : lumaFrames)
		spans.emplace_back(frame);
	const Lotte::Gfx::ShadowStabilityMetrics metrics =
		Lotte::Gfx::measureShadowStability(spans, width, height);
	const nlohmann::json report {
		{ "frames", metrics.frameCount },
		{ "width", metrics.width },
		{ "height", metrics.height },
		{ "edgeFlickerPixels", metrics.edgeFlickerPixels },
		{ "edgeFlickerArea", metrics.edgeFlickerArea },
		{ "minCoverage", metrics.minCoverage },
		{ "maxCoverage", metrics.maxCoverage },
		{ "meanCoverage", metrics.meanCoverage },
		{ "meanTemporalRange", metrics.meanTemporalRange },
	};
	Euph::Io::File output(outputPath.c_str(), Elv::Io::Mode::WRITE);
	if (!output.isValid()) {
		error = "cannot open '" + outputPath + "' for writing";
		return false;
	}
	const std::string text = report.dump(2) + "\n";
	const std::size_t written = output.write(text.data(), 1, text.size());
	output.flush();
	if (written != text.size()) {
		error = "failed writing '" + outputPath + "'";
		return false;
	}
	return true;
}

} // namespace Sandbox


