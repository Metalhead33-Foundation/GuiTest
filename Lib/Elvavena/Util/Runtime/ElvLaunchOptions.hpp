#ifndef ELVLAUNCHOPTIONS_HPP
#define ELVLAUNCHOPTIONS_HPP
/**
 * @file ElvLaunchOptions.hpp
 * @brief URL / launch option map layered onto the runtime settings registry.
 *
 * `parseUrlOptions` reads `[path][?key=value&flag...]` and `parseLaunchOptions` reads
 * `-key=value`, `--key=value`, `+key=value` and bare `-flag` arguments; both produce the same
 * lower-cased key/value map (last value wins, `flag` means boolean true). Keys and values are
 * URL-decoded/formatted by the helpers below, `formatLaunchOptions` is the canonical text form
 * and `applyLaunchOptions` feeds every declared matching key through `RuntimeSettings`.
 */
#include <Elvavena/Util/Runtime/ElvSettings.hpp>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Elv {
namespace Util {

/** @brief Path plus an ordered key/value option map; later entries win. */
struct LaunchOptions {
	std::string path;                                          ///< URL path or map name.
	std::vector<std::pair<std::string, SettingValue>> entries; ///< Options in parse order.

	/// @brief True when @p key is present (case-insensitive).
	[[nodiscard]] bool has(std::string_view key) const noexcept;
	/// @brief Last value of @p key, or null.
	[[nodiscard]] std::optional<SettingValue> get(std::string_view key) const;
	/// @brief Typed read with fallback when missing or of another type.
	[[nodiscard]] bool getBool(std::string_view key, bool fallback = false) const noexcept;
	/// @brief Typed read with fallback when missing or of another type.
	[[nodiscard]] std::int64_t getInt(std::string_view key, std::int64_t fallback = 0) const noexcept;
	/// @brief Typed read with fallback when missing or of another type.
	[[nodiscard]] double getFloat(std::string_view key, double fallback = 0.0) const noexcept;
	/// @brief Typed read with fallback when missing or of another type.
	[[nodiscard]] std::string getString(std::string_view key, std::string fallback = {}) const;
	/// @brief Sorted distinct keys.
	[[nodiscard]] std::vector<std::string> keys() const;
	/// @brief Sets (replacing) @p key to @p value; the key is lower-cased.
	void set(std::string key, SettingValue value);
};

/// @brief Decodes `%XX` escapes and `+` as space.
[[nodiscard]] MH_UTIL_API std::string urlDecode(std::string_view text);
/// @brief Percent-encodes everything except RFC 3986 unreserved characters.
[[nodiscard]] MH_UTIL_API std::string urlEncode(std::string_view text);
/// @brief Parses `[path][?key=value&...]`.
[[nodiscard]] MH_UTIL_API LaunchOptions parseUrlOptions(std::string_view url);
/// @brief Parses `-key=value`, `--key=value`, `+key=value`, `-flag` and one bare path argument.
[[nodiscard]] MH_UTIL_API LaunchOptions parseLaunchOptions(std::span<const std::string_view> arguments);
/// @brief Canonical text form: path followed by sorted, percent-encoded `key=value` pairs.
[[nodiscard]] MH_UTIL_API std::string formatLaunchOptions(const LaunchOptions& options);
/// @brief Applies declared keys through `RuntimeSettings::setFromString`; returns applied count.
[[nodiscard]] MH_UTIL_API std::size_t applyLaunchOptions(const LaunchOptions& options,
		RuntimeSettings& settings);

} // namespace Util
} // namespace Elv
#endif // ELVLAUNCHOPTIONS_HPP
