#include <Sepha/Platform/SphPlatformAdapters.hpp>
#include <Elvavena/Util/Core/ElvStringUtil.hpp>
#include <algorithm>
#include <cctype>
#include <cmath>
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

} // namespace

void appendTextCodePoint(TextEvent& event, char32_t codepoint) noexcept
{
	char bytes[4] = {};
	std::uint8_t length = 0;
	if (codepoint < 0x80) {
		bytes[0] = static_cast<char>(codepoint);
		length = 1;
	} else if (codepoint < 0x800) {
		bytes[0] = static_cast<char>(0xc0 | (codepoint >> 6));
		bytes[1] = static_cast<char>(0x80 | (codepoint & 0x3f));
		length = 2;
	} else if (codepoint < 0x10000) {
		bytes[0] = static_cast<char>(0xe0 | (codepoint >> 12));
		bytes[1] = static_cast<char>(0x80 | ((codepoint >> 6) & 0x3f));
		bytes[2] = static_cast<char>(0x80 | (codepoint & 0x3f));
		length = 3;
	} else {
		bytes[0] = static_cast<char>(0xf0 | (codepoint >> 18));
		bytes[1] = static_cast<char>(0x80 | ((codepoint >> 12) & 0x3f));
		bytes[2] = static_cast<char>(0x80 | ((codepoint >> 6) & 0x3f));
		bytes[3] = static_cast<char>(0x80 | (codepoint & 0x3f));
		length = 4;
	}
	for (std::uint8_t index = 0; index < length; ++index) {
		if (event.length < sizeof(event.text))
			event.text[event.length++] = bytes[index];
	}
}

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
			const std::string_view key = Elv::Util::trim(line.substr(0, equals), " \t\r");
			const std::string_view value = Elv::Util::trim(line.substr(equals + 1), " \t\r");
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
		line = Elv::Util::trim(line, " \t\r");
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
		line = Elv::Util::trim(line, " \t\r");
		if (!line.empty())
			paths.emplace_back(line);
		if (end == std::string::npos)
			break;
		start = end + 1;
	}
	return paths;
}

RelativePointerAccumulator::Delta RelativePointerAccumulator::push(double rawDx, double rawDy) noexcept
{
	Delta out;
	const double safeX = std::isfinite(rawDx) ? rawDx : 0.0;
	const double safeY = std::isfinite(rawDy) ? rawDy : 0.0;
	out.rawDx = static_cast<float>(safeX);
	out.rawDy = static_cast<float>(safeY);

	const double totalX = static_cast<double>(remainderX_) + safeX;
	const double totalY = static_cast<double>(remainderY_) + safeY;
	const double wholeX = std::trunc(totalX);
	const double wholeY = std::trunc(totalY);
	out.dx = static_cast<int>(wholeX);
	out.dy = static_cast<int>(wholeY);
	remainderX_ = static_cast<float>(totalX - wholeX);
	remainderY_ = static_cast<float>(totalY - wholeY);
	return out;
}

void RelativePointerAccumulator::reset() noexcept
{
	remainderX_ = 0.0f;
	remainderY_ = 0.0f;
}

const char* x11CursorThemeName(PointerCursorShape shape) noexcept
{
	switch (shape) {
		case PointerCursorShape::Arrow: return "left_ptr";
		case PointerCursorShape::Text: return "xterm";
		case PointerCursorShape::Hand: return "pointer";
		case PointerCursorShape::Crosshair: return "crosshair";
		case PointerCursorShape::Wait: return "watch";
		case PointerCursorShape::Progress: return "left_ptr_watch";
		case PointerCursorShape::ResizeHorizontal: return "ew-resize";
		case PointerCursorShape::ResizeVertical: return "ns-resize";
		case PointerCursorShape::ResizeNwSe: return "nwse-resize";
		case PointerCursorShape::ResizeNeSw: return "nesw-resize";
		case PointerCursorShape::ResizeAll: return "fleur";
		case PointerCursorShape::NotAllowed: return "not-allowed";
	}
	return "left_ptr";
}

unsigned x11CursorFontGlyph(PointerCursorShape shape) noexcept
{
	// Standard X11/cursorfont.h glyph indices; duplicated numerically so this header needs no Xlib.
	switch (shape) {
		case PointerCursorShape::Arrow: return 68;            // XC_left_ptr
		case PointerCursorShape::Text: return 152;            // XC_xterm
		case PointerCursorShape::Hand: return 60;             // XC_hand2
		case PointerCursorShape::Crosshair: return 34;        // XC_crosshair
		case PointerCursorShape::Wait: return 150;            // XC_watch
		case PointerCursorShape::Progress: return 150;        // XC_watch
		case PointerCursorShape::ResizeHorizontal: return 108;// XC_sb_h_double_arrow
		case PointerCursorShape::ResizeVertical: return 116;  // XC_sb_v_double_arrow
		case PointerCursorShape::ResizeNwSe: return 134;      // XC_top_left_corner
		case PointerCursorShape::ResizeNeSw: return 136;      // XC_top_right_corner
		case PointerCursorShape::ResizeAll: return 52;        // XC_fleur
		case PointerCursorShape::NotAllowed: return 0;        // XC_X_cursor
	}
	return 68;
}

