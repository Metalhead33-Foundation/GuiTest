#ifndef SPHWIN32PLATFORMSERVICES_HPP
#define SPHWIN32PLATFORMSERVICES_HPP
/**
 * @file SphWin32PlatformServices.hpp
 * @brief Windows platform services: `EnumDisplayMonitors` monitors, `GetSystemPowerStatus` power,
 *        tray bookkeeping and comdlg32 / user32 native dialogs.
 */
#include <Sepha/Platform/SphPlatformServices.hpp>

namespace Sph {

class MH_SEPHA_API Win32PlatformServices final : public PlatformServices {
public:
	Win32PlatformServices();
	[[nodiscard]] std::vector<MonitorInfo> monitors() const override;
	[[nodiscard]] PowerStatus powerStatus() const override;
	void updateTrayItem(const TrayItem& item) override;
	bool removeTrayItem(std::string_view id) override;
	[[nodiscard]] std::vector<TrayItem> trayItems() const override { return trayItems_; }
	[[nodiscard]] NativeDialogResult showNativeDialog(const NativeDialogRequest& request) override;

private:
	std::vector<TrayItem> trayItems_;
};

} // namespace Sph
#endif // SPHWIN32PLATFORMSERVICES_HPP
