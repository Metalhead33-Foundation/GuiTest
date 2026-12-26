#ifndef SPHPLATFORMSERVICES_HPP
#define SPHPLATFORMSERVICES_HPP
/**
 * @file SphPlatformServices.hpp
 * @brief Platform service seam: monitors/work areas, power status, tray items and native dialogs.
 *
 * `PlatformServices` is the abstract contract a backend adapter implements; `NullPlatformServices`
 * is the headless implementation used by tests and the null backend - it serves a configurable
 * monitor/power snapshot, records tray and dialog requests and replays queued dialog results.
 * The free helpers keep placement arithmetic (monitor lookup, work-area clamping) testable
 * without a window system.
 */
#include <Sepha/SphWindow.hpp>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace Sph {

/** @brief What powers the machine. */
enum class PowerSource : std::uint8_t { Unknown, Ac, Battery };

/** @brief One monitor: bounds, work area (screen minus taskbar/panels), scale and primary flag. */
struct MonitorInfo {
	std::string id;                     ///< Stable platform id.
	std::string name;                   ///< Display name.
	Position position { 0, 0 };         ///< Screen position of the monitor's top-left.
Extent size { 0, 0 };               ///< Full monitor extent in pixels.
Position workAreaPosition { 0, 0 }; ///< Work area top-left.
Extent workAreaSize { 0, 0 };       ///< Work area extent in pixels.
float scale = 1.0f;                 ///< Display scale factor.
bool primary = false;               ///< True for the primary monitor.
};

/** @brief One monitor video mode. */
struct DisplayMode {
	int width = 0;                   ///< Horizontal resolution in pixels.
	int height = 0;                  ///< Vertical resolution in pixels.
	std::uint32_t refreshMillihertz = 0; ///< Refresh rate in millihertz (for example 60000 for 60 Hz).
	int bitsPerPixel = 32;           ///< Colour depth in bits per pixel.
	bool current = false;            ///< True when this is the monitor's active mode.

	/** @brief Returns the refresh rate in Hertz. */
	[[nodiscard]] double refreshHz() const noexcept
	{
		return static_cast<double>(refreshMillihertz) / 1000.0;
	}
};

/** @brief Power/battery snapshot. */
struct PowerStatus {
PowerSource source = PowerSource::Unknown; ///< Power source.
float batteryPercent = 1.0f;               ///< Charge in `[0, 1]`; 1 on AC.
bool charging = false;                     ///< True while charging.
bool lowPower = false;                     ///< True when the system asks to save power.
};

/** @brief One notification-area item. */
struct TrayItem {
std::string id;       ///< Stable item id.
std::string tooltip;  ///< Hover text.
std::string iconPath; ///< Icon asset path; empty hides the icon.
bool visible = true;  ///< Whether the item is shown.
};

/** @brief What a native dialog asks for. */
enum class NativeDialogKind : std::uint8_t { FileOpen, FileSave, FolderOpen, Color, Font, Message };

/** @brief Linear RGBA colour returned by a native colour dialog. */
struct NativeColor {
float r = 0.0f; ///< Red.
float g = 0.0f; ///< Green.
float b = 0.0f; ///< Blue.
float a = 1.0f; ///< Alpha.
};

/** @brief Parameters of one native dialog request. */
struct NativeDialogRequest {
NativeDialogKind kind = NativeDialogKind::FileOpen; ///< Dialog kind.
std::string title;                    ///< Dialog title.
std::string initialPath;              ///< Starting directory/file.
std::vector<std::string> filters;     ///< `description|pattern` filters, in order.
bool multiple = false;                ///< Allow multiple selection.
std::uint32_t flags = 0;              ///< Platform-independent option bits.
};

/** @brief Result of a native dialog; fields are used according to the request kind. */
struct NativeDialogResult {
bool accepted = false;            ///< True when the user confirmed.
std::vector<std::string> paths;   ///< Selected paths (file/folder dialogs).
NativeColor colour;               ///< Chosen colour (colour dialog).
std::string fontFamily;           ///< Chosen family (font dialog).
float fontSize = 0.0f;            ///< Chosen size (font dialog).
std::uint32_t messageResult = 0;  ///< Pressed button index (message dialog).
};

/// @brief Inserts @p item into @p items, replacing the entry with the same id when present.
MH_SEPHA_API void upsertTrayItem(std::vector<TrayItem>& items, const TrayItem& item);
/// @brief Removes the tray entry with @p id from @p items; false when absent.
MH_SEPHA_API bool eraseTrayItem(std::vector<TrayItem>& items, std::string_view id);

