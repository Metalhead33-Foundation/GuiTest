#ifndef SPHLINUXPLATFORMSERVICES_HPP
#define SPHLINUXPLATFORMSERVICES_HPP
/**
 * @file SphLinuxPlatformServices.hpp
 * @brief Linux/BSD platform services: XRandR monitors, sysfs power, tray bookkeeping and a
 *        zenity-backed dialog fallback (overridable through `setDialogHandler`).
 */
#include <Sepha/Platform/SphPlatformServices.hpp>
#include <functional>
#include <map>
#include <memory>

namespace Sph {

class MH_SEPHA_API LinuxPlatformServices final : public PlatformServices {
public:
	using DialogHandler = std::function<NativeDialogResult(const NativeDialogRequest&)>;
	LinuxPlatformServices();
	~LinuxPlatformServices() override;
	/// @brief Overrides dialog presentation (for example, an XDG portal or GTK host).
	void setDialogHandler(DialogHandler handler);
	[[nodiscard]] std::vector<MonitorInfo> monitors() const override;
	[[nodiscard]] std::vector<DisplayMode> displayModes(std::string_view monitorId) const override;
	[[nodiscard]] PowerStatus powerStatus() const override;
	void updateTrayItem(const TrayItem& item) override;
	bool removeTrayItem(std::string_view id) override;
	[[nodiscard]] std::vector<TrayItem> trayItems() const override { return trayItems_; }
	[[nodiscard]] NativeDialogResult showNativeDialog(const NativeDialogRequest& request) override;
	std::uint64_t acquireIdleInhibit(std::string_view reason) override;
	bool releaseIdleInhibit(std::uint64_t token) override;
	[[nodiscard]] bool isIdleInhibited() const override { return !idleTokens_.empty(); }
private:
	struct IdleState;
	std::vector<TrayItem> trayItems_;
	DialogHandler dialogHandler_;
	std::map<std::uint64_t, std::string> idleTokens_;
	std::uint64_t nextIdleToken_ = 1;
	std::unique_ptr<IdleState> idleState_;
};

} // namespace Sph
#endif // SPHLINUXPLATFORMSERVICES_HPP
