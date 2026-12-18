#ifndef ELVPACKAGEMANIFEST_HPP
#define ELVPACKAGEMANIFEST_HPP
/**
 * @file ElvPackageManifest.hpp
 * @brief Package manifest metadata stored inside a `VersionedArchive`.
 *
 * A manifest records the package name and semantic version plus zero or more dependencies with
 * minimum and optional maximum versions. It is written as ordinary archive fields under the
 * `MANI` and `DEP ` tags, so a package stays one self-describing archive.
 */
#include <Elvavena/Io/ElvVersionedArchive.hpp>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Elv {
namespace Io {

/// @brief Four-byte field tag helper for `'MANI'`-style tags.
[[nodiscard]] constexpr std::uint32_t archiveTag(char a, char b, char c, char d) noexcept
{
	return (std::uint32_t(static_cast<unsigned char>(a)) << 24)
		| (std::uint32_t(static_cast<unsigned char>(b)) << 16)
		| (std::uint32_t(static_cast<unsigned char>(c)) << 8)
		| std::uint32_t(static_cast<unsigned char>(d));
}

/// @brief Manifest field tag.
inline constexpr std::uint32_t PackageManifestTag = archiveTag('M', 'A', 'N', 'I');
/// @brief Dependency field tag.
inline constexpr std::uint32_t PackageDependencyTag = archiveTag('D', 'E', 'P', ' ');

/** @brief Semantic package version `major.minor.patch`. */
struct PackageVersion {
	std::uint16_t major = 1; ///< Major version.
	std::uint16_t minor = 0; ///< Minor version.
	std::uint16_t patch = 0; ///< Patch version.
	/// @brief `major.minor.patch`.
	[[nodiscard]] std::string toString() const;
	/// @brief True when every field equals.
	bool operator==(const PackageVersion&) const noexcept = default;
};

/// @brief One dependency with an inclusive version range.
struct PackageDependency {
	std::string name;                ///< Package name.
	PackageVersion minimum;          ///< Lowest accepted version (inclusive).
	PackageVersion maximum;          ///< Highest accepted version; ignored unless `hasMaximum`.
	bool hasMaximum = false;         ///< Whether `maximum` bounds the range.
};

/** @brief Package identity, version and dependencies. */
struct PackageManifest {
	std::string name;                        ///< Package name.
	PackageVersion version;                  ///< Package version.
	std::vector<PackageDependency> dependencies; ///< Direct dependencies.
	std::uint32_t flags = 0;                 ///< Package-defined flags.
};

/** @brief Manifest read/write status. */
enum class ManifestStatus : std::uint8_t {
	Ok, InvalidName, InvalidVersion, MissingField, DeviceError, BadArchive
};

/// @brief Stable lower-case name of a manifest status.
[[nodiscard]] MH_UTIL_API std::string_view manifestStatusName(ManifestStatus status) noexcept;
/// @brief Parses `M.m.p`; false on any other shape or a field above 65535.
[[nodiscard]] MH_UTIL_API std::optional<PackageVersion> parsePackageVersion(std::string_view text);
/// @brief True when @p version satisfies @p dependency's inclusive range.
[[nodiscard]] MH_UTIL_API bool versionInRange(const PackageVersion& version,
const PackageDependency& dependency) noexcept;
/// @brief Writes @p manifest fields through @p writer; false on invalid name or duplicate field.
[[nodiscard]] MH_UTIL_API bool writePackageManifest(VersionedArchiveWriter& writer,
const PackageManifest& manifest, ManifestStatus* status = nullptr);
/// @brief Reads a manifest from @p reader; null with @p status set when malformed.
[[nodiscard]] MH_UTIL_API std::optional<PackageManifest> readPackageManifest(
const VersionedArchiveReader& reader, ManifestStatus* status = nullptr);

} // namespace Io
} // namespace Elv
#endif // ELVPACKAGEMANIFEST_HPP
