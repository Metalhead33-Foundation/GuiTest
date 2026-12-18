#ifndef SPHDISPLAYSCALE_HPP
#define SPHDISPLAYSCALE_HPP
/**
 * @file SphDisplayScale.hpp
 * @brief Pure helpers that turn a platform's raw display-scale reading into a factor.
 *
 * The X11 backends are the two that need this: neither has a DPI query in its base protocol,
 * so a desktop tells its clients how large to draw through the X resource manager's `Xft.dpi`
 * resource - a decimal number of dots per inch that the session owner sets to `96 * scale`.
 * Reading it is four lines of Xlib or one XCB property request; the *parsing* is the part worth
 * sharing and testing, because a malformed resource is common enough (a line with a trailing
 * comment, a localized decimal comma, a value from a stale configuration) and a parser that
 * silently produced `0` would turn every window into a zero-scale div-by-zero.
 *
 * The two functions here are header-only and pure, so a test exercises the exact code both
 * backends call without opening a display.
 */
#include <Sepha/SphWindow.hpp>
#include <cstddef>
#include <optional>
#include <string_view>

namespace Sph {

/** @brief Lowest `Xft.dpi` value accepted; below this is a broken reading, not a display. */
inline constexpr float minXftDpi = 48.0f;
/** @brief Highest `Xft.dpi` value accepted. */
inline constexpr float maxXftDpi = 960.0f;

/**
 * @brief Parses one decimal number with optional fraction, and nothing else.
 * @param text Text to parse; leading whitespace is the caller's to skip.
 * @return The value, or `std::nullopt` when @p text is not a plain non-negative decimal.
 */
inline std::optional<float> parseDisplayDecimal(std::string_view text) noexcept
{
	std::size_t index = 0;
	double value = 0.0;
	bool anyDigit = false;
	while (index < text.size() && text[index] >= '0' && text[index] <= '9') {
		value = value * 10.0 + static_cast<double>(text[index] - '0');
		++index;
		anyDigit = true;
	}
	if (index < text.size() && text[index] == '.') {
		++index;
		double fraction = 0.1;
		while (index < text.size() && text[index] >= '0' && text[index] <= '9') {
			value += static_cast<double>(text[index] - '0') * fraction;
			fraction *= 0.1;
			++index;
			anyDigit = true;
		}
	}
	if (!anyDigit) {
		return std::nullopt;
	}
	// Only trailing blanks may follow the number; a comment or a unit is not part of the
	// resource's value and is a reason to distrust it rather than a suffix to ignore.
	while (index < text.size() && (text[index] == ' ' || text[index] == '\t' || text[index] == '\r')) {
		++index;
	}
	if (index != text.size()) {
		return std::nullopt;
	}
	return static_cast<float>(value);
}

/**
 * @brief Reads the `Xft.dpi` resource out of an X resource-manager string.
 * @param resources The root window's `RESOURCE_MANAGER` value, as Xlib or XCB returned it.
 * @return The dots-per-inch value, or `std::nullopt` when no well-formed `Xft.dpi` line exists.
 *
 * The resource-manager format is line oriented, each line `<spec>:<value>` where the spec may
 * start with a binding (`*` or `.`) and may be indented. Only a line whose resource name is
 * exactly `Xft.dpi` is accepted: `Xterm*Xft.dpi` is a different resource and is skipped.
 */
inline std::optional<float> xftDpiFromResourceString(std::string_view resources) noexcept
{
	std::size_t lineStart = 0;
	while (lineStart <= resources.size()) {
		const std::size_t newline = resources.find('\n', lineStart);
		const std::string_view line = resources.substr(lineStart,
			newline == std::string_view::npos ? std::string_view::npos : newline - lineStart);
		std::size_t searchFrom = 0;
		while (searchFrom < line.size()) {
			const std::size_t found = line.find("Xft.dpi", searchFrom);
			if (found == std::string_view::npos) {
				break;
			}
			// The name must be the whole resource spec: only indentation and a leading binding
			// (`*` or `.`) may precede it, so `Xterm*Xft.dpi` is a different resource.
			bool startsName = true;
			for (std::size_t prefix = 0; prefix < found; ++prefix) {
				const char character = line[prefix];
				if (character != ' ' && character != '\t' && character != '*' && character != '.') {
					startsName = false;
					break;
				}
			}
			std::size_t after = found + 7;
			while (after < line.size() && (line[after] == ' ' || line[after] == '\t')) {
				++after;
			}
			if (startsName && after < line.size() && line[after] == ':') {
				std::size_t valueStart = after + 1;
				while (valueStart < line.size()
					&& (line[valueStart] == ' ' || line[valueStart] == '\t')) {
					++valueStart;
				}
				if (const std::optional<float> dpi = parseDisplayDecimal(line.substr(valueStart))) {
					return dpi;
				}
			}
			searchFrom = found + 7;
		}
		if (newline == std::string_view::npos) {
			break;
		}
		lineStart = newline + 1;
	}
	return std::nullopt;
}

/**
 * @brief Turns a raw `Xft.dpi` reading into a normalised window scale.
 * @param dpi Dots per inch, as read from the resource manager.
 * @return `{dpi / 96, 1.0}` clamped into range, or `{1.0, 1.0}` when @p dpi is outside
 *         `[minXftDpi, maxXftDpi]`.
 */
inline WindowScale windowScaleFromXftDpi(float dpi) noexcept
{
	if (!(dpi >= minXftDpi && dpi <= maxXftDpi)) {
		return WindowScale {};
	}
	return normaliseScale(WindowScale { dpi / 96.0f, 1.0f });
}

/**
 * @brief Derives a display scale from one monitor's pixel and physical size.
 *
 * XRandR reports a monitor's extent in pixels and millimetres. Converting the horizontal
 * size to DPI and then to the 96-dpi baseline gives the per-output factor a window moved
 * between monitors should adopt. A missing or nonsensical physical size falls back to the
 * session's `Xft.dpi` scale, and the text multiplier is preserved.
 *
 * @param pixelWidth Monitor width in pixels.
 * @param millimetres Monitor width in millimetres.
 * @param fallback Scale to keep when the measurement is unusable.
 * @return The normalised scale; @p fallback when the measurement is unusable.
 */
inline WindowScale windowScaleFromMonitorSize(int pixelWidth, int millimetres,
					      WindowScale fallback = {}) noexcept
{
	const WindowScale safeFallback = normaliseScale(fallback);
	if (pixelWidth <= 0 || millimetres <= 0) {
		return safeFallback;
	}
	const float dpi = static_cast<float>(pixelWidth) * 25.4f
		/ static_cast<float>(millimetres);
	if (!(dpi >= minXftDpi && dpi <= maxXftDpi)) {
		return safeFallback;
	}
	return normaliseScale(
		WindowScale { windowScaleFromXftDpi(dpi).device, safeFallback.text });
}

}

#endif // SPHDISPLAYSCALE_HPP
