#include <Sepha/Platform/SphPlatformServices.hpp>
#include <algorithm>

namespace Sph {

namespace {

bool contains(const MonitorInfo& monitor, const Position& point) noexcept
{
	return point.x >= monitor.position.x && point.y >= monitor.position.y
		&& point.x < monitor.position.x + monitor.size.width
		&& point.y < monitor.position.y + monitor.size.height;
}

} // namespace

const MonitorInfo* monitorForPoint(const std::vector<MonitorInfo>& monitors,
		const Position& point) noexcept
{
	for (const MonitorInfo& monitor : monitors)
		if (contains(monitor, point))
			return &monitor;
	for (const MonitorInfo& monitor : monitors)
		if (monitor.primary)
			return &monitor;
	return monitors.empty() ? nullptr : &monitors.front();
}

bool fitsInWorkArea(const MonitorInfo& monitor, const Position& origin, const Extent& size) noexcept
{
	return origin.x >= monitor.workAreaPosition.x && origin.y >= monitor.workAreaPosition.y
		&& origin.x + size.width <= monitor.workAreaPosition.x + monitor.workAreaSize.width
		&& origin.y + size.height <= monitor.workAreaPosition.y + monitor.workAreaSize.height;
}

Position placeInWorkArea(const MonitorInfo& monitor, const Extent& windowSize,
		const Position& preferred) noexcept
{
	Position result = preferred;
	const int minX = monitor.workAreaPosition.x;
	const int minY = monitor.workAreaPosition.y;
	const int maxX = std::max(minX,
monitor.workAreaPosition.x + monitor.workAreaSize.width - windowSize.width);
	const int maxY = std::max(minY,
monitor.workAreaPosition.y + monitor.workAreaSize.height - windowSize.height);
	result.x = std::clamp(preferred.x, minX, maxX);
	result.y = std::clamp(preferred.y, minY, maxY);
	return result;
}

void upsertTrayItem(std::vector<TrayItem>& items, const TrayItem& item)
{
	for (TrayItem& existing : items)
		if (existing.id == item.id) {
			existing = item;
			return;
		}
	items.push_back(item);
}

bool eraseTrayItem(std::vector<TrayItem>& items, std::string_view id)
{
	const auto found = std::find_if(items.begin(), items.end(),
		[id](const TrayItem& item) { return item.id == id; });
	if (found == items.end())
		return false;
	items.erase(found);
	return true;
}

NullPlatformServices::NullPlatformServices()
{
	MonitorInfo monitor;
	monitor.id = "primary";
	monitor.name = "Primary";
	monitor.position = Position { 0, 0 };
	monitor.size = Extent { 1920, 1080 };
	monitor.workAreaPosition = Position { 0, 0 };
	monitor.workAreaSize = Extent { 1920, 1040 };
	monitor.primary = true;
	monitors_.push_back(monitor);
	displayModes_["primary"] = { DisplayMode { 1920, 1080, 60000, 32, true } };
	power_.source = PowerSource::Ac;
	power_.batteryPercent = 1.0f;
}

void NullPlatformServices::setMonitors(std::vector<MonitorInfo> value)
{
	monitors_ = std::move(value);
}

void NullPlatformServices::setDisplayModes(std::string_view monitorId, std::vector<DisplayMode> modes)
{
	displayModes_[std::string(monitorId)] = std::move(modes);
}

std::vector<DisplayMode> NullPlatformServices::displayModes(std::string_view monitorId) const
{
	std::string key(monitorId);
	if (key.empty()) {
		for (const MonitorInfo& monitor : monitors_) {
			if (monitor.primary) {
				key = monitor.id;
				break;
			}
		}
		if (key.empty() && !monitors_.empty()) {
			key = monitors_.front().id;
		}
	}
	const auto it = displayModes_.find(key);
	if (it != displayModes_.end()) {
		return it->second;
	}
	return {};
}

std::uint64_t NullPlatformServices::acquireIdleInhibit(std::string_view reason)
{
	const std::uint64_t token = nextIdleToken_++;
	idleTokens_.emplace(token, std::string(reason));
	return token;
}

bool NullPlatformServices::releaseIdleInhibit(std::uint64_t token)
{
	return idleTokens_.erase(token) > 0;
}

void NullPlatformServices::queueDialogResult(NativeDialogResult value)
{
	queuedDialogResults_.push_back(std::move(value));
}

void NullPlatformServices::updateTrayItem(const TrayItem& item)
{
	upsertTrayItem(trayItems_, item);
}

bool NullPlatformServices::removeTrayItem(std::string_view id)
{
	return eraseTrayItem(trayItems_, id);
}

NativeDialogResult NullPlatformServices::showNativeDialog(const NativeDialogRequest& request)
{
	dialogRequests_.push_back(request);
	if (queuedDialogResults_.empty())
		return NativeDialogResult {};
	NativeDialogResult result = std::move(queuedDialogResults_.front());
	queuedDialogResults_.erase(queuedDialogResults_.begin());
	return result;
}

} // namespace Sph
