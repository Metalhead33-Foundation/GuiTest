/**
 * @file SphGamepad.cpp
 * @brief Implements the pure evdev translation helpers and the Linux `evdev` GamepadManager.
 */
#include <Sepha/Platform/SphGamepad.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <unordered_map>
#include <utility>

#if defined(__linux__)
#include <cerrno>
#include <fcntl.h>
#include <linux/input.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <unistd.h>
#endif

namespace Sph {
namespace {

// Numeric Linux input-event codes so the pure translation API builds identically on every host.
constexpr std::uint16_t kEvKey = 0x01;
constexpr std::uint16_t kEvAbs = 0x03;

constexpr std::uint16_t kBtnSouth = 0x130;
constexpr std::uint16_t kBtnEast = 0x131;
constexpr std::uint16_t kBtnNorth = 0x133;
constexpr std::uint16_t kBtnWest = 0x134;
constexpr std::uint16_t kBtnTl = 0x136;
constexpr std::uint16_t kBtnTr = 0x137;
constexpr std::uint16_t kBtnSelect = 0x13a;
constexpr std::uint16_t kBtnStart = 0x13b;
constexpr std::uint16_t kBtnMode = 0x13c;
constexpr std::uint16_t kBtnThumbL = 0x13d;
constexpr std::uint16_t kBtnThumbR = 0x13e;
constexpr std::uint16_t kBtnDpadUp = 0x220;
constexpr std::uint16_t kBtnDpadDown = 0x221;
constexpr std::uint16_t kBtnDpadLeft = 0x222;
constexpr std::uint16_t kBtnDpadRight = 0x223;

constexpr std::uint16_t kAbsX = 0x00;
constexpr std::uint16_t kAbsY = 0x01;
constexpr std::uint16_t kAbsZ = 0x02;
constexpr std::uint16_t kAbsRx = 0x03;
constexpr std::uint16_t kAbsRy = 0x04;
constexpr std::uint16_t kAbsRz = 0x05;
constexpr std::uint16_t kAbsHat0X = 0x10;
constexpr std::uint16_t kAbsHat0Y = 0x11;

constexpr float kAxisEpsilon = 1e-4f;

float sanitizeDeadzone(float deadzone) noexcept
{
	if (!std::isfinite(deadzone) || deadzone <= 0.0f) {
		return 0.0f;
	}
	return std::min(deadzone, 0.99f);
}

void emitButton(std::uint32_t pad, GamepadButton button, bool pressed,
	std::vector<Event>& outEvents)
{
	Event event;
	event.kind = EventKind::GamepadButton;
	event.gamepadButton.pad = pad;
	event.gamepadButton.button = button;
	event.gamepadButton.pressed = pressed;
	outEvents.push_back(event);
}

void emitAxis(std::uint32_t pad, GamepadAxis axis, float value, float& cached,
	std::vector<Event>& outEvents)
{
	if (std::fabs(value - cached) <= kAxisEpsilon && !(value == 0.0f && cached != 0.0f)) {
		return;
	}
	cached = value;
	Event event;
	event.kind = EventKind::GamepadAxis;
	event.gamepadAxis.pad = pad;
	event.gamepadAxis.axis = axis;
	event.gamepadAxis.value = value;
	outEvents.push_back(event);
}

void emitDevice(std::uint32_t pad, bool connected, std::vector<Event>& outEvents)
{
	Event event;
	event.kind = EventKind::GamepadDevice;
	event.gamepadDevice.pad = pad;
	event.gamepadDevice.connected = connected;
	outEvents.push_back(event);
}

#if defined(__linux__)
bool testBit(const unsigned char* bits, std::size_t bit) noexcept
{
	return (bits[bit / 8] & (1u << (bit % 8))) != 0;
}

bool isGamepadFd(int fd) noexcept
{
	unsigned char keyBits[(KEY_MAX / 8) + 1] = {};
	unsigned char absBits[(ABS_MAX / 8) + 1] = {};
	if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keyBits)), keyBits) < 0) {
		return false;
	}
	if (ioctl(fd, EVIOCGBIT(EV_ABS, sizeof(absBits)), absBits) < 0) {
		return false;
	}
	const bool hasButtons = testBit(keyBits, BTN_GAMEPAD) || testBit(keyBits, BTN_SOUTH)
		|| testBit(keyBits, BTN_A) || testBit(keyBits, BTN_JOYSTICK);
	const bool hasAxes = testBit(absBits, ABS_X) && testBit(absBits, ABS_Y);
	return hasButtons && hasAxes;
}