Position clampedCursorHotspot(const CursorBitmap& bitmap) noexcept
{
	if (!bitmap.valid()) {
		return Position { 0, 0 };
	}
	return Position {
		std::clamp(bitmap.hotspotX, 0, bitmap.width - 1),
		std::clamp(bitmap.hotspotY, 0, bitmap.height - 1)
	};
}

std::vector<std::uint32_t> premultiplyCursorArgb32(const CursorBitmap& bitmap)
{
	std::vector<std::uint32_t> out;
	if (!bitmap.valid()) {
		return out;
	}
	const std::size_t count = static_cast<std::size_t>(bitmap.width)
		* static_cast<std::size_t>(bitmap.height);
	out.reserve(count);
	for (std::size_t i = 0; i < count; ++i) {
		const auto& p = bitmap.pixels[i];
		const std::uint32_t a = p.a;
		const std::uint32_t r = (static_cast<std::uint32_t>(p.r) * a + 127u) / 255u;
		const std::uint32_t g = (static_cast<std::uint32_t>(p.g) * a + 127u) / 255u;
		const std::uint32_t b = (static_cast<std::uint32_t>(p.b) * a + 127u) / 255u;
		out.push_back((a << 24) | (r << 16) | (g << 8) | b);
	}
	return out;
}

std::uint32_t computeRefreshMillihertz(
	std::uint64_t dotClockHz, std::uint32_t hTotal, std::uint32_t vTotal,
	bool interlaced, bool doubleScan) noexcept
{
	if (dotClockHz == 0 || hTotal == 0 || vTotal == 0) {
		return 0;
	}
	const double denom = static_cast<double>(hTotal) * static_cast<double>(vTotal);
	double hz = static_cast<double>(dotClockHz) / denom;
	if (interlaced) {
		hz *= 2.0;
	}
	if (doubleScan) {
		hz *= 0.5;
	}
	if (!std::isfinite(hz) || hz <= 0.0) {
		return 0;
	}
	return static_cast<std::uint32_t>(std::llround(hz * 1000.0));
}

std::string bcp47FromXkbGroupName(std::string_view groupName)
{
	const std::string lower = Elv::Util::asciiLower(Elv::Util::trim(groupName, " \t\r\n"));
	if (lower.empty()) {
		return "en-US";
	}
	if (lower.find("english (uk)") != std::string::npos
	    || lower.find("english (gb)") != std::string::npos
	    || lower == "gb" || lower == "uk") {
		return "en-GB";
	}
	if (lower.find("english") != std::string::npos || lower == "us") {
		return "en-US";
	}
	if (lower.find("hungarian") != std::string::npos || lower == "hu") {
		return "hu-HU";
	}
	if (lower.find("german") != std::string::npos || lower == "de") {
		return "de-DE";
	}
	if (lower.find("french") != std::string::npos || lower == "fr") {
		return "fr-FR";
	}
	if (lower.find("spanish") != std::string::npos || lower == "es") {
		return "es-ES";
	}
	if (lower.find("italian") != std::string::npos || lower == "it") {
		return "it-IT";
	}
	if (lower.find("portuguese") != std::string::npos || lower == "pt") {
		return "pt-BR";
	}
	if (lower.find("polish") != std::string::npos || lower == "pl") {
		return "pl-PL";
	}
	if (lower.find("russian") != std::string::npos || lower == "ru") {
		return "ru-RU";
	}
	if (lower.find("japanese") != std::string::npos || lower == "ja" || lower == "jp") {
		return "ja-JP";
	}
	if (lower.find("chinese") != std::string::npos || lower == "zh" || lower == "cn") {
		return "zh-CN";
	}
	if (lower.find("korean") != std::string::npos || lower == "ko" || lower == "kr") {
		return "ko-KR";
	}
	if (lower.find("czech") != std::string::npos || lower == "cs" || lower == "cz") {
		return "cs-CZ";
	}
	if (lower.find("slovak") != std::string::npos || lower == "sk") {
		return "sk-SK";
	}
	if (lower.find("dutch") != std::string::npos || lower == "nl") {
		return "nl-NL";
	}
	if (lower.find("swedish") != std::string::npos || lower == "sv" || lower == "se") {
		return "sv-SE";
	}
	if (lower.size() == 2 && std::isalpha(static_cast<unsigned char>(lower[0])) != 0
	    && std::isalpha(static_cast<unsigned char>(lower[1])) != 0) {
		return lower;
	}
	return "en-US";
}

} // namespace Sph
