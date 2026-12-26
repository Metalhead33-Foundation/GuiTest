#include "SphLinuxPlatformServices.hpp"
#include <Euphemy/Io/EuphFile.hpp>
#include <Sepha/Platform/SphPlatformAdapters.hpp>
#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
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
#ifdef MH_SEPHA_HAS_XSS
#include <X11/extensions/scrnsaver.h>
#endif
#ifdef MH_SEPHA_HAS_DBUS
#include <dbus/dbus.h>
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
		const std::string path = (entry.path() / "uevent").string();
		Euph::Io::File stream(path.c_str(), Elv::Io::Mode::READ);
		if (!stream.isValid())
			continue;
		std::string text(stream.size(), '\0');
		if (!text.empty())
			text.resize(stream.read(text.data(), 1, text.size()));
		const std::optional<PowerStatus> parsed = parseSysfsPowerStatus(text);
		if (parsed.has_value())
			return *parsed;
	}
	return power;
}

} // namespace

struct LinuxPlatformServices::IdleState {
#ifdef MH_SEPHA_HAS_DBUS
	DBusConnection* dbus = nullptr;
	dbus_uint32_t dbusCookie = 0;
#endif
#ifdef MH_SEPHA_HAS_XSS
	Display* xssDisplay = nullptr;
	bool xssSuspended = false;
#endif

	void acquire(std::string_view reason)
	{
#ifdef MH_SEPHA_HAS_DBUS
		if (dbusCookie == 0) {
			DBusError error;
			dbus_error_init(&error);
			dbus = dbus_bus_get(DBUS_BUS_SESSION, &error);
			if (dbus_error_is_set(&error)) {
				dbus_error_free(&error);
				dbus = nullptr;
			}
			if (dbus != nullptr) {
				DBusMessage* msg = dbus_message_new_method_call(
					"org.freedesktop.ScreenSaver", "/org/freedesktop/ScreenSaver",
					"org.freedesktop.ScreenSaver", "Inhibit");
				if (msg != nullptr) {
					const char* app = "MhLib";
					const std::string reasonStr(reason);
					const char* reasonPtr = reasonStr.c_str();
					dbus_message_append_args(msg, DBUS_TYPE_STRING, &app,
						DBUS_TYPE_STRING, &reasonPtr, DBUS_TYPE_INVALID);
					DBusMessage* reply = dbus_connection_send_with_reply_and_block(
						dbus, msg, 500, &error);
					dbus_message_unref(msg);
					if (reply != nullptr) {
						dbus_uint32_t cookie = 0;
						if (dbus_message_get_args(reply, &error, DBUS_TYPE_UINT32, &cookie,
								DBUS_TYPE_INVALID)) {
							dbusCookie = cookie;
						}
						dbus_message_unref(reply);
					}
					if (dbus_error_is_set(&error)) {
						dbus_error_free(&error);
					}
				}
			}
		}
#else
		(void)reason;
#endif
#ifdef MH_SEPHA_HAS_XSS
		if (!xssSuspended) {
			xssDisplay = XOpenDisplay(nullptr);
			if (xssDisplay != nullptr) {
				int eventBase = 0;
				int errorBase = 0;
				if (XScreenSaverQueryExtension(xssDisplay, &eventBase, &errorBase) != 0) {
					XScreenSaverSuspend(xssDisplay, True);
					XFlush(xssDisplay);
					xssSuspended = true;
				} else {
					XCloseDisplay(xssDisplay);
					xssDisplay = nullptr;
				}
			}
		}
#endif
	}

	void release() noexcept
	{
#ifdef MH_SEPHA_HAS_DBUS
		if (dbus != nullptr && dbusCookie != 0) {
			DBusMessage* msg = dbus_message_new_method_call(
				"org.freedesktop.ScreenSaver", "/org/freedesktop/ScreenSaver",
				"org.freedesktop.ScreenSaver", "UnInhibit");
			if (msg != nullptr) {
				dbus_message_append_args(msg, DBUS_TYPE_UINT32, &dbusCookie, DBUS_TYPE_INVALID);
				dbus_connection_send(dbus, msg, nullptr);
				dbus_connection_flush(dbus);
				dbus_message_unref(msg);
			}
			dbusCookie = 0;
		}
		if (dbus != nullptr) {
			dbus_connection_unref(dbus);
			dbus = nullptr;
		}
#endif
#ifdef MH_SEPHA_HAS_XSS
		if (xssSuspended && xssDisplay != nullptr) {
			XScreenSaverSuspend(xssDisplay, False);
			XFlush(xssDisplay);
			XCloseDisplay(xssDisplay);
			xssDisplay = nullptr;
			xssSuspended = false;
		}
#endif
	}
};

