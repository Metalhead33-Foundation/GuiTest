#include <Sepha/Platform/SphPlatformAdapters.hpp>
#include <algorithm>
#include <cctype>
#include <cstdlib>

namespace Sph {

namespace {

std::string percentEncodePath(std::string_view path)
{
	static constexpr char kHex[] = "0123456789ABCDEF";
	std::string result;
	for (const char character : path) {
		const unsigned char value = static_cast<unsigned char>(character);
		if (std::isalnum(value) != 0 || character == '/' || character == '-' || character == '_'
			|| character == '.' || character == '~') {
			result.push_back(character);
		} else {
			result.push_back('%');
			result.push_back(kHex[(value >> 4) & 0x0F]);
			result.push_back(kHex[value & 0x0F]);
		}
	}
	return result;
}

int hexDigit(char character) noexcept
{
	if (character >= '0' && character <= '9')
		return character - '0';
	if (character >= 'a' && character <= 'f')
		return character - 'a' + 10;
	if (character >= 'A' && character <= 'F')
		return character - 'A' + 10;
	return -1;
}

std::string percentDecodePath(std::string_view path)
{
	std::string result;
	for (std::size_t index = 0; index < path.size(); ++index) {
		if (path[index] == '%' && index + 2 < path.size()) {
			const int high = hexDigit(path[index + 1]);
			const int low = hexDigit(path[index + 2]);
			if (high >= 0 && low >= 0) {
				result.push_back(static_cast<char>((high << 4) | low));
				index += 2;
				continue;
			}
		}
		result.push_back(path[index]);
	}
	return result;
}

std::string_view trim(std::string_view text) noexcept
{
	while (!text.empty() && (text.front() == ' ' || text.front() == '\t' || text.front() == '\r'))
		text.remove_prefix(1);
	while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r'))
		text.remove_suffix(1);
	return text;
}

} // namespace

bool applyNetWorkArea(MonitorInfo& monitor, int x, int y, int width, int height) noexcept
{
	if (width <= 0 || height <= 0)
		return false;
	const int monitorLeft = monitor.position.x;
	const int monitorTop = monitor.position.y;
	const int monitorRight = monitorLeft + monitor.size.width;
	const int monitorBottom = monitorTop + monitor.size.height;
	const int left = std::clamp(x, monitorLeft, monitorRight);
	const int top = std::clamp(y, monitorTop, monitorBottom);
	const int right = std::clamp(x + width, left, monitorRight);
	const int bottom = std::clamp(y + height, top, monitorBottom);
	monitor.workAreaPosition = Position { left, top };
	monitor.workAreaSize = Extent { right - left, bottom - top };
	return monitor.workAreaSize.width > 0 && monitor.workAreaSize.height > 0;
}

std::optional<PowerStatus> parseSysfsPowerStatus(std::string_view text)
{
	bool haveCapacity = false;
	int capacity = 0;
	std::string status;
	std::size_t lineStart = 0;
	while (lineStart <= text.size()) {
		const std::size_t newline = text.find('\n', lineStart);
		const std::string_view line = text.substr(lineStart,
newline == std::string_view::npos ? std::string_view::npos : newline - lineStart);
		const std::size_t equals = line.find('=');
		if (equals != std::string_view::npos) {
			const std::string_view key = trim(line.substr(0, equals));
			const std::string_view value = trim(line.substr(equals + 1));
			if (key == "POWER_SUPPLY_CAPACITY") {
				const std::string copy(value);
				char* end = nullptr;
				const long parsed = std::strtol(copy.c_str(), &end, 10);
				if (end != copy.c_str() && parsed >= 0 && parsed <= 100) {
					capacity = static_cast<int>(parsed);
					haveCapacity = true;
				}
			} else if (key == "POWER_SUPPLY_STATUS") {
				status = std::string(value);
			}
		}
		if (newline == std::string_view::npos)
			break;
		lineStart = newline + 1;
	}
	if (!haveCapacity)
		return std::nullopt;
	PowerStatus power;
	power.batteryPercent = static_cast<float>(capacity) / 100.0f;
	if (status == "Discharging") {
		power.source = PowerSource::Battery;
		power.charging = false;
	} else if (status == "Charging") {
		power.source = PowerSource::Ac;
		power.charging = true;
	} else {
		power.source = PowerSource::Ac;
		power.charging = false;
	}
	power.lowPower = power.source == PowerSource::Battery && !power.charging && capacity <= 10;
	return power;
}

std::string clipboardUriListFromPaths(std::span<const std::string> paths)
{
	std::string result;
	for (const std::string& path : paths) {
		if (path.empty())
			continue;
		result += "file://";
		if (path.front() != '/')
			result += '/';
		result += percentEncodePath(path);
		result += "\r\n";
	}
	return result;
}

std::vector<std::string> clipboardPathsFromUriList(std::string_view text)
{
	std::vector<std::string> paths;
	std::size_t lineStart = 0;
	while (lineStart <= text.size()) {
		const std::size_t newline = text.find('\n', lineStart);
		std::string_view line = text.substr(lineStart,
newline == std::string_view::npos ? std::string_view::npos : newline - lineStart);
		line = trim(line);
		if (!line.empty() && line.front() != '#') {
			constexpr std::string_view prefix = "file://";
			if (line.size() > prefix.size() && line.substr(0, prefix.size()) == prefix) {
				std::string_view rest = line.substr(prefix.size());
				// Optional authority (empty or localhost): file:///path or file://localhost/path.
				if (rest.substr(0, 9) == "localhost")
					rest.remove_prefix(9);
				if (!rest.empty() && rest.front() == '/')
					paths.push_back(percentDecodePath(rest));
			}
		}
		if (newline == std::string_view::npos)
			break;
		lineStart = newline + 1;
	}
	return paths;
}

void setClipboardPaths(ClipboardPayload& payload, std::span<const std::string> paths)
{
	const std::string uriList = clipboardUriListFromPaths(paths);
	payload.setBytes(ClipboardFormatUriList, clipboardBytesFromString(uriList));
	std::string fileList;
	for (const std::string& path : paths) {
		if (path.empty())
			continue;
		fileList += path;
		fileList += '\n';
	}
	payload.setBytes(ClipboardFormatFileList, clipboardBytesFromString(fileList));
}

std::vector<std::string> clipboardPaths(const ClipboardPayload& payload)
{
	if (payload.hasFormat(ClipboardFormatUriList)) {
		const std::vector<std::string> paths =
			clipboardPathsFromUriList(clipboardStringFromBytes(payload.bytes(ClipboardFormatUriList)));
		if (!paths.empty())
			return paths;
	}
	std::vector<std::string> paths;
	if (!payload.hasFormat(ClipboardFormatFileList))
		return paths;
	const std::string list = clipboardStringFromBytes(payload.bytes(ClipboardFormatFileList));
	std::size_t start = 0;
	while (start <= list.size()) {
		const std::size_t end = list.find('\n', start);
		std::string_view line = std::string_view(list).substr(start,
end == std::string::npos ? std::string::npos : end - start);
		line = trim(line);
		if (!line.empty())
			paths.emplace_back(line);
		if (end == std::string::npos)
			break;
		start = end + 1;
	}
	return paths;
}

} // namespace Sph
