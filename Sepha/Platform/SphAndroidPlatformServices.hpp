#ifndef SPHANDROIDPLATFORMSERVICES_HPP
#define SPHANDROIDPLATFORMSERVICES_HPP
/**
 * @file SphAndroidPlatformServices.hpp
 * @brief Host-bridge Android platform services: the activity's JNI layer supplies monitor, power
 *        and dialog callbacks, exactly like `AndroidClipboard` supplies the clipboard.
 *
 * Android's `DisplayManager`, `BatteryManager`, tray notifications and SAF pickers live in the Java
 * activity; a native library reaches them only through JNI. The bridge setters are what a host
 * installs; without them the adapter answers the headless defaults (one primary monitor, unknown
 * power, declined dialogs) and keeps the tray list as bookkeeping. It has no Android API
 * dependencies, so it compiles and is tested on every host.
 */
#include <Sepha/Platform/SphPlatformServices.hpp>
#include <functional>

namespace Sph {

class MH_SEPHA_API AndroidPlatformServices final : public PlatformServices {
public:
	using MonitorProvider = std::function<std::vector<MonitorInfo>()>;
	using PowerProvider = std::function<PowerStatus()>;
	using DialogHandler = std::function<NativeDialogResult(const NativeDialogRequest&)>;

	AndroidPlatformServices() = default;
	/** @brief Installs the monitor provider (the activity's display metrics). */
	void setMonitorProvider(MonitorProvider provider) { monitors_ = std::move(provider); }
	/** @brief Installs the power provider (the battery manager). */
	void setPowerProvider(PowerProvider provider) { power_ = std::move(provider); }
	/** @brief Installs the dialog handler (SAF / notification pickers). */
	void setDialogHandler(DialogHandler handler) { dialogs_ = std::move(handler); }

	[[nodiscard]] std::vector<MonitorInfo> monitors() const override;
	[[nodiscard]] PowerStatus powerStatus() const override;
	void updateTrayItem(const TrayItem& item) override;
	bool removeTrayItem(std::string_view id) override;
	[[nodiscard]] std::vector<TrayItem> trayItems() const override { return trayItems_; }
	[[nodiscard]] NativeDialogResult showNativeDialog(const NativeDialogRequest& request) override;

private:
	MonitorProvider monitors_;
	PowerProvider power_;
	DialogHandler dialogs_;
	std::vector<TrayItem> trayItems_;
};

} // namespace Sph
#endif // SPHANDROIDPLATFORMSERVICES_HPP
