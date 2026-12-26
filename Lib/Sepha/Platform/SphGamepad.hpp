#ifndef SPHGAMEPAD_HPP
#define SPHGAMEPAD_HPP
/**
 * @file SphGamepad.hpp
 * @brief Linux `evdev` gamepad discovery, polling, hotplug, layout mapping, deadzones and rumble.
 *
 * The translation helpers (`applyRadialDeadzone`, `applyTriggerDeadzone`, `normalizeEvdevAxis`,
 * `mapEvdevButton`, `mapEvdevAxis`, and `GamepadTranslator`) are pure and run on every host
 * without touching `/dev/input`. `GamepadManager` opens Linux `evdev` nodes, watches the input
 * directory with `inotify` for hotplug events, and uploads `FF_RUMBLE` effects through `ioctl`.
 * Non-Linux builds compile clean no-op stubs (deferred per `docs/SDK_ROADMAP.md` §8).
 */
#include <Sepha/SphWindow.hpp>
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace Sph {

/** @brief Bus and USB/Bluetooth identity reported by `EVIOCGID`. */
struct GamepadIdInfo {
	std::uint16_t busType = 0;   /**< Kernel bus identifier (`BUS_USB`, `BUS_BLUETOOTH`, ...). */
	std::uint16_t vendorId = 0;  /**< Vendor identifier. */
	std::uint16_t productId = 0; /**< Product identifier. */
	std::uint16_t version = 0;   /**< Hardware revision. */
};

/** @brief Snapshot of one connected gamepad slot. */
struct GamepadInfo {
	std::uint32_t pad = 0;       /**< Zero-based slot identifier matching events. */
	std::string name;            /**< Human-readable device name (`EVIOCGNAME`). */
	std::string devicePath;      /**< Device path (for example `/dev/input/event5`). */
	GamepadIdInfo id;            /**< Vendor/product/bus identity. */
	bool connected = false;      /**< True while the node is open and active. */
	bool supportsRumble = false; /**< True when the device advertises `FF_RUMBLE`. */
};

/** @brief Normalized deadzone thresholds for sticks and triggers. */
struct GamepadDeadzoneConfig {
	float leftStick = 0.15f;  /**< Radial deadzone for the left stick in `[0, 1)`. */
	float rightStick = 0.15f; /**< Radial deadzone for the right stick in `[0, 1)`. */
	float trigger = 0.05f;    /**< Linear deadzone for each trigger in `[0, 1)`. */
};

/** @brief One 2D analog stick reading after deadzone scaling. */
struct GamepadStick {
	float x = 0.0f; /**< Horizontal component in `[-1, 1]`. */
	float y = 0.0f; /**< Vertical component in `[-1, 1]`. */
};

/** @brief Raw integer axis range reported by `EVIOCGABS`. */
struct GamepadAbsRange {
	std::int32_t minimum = -32768; /**< Minimum raw value. */
	std::int32_t maximum = 32767;  /**< Maximum raw value. */
	std::int32_t flat = 0;         /**< Kernel flat zone around center. */
	std::int32_t fuzz = 0;         /**< Kernel noise tolerance. */
};

/** @brief Dual-motor rumble request. */
struct GamepadRumble {
	float lowFrequency = 0.0f;  /**< Strong/low-frequency motor intensity in `[0, 1]`. */
	float highFrequency = 0.0f; /**< Weak/high-frequency motor intensity in `[0, 1]`. */
	std::uint32_t durationMs = 0; /**< Duration in milliseconds; `0` stops active rumble. */
};

/** @brief Platform-independent view of one Linux `input_event`. */
struct EvdevRawEvent {
	std::uint16_t type = 0;  /**< Event type (`EV_KEY`, `EV_ABS`, ...). */
	std::uint16_t code = 0;  /**< Event code (`BTN_*`, `ABS_*`, ...). */
	std::int32_t value = 0;  /**< Raw event value. */
};

/**
 * @brief Applies a radial deadzone to a 2D analog stick vector and rescales to `[0, 1]`.
 * @param x Raw normalized X in `[-1, 1]`.
 * @param y Raw normalized Y in `[-1, 1]`.
 * @param deadzone Deadzone radius clamped into `[0, 0.99]`.
 * @return Filtered stick coordinates clamped inside the unit circle.
 */
[[nodiscard]] MH_SEPHA_API GamepadStick applyRadialDeadzone(float x, float y, float deadzone) noexcept;

/**
 * @brief Applies a linear deadzone to a trigger value in `[0, 1]` and rescales the remainder.
 * @param value Raw normalized trigger value.
 * @param deadzone Deadzone threshold clamped into `[0, 0.99]`.
 * @return Filtered trigger value in `[0, 1]`.
 */
[[nodiscard]] MH_SEPHA_API float applyTriggerDeadzone(float value, float deadzone) noexcept;

/**
 * @brief Maps a raw integer `evdev` axis value into normalized stick (`[-1, 1]`) or trigger (`[0, 1]`) range.
 * @param raw Raw integer sample from `EV_ABS`.
 * @param range Device axis bounds from `EVIOCGABS`.
 * @param trigger True for triggers (`[0, 1]`), false for signed sticks (`[-1, 1]`).
 * @return Clamped normalized value; zero when `range.maximum <= range.minimum`.
 */
[[nodiscard]] MH_SEPHA_API float normalizeEvdevAxis(std::int32_t raw, const GamepadAbsRange& range,
	bool trigger) noexcept;

/**
 * @brief Maps a standard Linux `evdev` gamepad button code (`BTN_GAMEPAD` / `BTN_DPAD_*`) to @ref GamepadButton.
 * @param evdevCode Kernel `EV_KEY` code.
 * @return Mapped button, or `std::nullopt` for unrecognized codes.
 */
[[nodiscard]] MH_SEPHA_API std::optional<GamepadButton> mapEvdevButton(std::uint16_t evdevCode) noexcept;

/**
 * @brief Maps a standard Linux `evdev` gamepad axis code (`ABS_X`..`ABS_RZ`) to @ref GamepadAxis.
 * @param evdevCode Kernel `EV_ABS` code.
 * @return Mapped axis, or `std::nullopt` for unrecognized codes (including hat axes).
 */
[[nodiscard]] MH_SEPHA_API std::optional<GamepadAxis> mapEvdevAxis(std::uint16_t evdevCode) noexcept;

/**
 * @brief Stateful translator turning raw `evdev` events for one pad into Sepha events.
 *
 * Pairs X/Y stick samples for radial deadzone filtering, applies trigger deadzones, suppresses
 * redundant zero-delta outputs, and converts D-pad hat axes (`ABS_HAT0X`/`ABS_HAT0Y`) into
 * @ref GamepadButton press and release transitions.
 */
class MH_SEPHA_API GamepadTranslator {
public:
	/** @brief Configures the raw integer range for one @ref GamepadAxis. */
	void setAxisRange(GamepadAxis axis, const GamepadAbsRange& range) noexcept;
	/** @brief Updates the stick and trigger deadzone configuration. */
	void setDeadzone(const GamepadDeadzoneConfig& config) noexcept;
	/** @brief Translates one raw `evdev` event into zero, one or two Sepha events. */
	void translate(std::uint32_t pad, const EvdevRawEvent& raw, std::vector<Event>& outEvents);
	/** @brief Clears cached raw axes, emitted values, and hat state. */
	void reset() noexcept;

private:
	static constexpr std::size_t kAxisCount = static_cast<std::size_t>(GamepadAxis::Count);
	std::array<GamepadAbsRange, kAxisCount> ranges_ {};
	GamepadDeadzoneConfig deadzone_ {};
	std::array<float, kAxisCount> rawAxes_ {};
	std::array<float, kAxisCount> lastAxes_ {};
	std::int32_t hatX_ = 0;
	std::int32_t hatY_ = 0;
};

/**
 * @brief Manages connected gamepads, hotplug notifications, event polling, and rumble output.
 */
class MH_SEPHA_API GamepadManager {
public:
	/**
	 * @brief Constructs a manager watching @p inputDirectory for `event*` nodes.
	 * @param inputDirectory Directory containing evdev nodes (defaults to `"/dev/input"`).
	 */
	explicit GamepadManager(std::string inputDirectory = "/dev/input");
	/** @brief Closes all open device descriptors and the hotplug watch. */
	~GamepadManager();

	GamepadManager(const GamepadManager&) = delete;
	GamepadManager& operator=(const GamepadManager&) = delete;
	GamepadManager(GamepadManager&&) noexcept;
	GamepadManager& operator=(GamepadManager&&) noexcept;

	/** @brief Applies deadzone settings to all current and future pads. */
	void setDeadzone(const GamepadDeadzoneConfig& config);
	/** @brief Scans the input directory and emits @ref EventKind::GamepadDevice updates. */
	void scanDevices(std::vector<Event>& outEvents);
	/** @brief Processes hotplug notifications and drains pending events from all open pads. */
	void poll(std::vector<Event>& outEvents);
	/** @brief Polls all pending events and forwards them into @p window via `injectEvent`. */
	void pollInto(Window& window);
	/**
	 * @brief Triggers or stops dual-motor rumble on @p pad.
	 * @param pad Zero-based pad identifier.
	 * @param rumble Motor intensities and duration in milliseconds (`0` stops).
	 * @return True when the force-feedback effect was submitted, false if unsupported or invalid.
	 */
	bool setRumble(std::uint32_t pad, const GamepadRumble& rumble);
	/** @brief Returns metadata snapshots for all currently connected pads. */
	[[nodiscard]] std::vector<GamepadInfo> connectedPads() const;

private:
	struct Impl;
	std::unique_ptr<Impl> impl_;
};

} // namespace Sph

#endif // SPHGAMEPAD_HPP
