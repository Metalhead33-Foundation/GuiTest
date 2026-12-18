#include "SphLinuxPlatformServices.hpp"
#include <Sepha/Platform/SphPlatformAdapters.hpp>
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>
#ifdef MH_SEPHA_HAS_X11
#include <X11/Xlib.h>
#endif
#ifdef MH_SEPHA_HAS_XRANDR
#include <X11/extensions/Xrandr.h>
#endif

namespace Sph {
namespace {

struct CommandResult {
	int exitCode = -1;
	std::string output;
};

CommandResult runCapture(const std::vector<std::string>& arguments)
{
	CommandResult result;
	if (arguments.empty())
		return result;
	int descriptors[2] = { -1, -1 };
	if (pipe(descriptors) != 0)
		return result;
	const pid_t child = fork();
	if (child < 0) {
		close(descriptors[0]);
		close(descriptors[1]);
		return result;
	}
	if (child == 0) {
		close(descriptors[0]);
		dup2(descriptors[1], STDOUT_FILENO);
		close(descriptors[1]);
		std::vector<char*> argv;
		argv.reserve(arguments.size() + 1);
		for (const std::string& argument : arguments)
			argv.push_back(const_cast<char*>(argument.c_str()));
		argv.push_back(nullptr);
		execvp(argv[0], argv.data());
		_exit(127);
	}
	close(descriptors[1]);
	char buffer[512];
	for (;;) {
		const ssize_t count = read(descriptors[0], buffer, sizeof(buffer));
		if (count > 0)
			result.output.append(buffer, static_cast<std::size_t>(count));
		else if (count == 0)
			break;
		else if (errno != EINTR)
			break;
	}
	close(descriptors[0]);
	int status = 0;
	if (waitpid(child, &status, 0) > 0) {
		if (WIFEXITED(status))
			result.exitCode = WEXITSTATUS(status);
		else if (WIFSIGNALED(status))
			result.exitCode = 128 + WTERMSIG(status);
	}
	return result;
}

std::vector<std::string> splitLines(const std::string& text)
{
	std::vector<std::string> lines;
	std::size_t start = 0;
	while (start <= text.size()) {
		const std::size_t newline = text.find('\n', start);
		std::string line = text.substr(start, newline == std::string::npos ? std::string::npos
: newline - start);
		if (!line.empty() && line.back() == '\r')
			line.pop_back();
		if (!line.empty())
			lines.push_back(line);
		if (newline == std::string::npos)
			break;
		start = newline + 1;
	}
	return lines;
}

NativeDialogResult runZenity(const NativeDialogRequest& request)
{
	NativeDialogResult result;
	std::vector<std::string> arguments { "zenity" };
	switch (request.kind) {
		case NativeDialogKind::FileOpen:
		case NativeDialogKind::FileSave:
		case NativeDialogKind::FolderOpen:
			arguments.push_back("--file-selection");
			if (request.kind == NativeDialogKind::FileSave)
				arguments.push_back("--save");
			if (request.kind == NativeDialogKind::FolderOpen)
				arguments.push_back("--directory");
			if (request.multiple && request.kind == NativeDialogKind::FileOpen) {
				arguments.push_back("--multiple");
				arguments.push_back("--separator=\n");
			}
			if (!request.title.empty())
				arguments.push_back("--title=" + request.title);
			if (!request.initialPath.empty())
				arguments.push_back("--filename=" + request.initialPath);
			for (const std::string& filter : request.filters)
				arguments.push_back("--file-filter=" + filter);
			break;
		case NativeDialogKind::Color:
			arguments.push_back("--color-selection");
			if (!request.title.empty())
				arguments.push_back("--title=" + request.title);
			break;
		case NativeDialogKind::Message:
			arguments.push_back("--question");
			arguments.push_back("--text=" + (request.title.empty() ? request.initialPath
				: request.title));
			break;
		case NativeDialogKind::Font:
			return result;
	}
	const CommandResult command = runCapture(arguments);
	if (command.exitCode != 0)
		return result;
	switch (request.kind) {
		case NativeDialogKind::FileOpen:
		case NativeDialogKind::FileSave:
		case NativeDialogKind::FolderOpen:
			result.paths = splitLines(command.output);
			result.accepted = !result.paths.empty();
			break;
		case NativeDialogKind::Color: {
			const std::string value = splitLines(command.output).empty()
				? command.output : splitLines(command.output).front();
			int red = 0, green = 0, blue = 0;
			if (std::sscanf(value.c_str(), "rgb(%d,%d,%d)", &red, &green, &blue) == 3
					|| std::sscanf(value.c_str(), "#%02x%02x%02x", &red, &green, &blue) == 3) {
				result.colour = NativeColor { red / 255.0f, green / 255.0f, blue / 255.0f, 1.0f };
				result.accepted = true;
			}
			break;
		}
		case NativeDialogKind::Message:
			result.accepted = true;
			result.messageResult = 0;
			break;
		case NativeDialogKind::Font:
			break;
	}
	return result;
}

PowerStatus readSysfsPower()
{
	PowerStatus power;
	power.source = PowerSource::Ac;
	std::error_code error;
	const std::filesystem::path supply("/sys/class/power_supply");
	if (!std::filesystem::exists(supply, error))
		return power;
	for (const auto& entry : std::filesystem::directory_iterator(supply, error)) {
		const std::string name = entry.path().filename().string();
		if (name.rfind("BAT", 0) != 0)
			continue;
		std::ifstream stream(entry.path() / "uevent");
		if (!stream)
			continue;
		std::string text((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
		const std::optional<PowerStatus> parsed = parseSysfsPowerStatus(text);
		if (parsed.has_value())
			return *parsed;
	}
	return power;
}

} // namespace

LinuxPlatformServices::LinuxPlatformServices() = default;

void LinuxPlatformServices::setDialogHandler(DialogHandler handler)
{
	dialogHandler_ = std::move(handler);
}

std::vector<MonitorInfo> LinuxPlatformServices::monitors() const
{
	std::vector<MonitorInfo> result;
#ifdef MH_SEPHA_HAS_XRANDR
	Display* display = XOpenDisplay(nullptr);
	if (display != nullptr) {
		const ::Window root = DefaultRootWindow(display);
		XRRScreenResources* resources = XRRGetScreenResourcesCurrent(display, root);
		if (resources != nullptr) {
			const RROutput primary = XRRGetOutputPrimary(display, root);
			for (int index = 0; index < resources->noutput; ++index) {
				XRROutputInfo* output = XRRGetOutputInfo(display, resources,
resources->outputs[index]);
				if (output == nullptr)
					continue;
				if (output->connection == RR_Connected && output->crtc != None) {
					XRRCrtcInfo* crtc = XRRGetCrtcInfo(display, resources, output->crtc);
					if (crtc != nullptr) {
						MonitorInfo monitor;
						monitor.id = output->name != nullptr ? output->name : "";
						monitor.name = monitor.id;
						monitor.position = Position { static_cast<int>(crtc->x),
							static_cast<int>(crtc->y) };
						monitor.size = Extent { static_cast<int>(crtc->width),
							static_cast<int>(crtc->height) };
						monitor.primary = resources->outputs[index] == primary;
						if (!applyNetWorkArea(monitor, monitor.position.x, monitor.position.y,
monitor.size.width, monitor.size.height)) {
							monitor.workAreaPosition = monitor.position;
							monitor.workAreaSize = monitor.size;
						}
						result.push_back(monitor);
						XRRFreeCrtcInfo(crtc);
					}
				}
				XRRFreeOutputInfo(output);
			}
			XRRFreeScreenResources(resources);
		}
		XCloseDisplay(display);
	}
#endif
	if (result.empty()) {
		MonitorInfo fallback;
		fallback.id = "primary";
		fallback.name = "Primary";
		fallback.size = Extent { 1920, 1080 };
		fallback.workAreaPosition = fallback.position;
		fallback.workAreaSize = fallback.size;
		fallback.primary = true;
		result.push_back(fallback);
	}
	return result;
}

PowerStatus LinuxPlatformServices::powerStatus() const
{
	return readSysfsPower();
}

void LinuxPlatformServices::updateTrayItem(const TrayItem& item)
{
	for (TrayItem& existing : trayItems_)
		if (existing.id == item.id) {
			existing = item;
			return;
		}
	trayItems_.push_back(item);
}

bool LinuxPlatformServices::removeTrayItem(std::string_view id)
{
	const auto found = std::find_if(trayItems_.begin(), trayItems_.end(),
		[id](const TrayItem& item) { return item.id == id; });
	if (found == trayItems_.end())
		return false;
	trayItems_.erase(found);
	return true;
}

NativeDialogResult LinuxPlatformServices::showNativeDialog(const NativeDialogRequest& request)
{
	if (dialogHandler_)
		return dialogHandler_(request);
	return runZenity(request);
}

} // namespace Sph