std::uint16_t evdevCodeForAxis(GamepadAxis axis) noexcept
{
	switch (axis) {
		case GamepadAxis::LeftX: return ABS_X;
		case GamepadAxis::LeftY: return ABS_Y;
		case GamepadAxis::RightX: return ABS_RX;
		case GamepadAxis::RightY: return ABS_RY;
		case GamepadAxis::LeftTrigger: return ABS_Z;
		case GamepadAxis::RightTrigger: return ABS_RZ;
		case GamepadAxis::Count: break;
	}
	return ABS_X;
}
#endif

} // namespace

GamepadStick applyRadialDeadzone(float x, float y, float deadzone) noexcept
{
	const float sx = std::isfinite(x) ? x : 0.0f;
	const float sy = std::isfinite(y) ? y : 0.0f;
	const float dz = sanitizeDeadzone(deadzone);
	const float magnitude = std::sqrt(sx * sx + sy * sy);
	if (magnitude <= dz || magnitude == 0.0f) {
		return GamepadStick {};
	}
	const float clamped = std::min(magnitude, 1.0f);
	const float scaled = (clamped - dz) / (1.0f - dz);
	const float factor = scaled / magnitude;
	return GamepadStick { sx * factor, sy * factor };
}

float applyTriggerDeadzone(float value, float deadzone) noexcept
{
	if (!std::isfinite(value)) {
		return 0.0f;
	}
	const float dz = sanitizeDeadzone(deadzone);
	const float clamped = std::clamp(value, 0.0f, 1.0f);
	if (clamped <= dz) {
		return 0.0f;
	}
	return std::clamp((clamped - dz) / (1.0f - dz), 0.0f, 1.0f);
}

float normalizeEvdevAxis(std::int32_t raw, const GamepadAbsRange& range, bool trigger) noexcept
{
	if (range.maximum <= range.minimum) {
		return 0.0f;
	}
	const double span = static_cast<double>(range.maximum) - static_cast<double>(range.minimum);
	const double unit = std::clamp((static_cast<double>(raw) - static_cast<double>(range.minimum)) / span,
		0.0, 1.0);
	if (trigger) {
		return static_cast<float>(unit);
	}
	return static_cast<float>(unit * 2.0 - 1.0);
}

std::optional<GamepadButton> mapEvdevButton(std::uint16_t evdevCode) noexcept
{
	switch (evdevCode) {
		case kBtnSouth: return GamepadButton::A;
		case kBtnEast: return GamepadButton::B;
		case kBtnWest: return GamepadButton::X;
		case kBtnNorth: return GamepadButton::Y;
		case kBtnSelect: return GamepadButton::Back;
		case kBtnStart: return GamepadButton::Start;
		case kBtnMode: return GamepadButton::Guide;
		case kBtnThumbL: return GamepadButton::LeftStick;
		case kBtnThumbR: return GamepadButton::RightStick;
		case kBtnTl: return GamepadButton::LeftShoulder;
		case kBtnTr: return GamepadButton::RightShoulder;
		case kBtnDpadUp: return GamepadButton::DpadUp;
		case kBtnDpadDown: return GamepadButton::DpadDown;
		case kBtnDpadLeft: return GamepadButton::DpadLeft;
		case kBtnDpadRight: return GamepadButton::DpadRight;
		default: break;
	}
	return std::nullopt;
}

std::optional<GamepadAxis> mapEvdevAxis(std::uint16_t evdevCode) noexcept
{
	switch (evdevCode) {
		case kAbsX: return GamepadAxis::LeftX;
		case kAbsY: return GamepadAxis::LeftY;
		case kAbsZ: return GamepadAxis::LeftTrigger;
		case kAbsRx: return GamepadAxis::RightX;
		case kAbsRy: return GamepadAxis::RightY;
		case kAbsRz: return GamepadAxis::RightTrigger;
		default: break;
	}
	return std::nullopt;
}

void GamepadTranslator::setAxisRange(GamepadAxis axis, const GamepadAbsRange& range) noexcept
{
	const std::size_t index = static_cast<std::size_t>(axis);
	if (index < kAxisCount) {
		ranges_[index] = range;
	}
}

void GamepadTranslator::setDeadzone(const GamepadDeadzoneConfig& config) noexcept
{
	deadzone_ = config;
}

void GamepadTranslator::reset() noexcept
{
	rawAxes_.fill(0.0f);
	lastAxes_.fill(0.0f);
	hatX_ = 0;
	hatY_ = 0;
}