/** @brief Abstract platform service adapter. */
class MH_SEPHA_API PlatformServices {
public:
virtual ~PlatformServices() = default;
/// @brief Monitors in platform order.
[[nodiscard]] virtual std::vector<MonitorInfo> monitors() const = 0;
/**
 * @brief Enumerates supported video modes for the monitor with @p monitorId.
 * @param monitorId Monitor identifier from @ref MonitorInfo::id (empty selects the primary monitor).
 * @return Supported modes sorted descending by resolution and refresh rate.
 */
[[nodiscard]] virtual std::vector<DisplayMode> displayModes(std::string_view monitorId) const
{
	(void)monitorId;
	return {};
}
/**
 * @brief Acquires a ref-counted screensaver/idle-sleep inhibition token.
 * @param reason Short human-readable reason (for example `"cutscene"` or `"gamepad"`).
 * @return Non-zero token to pass to @ref releaseIdleInhibit, or `0` on failure.
 */
virtual std::uint64_t acquireIdleInhibit(std::string_view reason)
{
	(void)reason;
	return 0;
}
/**
 * @brief Releases a previously acquired idle-inhibition token.
 * @param token Token returned by @ref acquireIdleInhibit.
 * @return True when the token was active and removed.
 */
virtual bool releaseIdleInhibit(std::uint64_t token)
{
	(void)token;
	return false;
}
/** @brief True while at least one idle-inhibition token is active. */
[[nodiscard]] virtual bool isIdleInhibited() const { return false; }
/// @brief Current power/battery status.
[[nodiscard]] virtual PowerStatus powerStatus() const = 0;
/// @brief Adds or updates a tray item by id.
virtual void updateTrayItem(const TrayItem& item) = 0;
/// @brief Removes a tray item; false when absent.
virtual bool removeTrayItem(std::string_view id) = 0;
/// @brief Current tray items in insertion order.
[[nodiscard]] virtual std::vector<TrayItem> trayItems() const = 0;
/// @brief Runs one native dialog; adapters that cannot show it return a default result.
[[nodiscard]] virtual NativeDialogResult showNativeDialog(const NativeDialogRequest& request) = 0;
};

/**
 * @brief Creates the platform's `PlatformServices` implementation.
 * @return `Win32PlatformServices` / `CocoaPlatformServices` / `AndroidPlatformServices` when built
 *         for them, `LinuxPlatformServices` on a Linux/BSD X11 or XCB build, and
 *         `NullPlatformServices` otherwise. Never null.
 */
[[nodiscard]] MH_SEPHA_API std::unique_ptr<PlatformServices> createPlatformServices();

/// @brief Monitor whose full rectangle contains @p point, else the primary monitor, else null.
[[nodiscard]] MH_SEPHA_API const MonitorInfo* monitorForPoint(
const std::vector<MonitorInfo>& monitors, const Position& point) noexcept;
/// @brief True when a rectangle of @p size at @p origin lies inside @p monitor's work area.
[[nodiscard]] MH_SEPHA_API bool fitsInWorkArea(const MonitorInfo& monitor, const Position& origin,
		const Extent& size) noexcept;
/// @brief Clamps @p preferred so a window of @p size fits inside @p monitor's work area.
[[nodiscard]] MH_SEPHA_API Position placeInWorkArea(const MonitorInfo& monitor,
const Extent& windowSize, const Position& preferred) noexcept;

/** @brief Headless implementation: configured snapshot, recorded tray/dialog traffic. */
class MH_SEPHA_API NullPlatformServices final : public PlatformServices {
public:
/// @brief Starts with one 1920x1080 primary monitor (work area 1920x1040) and AC power.
NullPlatformServices();
/// @brief Replaces the monitor list.
void setMonitors(std::vector<MonitorInfo> value);
/// @brief Replaces the display-mode list returned for @p monitorId.
void setDisplayModes(std::string_view monitorId, std::vector<DisplayMode> modes);
/// @brief Number of active idle-inhibition tokens.
[[nodiscard]] std::size_t idleInhibitCount() const noexcept { return idleTokens_.size(); }
/// @brief Recorded reasons for currently active idle-inhibition tokens.
[[nodiscard]] const std::map<std::uint64_t, std::string>& idleInhibitReasons() const noexcept
{
	return idleTokens_;
}
/// @brief Replaces the power snapshot.
void setPowerStatus(PowerStatus value) noexcept { power_ = value; }
/// @brief Queues the result the next @ref showNativeDialog returns.
void queueDialogResult(NativeDialogResult value);
/// @brief Requests received by @ref showNativeDialog, in order.
[[nodiscard]] const std::vector<NativeDialogRequest>& dialogRequests() const noexcept
{
return dialogRequests_;
}
/// @brief The configured power snapshot.
[[nodiscard]] const PowerStatus& power() const noexcept { return power_; }
[[nodiscard]] std::vector<MonitorInfo> monitors() const override { return monitors_; }
[[nodiscard]] std::vector<DisplayMode> displayModes(std::string_view monitorId) const override;
std::uint64_t acquireIdleInhibit(std::string_view reason) override;
bool releaseIdleInhibit(std::uint64_t token) override;
[[nodiscard]] bool isIdleInhibited() const override { return !idleTokens_.empty(); }
[[nodiscard]] PowerStatus powerStatus() const override { return power_; }
void updateTrayItem(const TrayItem& item) override;
bool removeTrayItem(std::string_view id) override;
[[nodiscard]] std::vector<TrayItem> trayItems() const override { return trayItems_; }
[[nodiscard]] NativeDialogResult showNativeDialog(const NativeDialogRequest& request) override;

private:
std::vector<MonitorInfo> monitors_;
std::map<std::string, std::vector<DisplayMode>> displayModes_;
std::map<std::uint64_t, std::string> idleTokens_;
std::uint64_t nextIdleToken_ = 1;
PowerStatus power_;
std::vector<TrayItem> trayItems_;
std::vector<NativeDialogRequest> dialogRequests_;
std::vector<NativeDialogResult> queuedDialogResults_;
};

} // namespace Sph
#endif // SPHPLATFORMSERVICES_HPP
