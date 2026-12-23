#include <Sepha/Platform/SphAndroidPlatformServices.hpp>
#include <utility>

namespace Sph {

std::vector<MonitorInfo> AndroidPlatformServices::monitors() const
{
	if (monitors_) {
		return monitors_();
	}
	MonitorInfo monitor;
	monitor.id = "android";
	monitor.name = "Android display";
	monitor.size = Extent { 1920, 1080 };
	monitor.workAreaSize = monitor.size;
	monitor.scale = 1.0f;
	monitor.primary = true;
	return { monitor };
}

PowerStatus AndroidPlatformServices::powerStatus() const
{
	return power_ ? power_() : PowerStatus {};
}

void AndroidPlatformServices::updateTrayItem(const TrayItem& item)
{
	upsertTrayItem(trayItems_, item);
}

bool AndroidPlatformServices::removeTrayItem(std::string_view id)
{
	return eraseTrayItem(trayItems_, id);
}

NativeDialogResult AndroidPlatformServices::showNativeDialog(const NativeDialogRequest& request)
{
	return dialogs_ ? dialogs_(request) : NativeDialogResult {};
}

} // namespace Sph
