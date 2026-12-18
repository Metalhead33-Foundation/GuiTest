#ifndef SPHPLATFORMADAPTERS_HPP
#define SPHPLATFORMADAPTERS_HPP
/**
 * @file SphPlatformAdapters.hpp
 * @brief Pure OS-adapter helpers: work-area clamping, sysfs power parsing and clipboard path codecs.
 *
 * Backend adapters call these helpers with raw platform readings so the translation logic is
 * unit-tested without a display, D-Bus or native dialog. Nothing here touches a device.
 *
 * @section sph_platform_adapters_reuse Layering exception
 *
 * Sepha links only Kaldi (`Project.pro`), so it cannot include Elvavena's `ElvStringUtil` or
 * Euphemy's `Euph::Io::File` and virtual-memory wrappers. The local `trim` in
 * `SphPlatformAdapters.cpp`, the sysfs `std::ifstream` in `SphLinuxPlatformServices.cpp` and
 * the Wayland keymap `mmap` in `SphWaylandWindow.cpp` are the `docs/REUSE.md` §3.2 layering
 * exception: if Sepha ever gains those dependencies, replace them with the shared owner.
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

} // namespace Sph
#endif // SPHPLATFORMADAPTERS_HPP
