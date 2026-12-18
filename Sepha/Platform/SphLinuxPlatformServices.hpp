#ifndef SPHLINUXPLATFORMSERVICES_HPP
#define SPHLINUXPLATFORMSERVICES_HPP
/**
 * @file SphLinuxPlatformServices.hpp
 * @brief Linux/BSD platform services: XRandR monitors, sysfs power, tray bookkeeping and a
 *        zenity-backed dialog fallback (overridable through `setDialogHandler`).
 *
 * @note The sysfs read uses `std::ifstream` because Sepha's only library dependency is Kaldi;
 *       see the layering exception in @ref sph_platform_adapters_reuse (`docs/REUSE.md` §3.2).
 */
#include <Sepha/Platform/SphPlatformServices.hpp>
#include <functional>

namespace Sph {

class MH_SEPHA_API LinuxPlatformServices final : public PlatformServices {
public:
	using DialogHandler = std::function<NativeDialogResult(const NativeDialogRequest&)>;
	LinuxPlatformServices();
	/// @brief Overrides dialog presentation (for example, an XDG portal or GTK host).
	void setDialogHandler(DialogHandler handler);
	[[nodiscard]] std::vector<MonitorInfo> monitors() const override;
	[[nodiscard]] PowerStatus powerStatus() const override;
	void updateTrayItem(const TrayItem& item) override;
	bool removeTrayItem(std::string_view id) override;
	[[nodiscard]] std::vector<TrayItem> trayItems() const override { return trayItems_; }
	[[nodiscard]] NativeDialogResult showNativeDialog(const NativeDialogRequest& request) override;
private:
	std::vector<TrayItem> trayItems_;
	DialogHandler dialogHandler_;
};

} // namespace Sph
#endif // SPHLINUXPLATFORMSERVICES_HPP