LinuxPlatformServices::LinuxPlatformServices()
	: idleState_(std::make_unique<IdleState>())
{
}

LinuxPlatformServices::~LinuxPlatformServices()
{
	if (idleState_) {
		idleState_->release();
	}
}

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

std::vector<DisplayMode> LinuxPlatformServices::displayModes(std::string_view monitorId) const
{
	std::vector<DisplayMode> result;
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
				if (output == nullptr) {
					continue;
				}
				const std::string_view outName = output->name != nullptr ? output->name : "";
				const bool matches = monitorId.empty()
					? (resources->outputs[index] == primary || output->connection == RR_Connected)
					: (outName == monitorId);
				if (matches && output->connection == RR_Connected) {
					RRMode currentMode = None;
					if (output->crtc != None) {
						XRRCrtcInfo* crtc = XRRGetCrtcInfo(display, resources, output->crtc);
						if (crtc != nullptr) {
							currentMode = crtc->mode;
							XRRFreeCrtcInfo(crtc);
						}
					}
					for (int m = 0; m < output->nmode; ++m) {
						const RRMode modeId = output->modes[m];
						for (int r = 0; r < resources->nmode; ++r) {
							const XRRModeInfo& info = resources->modes[r];
							if (info.id != modeId) {
								continue;
							}
							const std::uint32_t mhz = computeRefreshMillihertz(
								static_cast<std::uint64_t>(info.dotClock),
								info.hTotal, info.vTotal,
								(info.modeFlags & RR_Interlace) != 0,
								(info.modeFlags & RR_DoubleScan) != 0);
							DisplayMode mode;
							mode.width = static_cast<int>(info.width);
							mode.height = static_cast<int>(info.height);
							mode.refreshMillihertz = mhz;
							mode.bitsPerPixel = DefaultDepth(display, DefaultScreen(display));
							mode.current = (info.id == currentMode);
							auto dup = std::find_if(result.begin(), result.end(),
								[&mode](const DisplayMode& existing) {
									return existing.width == mode.width
										&& existing.height == mode.height
										&& existing.refreshMillihertz == mode.refreshMillihertz;
								});
							if (dup == result.end()) {
								result.push_back(mode);
							} else if (mode.current) {
								dup->current = true;
							}
							break;
						}
					}
					XRRFreeOutputInfo(output);
					if (!monitorId.empty() || !result.empty()) {
						break;
					}
					continue;
				}
				XRRFreeOutputInfo(output);
			}
			XRRFreeScreenResources(resources);
		}
		XCloseDisplay(display);
	}
#endif
	if (result.empty()) {
		const std::vector<MonitorInfo> mons = monitors();
		for (const MonitorInfo& m : mons) {
			if (monitorId.empty() || m.id == monitorId) {
				result.push_back(DisplayMode { m.size.width, m.size.height, 60000, 32, true });
				break;
			}
		}
	}
	std::sort(result.begin(), result.end(), [](const DisplayMode& a, const DisplayMode& b) {
		if (a.width != b.width) return a.width > b.width;
		if (a.height != b.height) return a.height > b.height;
		return a.refreshMillihertz > b.refreshMillihertz;
	});
	return result;
}

std::uint64_t LinuxPlatformServices::acquireIdleInhibit(std::string_view reason)
{
	const std::uint64_t token = nextIdleToken_++;
	const bool wasEmpty = idleTokens_.empty();
	idleTokens_.emplace(token, std::string(reason));
	if (wasEmpty && idleState_) {
		idleState_->acquire(reason);
	}
	return token;
}

bool LinuxPlatformServices::releaseIdleInhibit(std::uint64_t token)
{
	if (idleTokens_.erase(token) == 0) {
		return false;
	}
	if (idleTokens_.empty() && idleState_) {
		idleState_->release();
	}
	return true;
}

PowerStatus LinuxPlatformServices::powerStatus() const
{
	return readSysfsPower();
}

void LinuxPlatformServices::updateTrayItem(const TrayItem& item)
{
	upsertTrayItem(trayItems_, item);
}

bool LinuxPlatformServices::removeTrayItem(std::string_view id)
{
	return eraseTrayItem(trayItems_, id);
}

NativeDialogResult LinuxPlatformServices::showNativeDialog(const NativeDialogRequest& request)
{
	if (dialogHandler_)
		return dialogHandler_(request);
	return runZenity(request);
}

} // namespace Sph