void GamepadTranslator::translate(std::uint32_t pad, const EvdevRawEvent& raw,
	std::vector<Event>& outEvents)
{
	if (raw.type == kEvKey) {
		const std::optional<GamepadButton> button = mapEvdevButton(raw.code);
		if (button.has_value() && raw.value != 2) { // ignore kernel auto-repeat (2)
			emitButton(pad, *button, raw.value != 0, outEvents);
		}
		return;
	}
	if (raw.type != kEvAbs) {
		return;
	}
	if (raw.code == kAbsHat0X) {
		const std::int32_t next = raw.value < 0 ? -1 : (raw.value > 0 ? 1 : 0);
		if (next != hatX_) {
			if (hatX_ < 0) emitButton(pad, GamepadButton::DpadLeft, false, outEvents);
			if (hatX_ > 0) emitButton(pad, GamepadButton::DpadRight, false, outEvents);
			if (next < 0) emitButton(pad, GamepadButton::DpadLeft, true, outEvents);
			if (next > 0) emitButton(pad, GamepadButton::DpadRight, true, outEvents);
			hatX_ = next;
		}
		return;
	}
	if (raw.code == kAbsHat0Y) {
		const std::int32_t next = raw.value < 0 ? -1 : (raw.value > 0 ? 1 : 0);
		if (next != hatY_) {
			if (hatY_ < 0) emitButton(pad, GamepadButton::DpadUp, false, outEvents);
			if (hatY_ > 0) emitButton(pad, GamepadButton::DpadDown, false, outEvents);
			if (next < 0) emitButton(pad, GamepadButton::DpadUp, true, outEvents);
			if (next > 0) emitButton(pad, GamepadButton::DpadDown, true, outEvents);
			hatY_ = next;
		}
		return;
	}

	const std::optional<GamepadAxis> axis = mapEvdevAxis(raw.code);
	if (!axis.has_value()) {
		return;
	}
	const std::size_t index = static_cast<std::size_t>(*axis);
	const bool isTrigger = (*axis == GamepadAxis::LeftTrigger || *axis == GamepadAxis::RightTrigger);
	rawAxes_[index] = normalizeEvdevAxis(raw.value, ranges_[index], isTrigger);

	if (*axis == GamepadAxis::LeftX || *axis == GamepadAxis::LeftY) {
		const GamepadStick filtered = applyRadialDeadzone(
			rawAxes_[static_cast<std::size_t>(GamepadAxis::LeftX)],
			rawAxes_[static_cast<std::size_t>(GamepadAxis::LeftY)],
			deadzone_.leftStick);
		emitAxis(pad, GamepadAxis::LeftX, filtered.x,
			lastAxes_[static_cast<std::size_t>(GamepadAxis::LeftX)], outEvents);
		emitAxis(pad, GamepadAxis::LeftY, filtered.y,
			lastAxes_[static_cast<std::size_t>(GamepadAxis::LeftY)], outEvents);
	} else if (*axis == GamepadAxis::RightX || *axis == GamepadAxis::RightY) {
		const GamepadStick filtered = applyRadialDeadzone(
			rawAxes_[static_cast<std::size_t>(GamepadAxis::RightX)],
			rawAxes_[static_cast<std::size_t>(GamepadAxis::RightY)],
			deadzone_.rightStick);
		emitAxis(pad, GamepadAxis::RightX, filtered.x,
			lastAxes_[static_cast<std::size_t>(GamepadAxis::RightX)], outEvents);
		emitAxis(pad, GamepadAxis::RightY, filtered.y,
			lastAxes_[static_cast<std::size_t>(GamepadAxis::RightY)], outEvents);
	} else {
		const float filtered = applyTriggerDeadzone(rawAxes_[index], deadzone_.trigger);
		emitAxis(pad, *axis, filtered, lastAxes_[index], outEvents);
	}
}

struct GamepadManager::Impl {
	std::string inputDirectory;
	GamepadDeadzoneConfig deadzone {};
#if defined(__linux__)
	struct Slot {
		int fd = -1;
		int ffEffectId = -1;
		GamepadInfo info;
		GamepadTranslator translator;
	};
	int inotifyFd = -1;
	int inotifyWatch = -1;
	std::uint32_t nextPadId = 0;
	std::vector<Slot> slots;

	void ensureWatch()
	{
		if (inotifyFd >= 0) {
			return;
		}
		std::error_code ec;
		if (!std::filesystem::is_directory(inputDirectory, ec)) {
			return;
		}
		inotifyFd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
		if (inotifyFd >= 0) {
			inotifyWatch = inotify_add_watch(
				inotifyFd, inputDirectory.c_str(), IN_CREATE | IN_DELETE | IN_ATTRIB);
		}
	}

