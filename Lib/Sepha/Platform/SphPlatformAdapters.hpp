#ifndef SPHPLATFORMADAPTERS_HPP
#define SPHPLATFORMADAPTERS_HPP
/**
 * @file SphPlatformAdapters.hpp
 * @brief Pure OS-adapter helpers: work-area clamping, sysfs power parsing and clipboard path codecs.
 *
 * Backend adapters call these helpers with raw platform readings so the translation logic is
 * unit-tested without a display, D-Bus or native dialog. Nothing here touches a device.
 */
#include <Sepha/Platform/SphClipboard.hpp>
#include <Sepha/Platform/SphPlatformServices.hpp>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Sph {

/// @brief Appends one Unicode code point to @p event as UTF-8, stopping at its byte capacity.
MH_SEPHA_API void appendTextCodePoint(TextEvent& event, char32_t codepoint) noexcept;

/// @brief Clamps @p monitor's work area to its full rectangle; false for a non-positive size.
[[nodiscard]] MH_SEPHA_API bool applyNetWorkArea(MonitorInfo& monitor, int x, int y, int width,
int height) noexcept;

/// @brief Parses Linux `/sys/class/power_supply/*` `KEY=VALUE` text into a @ref PowerStatus.
///
/// Reads `POWER_SUPPLY_STATUS` and `POWER_SUPPLY_CAPACITY`; returns null when capacity is absent.
[[nodiscard]] MH_SEPHA_API std::optional<PowerStatus> parseSysfsPowerStatus(
std::string_view text);

/// @brief Builds an RFC 8089 `file://` URI list (newline-separated, `%20`-encoded paths).
[[nodiscard]] MH_SEPHA_API std::string clipboardUriListFromPaths(
std::span<const std::string> paths);
/// @brief Parses a `text/uri-list` payload into local paths; comments/blank lines are skipped.
[[nodiscard]] MH_SEPHA_API std::vector<std::string> clipboardPathsFromUriList(
std::string_view text);
/// @brief Stores @p paths under both @ref ClipboardFormatUriList and @ref ClipboardFormatFileList.
MH_SEPHA_API void setClipboardPaths(ClipboardPayload& payload, std::span<const std::string> paths);
/// @brief Reads paths from either URI list or file list; empty when neither is present.
[[nodiscard]] MH_SEPHA_API std::vector<std::string> clipboardPaths(
	const ClipboardPayload& payload);

/**
 * @brief Accumulates fractional raw pointer motion into integer deltas without drift.
 *
 * High-DPI and unaccelerated XInput2 raw deltas arrive as floating-point values that can be
 * smaller than one pixel; keeping the fractional remainder ensures slow camera movement never
 * loses sub-pixel motion.
 */
class MH_SEPHA_API RelativePointerAccumulator {
public:
	/** @brief One accumulated relative motion step. */
	struct Delta {
		int dx = 0;       ///< Whole-pixel horizontal delta emitted this step.
		int dy = 0;       ///< Whole-pixel vertical delta emitted this step.
		float rawDx = 0.0f; ///< Sanitized raw horizontal delta.
		float rawDy = 0.0f; ///< Sanitized raw vertical delta.
	};

	/**
	 * @brief Adds one raw motion sample and extracts whole-pixel deltas.
	 * @param rawDx Raw horizontal delta (non-finite values are treated as zero).
	 * @param rawDy Raw vertical delta (non-finite values are treated as zero).
	 * @return Integer deltas and sanitized raw deltas.
	 */
	[[nodiscard]] Delta push(double rawDx, double rawDy) noexcept;

	/** @brief Clears accumulated sub-pixel remainders. */
	void reset() noexcept;

private:
	float remainderX_ = 0.0f;
	float remainderY_ = 0.0f;
};

/**
 * @brief Returns the Xcursor theme name for a @ref PointerCursorShape.
 * @param shape Cursor shape to map.
 * @return Non-null static ASCII cursor name.
 */
[[nodiscard]] MH_SEPHA_API const char* x11CursorThemeName(PointerCursorShape shape) noexcept;

/**
 * @brief Returns the core X11 `cursorfont` glyph id for a @ref PointerCursorShape.
 * @param shape Cursor shape to map.
 * @return Standard `XC_*` glyph constant.
 */
[[nodiscard]] MH_SEPHA_API unsigned x11CursorFontGlyph(PointerCursorShape shape) noexcept;

/**
 * @brief Clamps a custom cursor bitmap's hotspot into `[0, width - 1] x [0, height - 1]`.
 * @param bitmap Cursor bitmap whose hotspot is normalized.
 * @return Clamped hotspot, or `{0, 0}` when @p bitmap is invalid.
 */
[[nodiscard]] MH_SEPHA_API Position clampedCursorHotspot(const CursorBitmap& bitmap) noexcept;

/**
 * @brief Converts straight-alpha `PixelRGBA_U8` pixels into premultiplied `0xAARRGGBB` words.
 * @param bitmap Source cursor bitmap.
 * @return Premultiplied ARGB32 pixels for Xcursor/XRender, or empty when @p bitmap is invalid.
 */
[[nodiscard]] MH_SEPHA_API std::vector<std::uint32_t> premultiplyCursorArgb32(
	const CursorBitmap& bitmap);

/**
 * @brief Computes a video mode refresh rate in millihertz from XRandR timing fields.
 * @param dotClockHz Pixel clock in Hertz.
 * @param hTotal Horizontal total pixels.
 * @param vTotal Vertical total lines.
 * @param interlaced True when the mode is interlaced (doubles effective rate).
 * @param doubleScan True when the mode is double-scanned (halves effective rate).
 * @return Refresh rate in millihertz, or `0` when timing values are invalid.
 */
[[nodiscard]] MH_SEPHA_API std::uint32_t computeRefreshMillihertz(
	std::uint64_t dotClockHz, std::uint32_t hTotal, std::uint32_t vTotal,
	bool interlaced = false, bool doubleScan = false) noexcept;

/**
 * @brief Maps an XKB layout/group display name (such as `"English (US)"` or `"Hungarian"`) to BCP-47.
 * @param groupName XKB group name string.
 * @return Best-effort BCP-47 language tag (defaults to `"en-US"` when empty/unknown).
 */
[[nodiscard]] MH_SEPHA_API std::string bcp47FromXkbGroupName(std::string_view groupName);

} // namespace Sph
#endif // SPHPLATFORMADAPTERS_HPP
