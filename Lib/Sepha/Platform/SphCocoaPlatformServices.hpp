#ifndef SPHCOCOAPLATFORMSERVICES_HPP
#define SPHCOCOAPLATFORMSERVICES_HPP
/**
 * @file SphCocoaPlatformServices.hpp
 * @brief macOS platform services: `NSScreen` monitors, `NSProcessInfo` power, tray bookkeeping and
 *        `NSOpenPanel` / `NSSavePanel` / `NSAlert` dialogs.
 */
#include <Sepha/Platform/SphPlatformServices.hpp>

namespace Sph {

class MH_SEPHA_API CocoaPlatformServices final : public PlatformServices {
public:
	CocoaPlatformServices();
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
#endif // SPHCOCOAPLATFORMSERVICES_HPP