	void closeAll() noexcept
	{
		for (Slot& slot : slots) {
			if (slot.fd >= 0) {
				::close(slot.fd);
				slot.fd = -1;
			}
		}
		slots.clear();
		if (inotifyFd >= 0) {
			if (inotifyWatch >= 0) {
				inotify_rm_watch(inotifyFd, inotifyWatch);
				inotifyWatch = -1;
			}
			::close(inotifyFd);
			inotifyFd = -1;
		}
	}

	bool drainHotplug()
	{
		if (inotifyFd < 0) {
			return false;
		}
		alignas(struct inotify_event) char buffer[4096];
		bool changed = false;
		for (;;) {
			const ssize_t bytes = ::read(inotifyFd, buffer, sizeof(buffer));
			if (bytes <= 0) {
				break;
			}
			changed = true;
		}
		return changed;
	}

	bool isPathOpen(const std::string& path) const
	{
		for (const Slot& slot : slots) {
			if (slot.info.devicePath == path && slot.info.connected) {
				return true;
			}
		}
		return false;
	}

	void openPadNode(const std::string& path, std::vector<Event>& outEvents)
	{
		if (isPathOpen(path)) {
			return;
		}
		int fd = ::open(path.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
		bool writable = (fd >= 0);
		if (fd < 0) {
			fd = ::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		}
		if (fd < 0) {
			return;
		}
		if (!isGamepadFd(fd)) {
			::close(fd);
			return;
		}

		Slot slot;
		slot.fd = fd;
		slot.info.pad = nextPadId++;
		slot.info.devicePath = path;
		slot.info.connected = true;
		slot.translator.setDeadzone(deadzone);

		char nameBuf[256] = {};
		if (ioctl(fd, EVIOCGNAME(sizeof(nameBuf) - 1), nameBuf) >= 0) {
			slot.info.name = nameBuf;
		} else {
			slot.info.name = "Gamepad";
		}

		struct input_id rawId {};
		if (ioctl(fd, EVIOCGID, &rawId) == 0) {
			slot.info.id.busType = rawId.bustype;
			slot.info.id.vendorId = rawId.vendor;
			slot.info.id.productId = rawId.product;
			slot.info.id.version = rawId.version;
		}

		if (writable) {
			unsigned char ffBits[(FF_MAX / 8) + 1] = {};
			if (ioctl(fd, EVIOCGBIT(EV_FF, sizeof(ffBits)), ffBits) >= 0) {
				slot.info.supportsRumble = testBit(ffBits, FF_RUMBLE);
			}
		}

		const GamepadAxis axes[] = {
			GamepadAxis::LeftX, GamepadAxis::LeftY,
			GamepadAxis::RightX, GamepadAxis::RightY,
			GamepadAxis::LeftTrigger, GamepadAxis::RightTrigger
		};
		for (const GamepadAxis axis : axes) {
			struct input_absinfo absInfo {};
			if (ioctl(fd, EVIOCGABS(evdevCodeForAxis(axis)), &absInfo) == 0) {
				slot.translator.setAxisRange(axis, GamepadAbsRange {
					absInfo.minimum, absInfo.maximum, absInfo.flat, absInfo.fuzz
				});
			}
		}

		const std::uint32_t padId = slot.info.pad;
		slots.push_back(std::move(slot));
		emitDevice(padId, true, outEvents);
	}
#endif
};

GamepadManager::GamepadManager(std::string inputDirectory)
	: impl_(std::make_unique<Impl>())
{
	impl_->inputDirectory = std::move(inputDirectory);
}

GamepadManager::~GamepadManager()
{
#if defined(__linux__)
	if (impl_) {
		impl_->closeAll();
	}
#endif
}

GamepadManager::GamepadManager(GamepadManager&&) noexcept = default;
GamepadManager& GamepadManager::operator=(GamepadManager&&) noexcept = default;

void GamepadManager::setDeadzone(const GamepadDeadzoneConfig& config)
{
	if (!impl_) {
		return;
	}
	impl_->deadzone = config;
#if defined(__linux__)
	for (auto& slot : impl_->slots) {
		slot.translator.setDeadzone(config);
	}
#endif
}

void GamepadManager::scanDevices(std::vector<Event>& outEvents)
{
#if defined(__linux__)
	if (!impl_) {
		return;
	}
	impl_->ensureWatch();

	// Mark vanished nodes disconnected first.
	for (auto it = impl_->slots.begin(); it != impl_->slots.end(); ) {
		std::error_code ec;
		if (!std::filesystem::exists(it->info.devicePath, ec)) {
			const std::uint32_t padId = it->info.pad;
			if (it->fd >= 0) {
				::close(it->fd);
			}
			it = impl_->slots.erase(it);
			emitDevice(padId, false, outEvents);
		} else {
			++it;
		}
	}

	std::error_code ec;
	if (!std::filesystem::is_directory(impl_->inputDirectory, ec)) {
		return;
	}
	for (const auto& entry : std::filesystem::directory_iterator(impl_->inputDirectory, ec)) {
		if (ec) {
			break;
		}
		const std::string filename = entry.path().filename().string();
		if (filename.rfind("event", 0) != 0) {
			continue;
		}
		impl_->openPadNode(entry.path().string(), outEvents);
	}
#else
	(void)outEvents;
#endif
}

void GamepadManager::poll(std::vector<Event>& outEvents)
{
#if defined(__linux__)
	if (!impl_) {
		return;
	}
	if (impl_->drainHotplug()) {
		scanDevices(outEvents);
	}
	for (auto it = impl_->slots.begin(); it != impl_->slots.end(); ) {
		struct input_event events[32];
		bool disconnected = false;
		for (;;) {
			const ssize_t bytes = ::read(it->fd, events, sizeof(events));
			if (bytes < 0) {
				if (errno == EAGAIN || errno == EWOULDBLOCK) {
					break;
				}
				if (errno == EINTR) {
					continue;
				}
				disconnected = true;
				break;
			}
			if (bytes == 0) {
				break;
			}
			const std::size_t count = static_cast<std::size_t>(bytes) / sizeof(struct input_event);
			for (std::size_t i = 0; i < count; ++i) {
				it->translator.translate(it->info.pad,
					EvdevRawEvent { events[i].type, events[i].code, events[i].value },
					outEvents);
			}
		}
		if (disconnected) {
			const std::uint32_t padId = it->info.pad;
			::close(it->fd);
			it = impl_->slots.erase(it);
			emitDevice(padId, false, outEvents);
		} else {
			++it;
		}
	}
#else
	(void)outEvents;
#endif
}

void GamepadManager::pollInto(Window& window)
{
	std::vector<Event> events;
	poll(events);
	for (const Event& event : events) {
		window.injectEvent(event);
	}
}

bool GamepadManager::setRumble(std::uint32_t pad, const GamepadRumble& rumble)
{
#if defined(__linux__)
	if (!impl_) {
		return false;
	}
	for (auto& slot : impl_->slots) {
		if (slot.info.pad != pad) {
			continue;
		}
		if (!slot.info.supportsRumble || slot.fd < 0) {
			return false;
		}
		const float low = std::isfinite(rumble.lowFrequency)
			? std::clamp(rumble.lowFrequency, 0.0f, 1.0f) : 0.0f;
		const float high = std::isfinite(rumble.highFrequency)
			? std::clamp(rumble.highFrequency, 0.0f, 1.0f) : 0.0f;

		struct ff_effect effect {};
		effect.type = FF_RUMBLE;
		effect.id = static_cast<std::int16_t>(slot.ffEffectId);
		effect.u.rumble.strong_magnitude = static_cast<std::uint16_t>(low * 65535.0f + 0.5f);
		effect.u.rumble.weak_magnitude = static_cast<std::uint16_t>(high * 65535.0f + 0.5f);
		effect.replay.length = static_cast<std::uint16_t>(std::min<std::uint32_t>(rumble.durationMs, 65535u));
		effect.replay.delay = 0;

		if (ioctl(slot.fd, EVIOCSFF, &effect) < 0) {
			return false;
		}
		slot.ffEffectId = effect.id;

		struct input_event play {};
		play.type = EV_FF;
		play.code = static_cast<std::uint16_t>(slot.ffEffectId);
		play.value = (rumble.durationMs > 0 && (low > 0.0f || high > 0.0f)) ? 1 : 0;
		return ::write(slot.fd, &play, sizeof(play)) == static_cast<ssize_t>(sizeof(play));
	}
	return false;
#else
	(void)pad;
	(void)rumble;
	return false;
#endif
}

std::vector<GamepadInfo> GamepadManager::connectedPads() const
{
	std::vector<GamepadInfo> out;
#if defined(__linux__)
	if (!impl_) {
		return out;
	}
	out.reserve(impl_->slots.size());
	for (const auto& slot : impl_->slots) {
		out.push_back(slot.info);
	}
#endif
	return out;
}

} // namespace Sph
