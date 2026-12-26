#ifndef EUPHPACKAGEVARIANT_HPP
#define EUPHPACKAGEVARIANT_HPP
/**
 * @file EuphPackageVariant.hpp
 * @brief Platform- and texture-target-aware `.epak` archive and entry resolution.
 *
 * Reuses the existing `Elv::Io::ArchiveField` manifest inside `.epak` containers
 * ([`EuphPackageArchive.hpp`](EuphPackageArchive.hpp)) so one cooked asset pipeline can ship
 * desktop (`BC`) and mobile/GLES (`ETC2`/`ASTC`) packages or per-profile variants without
 * changing the `.epak` wire format.
 *
 * @section euph_package_variant_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | container index and entry devices | `PackageArchiveReader`, `PackageArchiveEntry` | a second package format |
 * | variant metadata tags | `Elv::Io::ArchiveField` manifest fields | a new header/footer struct |
 * | ASCII folding/comparison | `Elv::Util::asciiLower` (`ElvStringUtil.hpp`) | a local case helper |
 */
#include <Euphemy/Config/EuphLib.hpp>
#include <Euphemy/Io/EuphPackageArchive.hpp>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Euph {
namespace Io {

/// @brief Manifest tag naming the target platform (for example `"linux"`, `"windows"`, `"android"`).
inline constexpr std::string_view PackageVariantPlatformTag = "variant.platform";
/// @brief Manifest tag naming the target graphics API (for example `"vulkan"`, `"opengl"`, `"gles"`).
inline constexpr std::string_view PackageVariantApiTag = "variant.api";
/// @brief Manifest tag naming the compressed texture family (`"bc"`, `"etc2"`, `"astc"`, `"uncompressed"`).
inline constexpr std::string_view PackageVariantTextureTag = "variant.texture";
/// @brief Manifest tag naming the optional quality tier (for example `"high"`, `"low"`).
inline constexpr std::string_view PackageVariantQualityTag = "variant.quality";
/// @brief Manifest tag holding an optional signed integer tie-break priority.
inline constexpr std::string_view PackageVariantPriorityTag = "variant.priority";

/** @brief Compressed texture family targeted by a package variant or runtime device. */
enum class TextureTargetProfile : std::uint8_t {
	Uncompressed = 0, ///< Uncompressed / generic fallback textures.
	BC,               ///< Desktop BC1-BC7 (S3TC/BPTC).
	ETC2,             ///< OpenGL ES 3.x / mobile ETC2/EAC.
	ASTC              ///< Mobile / Apple ASTC LDR.
};

/// @brief Canonical lower-case name for @p profile (`"uncompressed"`, `"bc"`, `"etc2"`, `"astc"`).
[[nodiscard]] MH_EUPH_API std::string_view textureTargetProfileName(
		TextureTargetProfile profile) noexcept;

/// @brief Parses a texture target profile name (ASCII case-insensitive).
[[nodiscard]] MH_EUPH_API std::optional<TextureTargetProfile> parseTextureTargetProfile(
		std::string_view text) noexcept;

/** @brief Runtime device profile used when selecting variant `.epak` archives and entries. */
struct PackageVariantProfile {
	/// @brief Target OS/platform name; empty means wildcard.
	std::string platform;
	/// @brief Target graphics API name; empty means wildcard.
	std::string graphicsApi;
	/// @brief Supported texture families in preference order (most preferred first).
	std::vector<TextureTargetProfile> supportedTextures;
	/// @brief Optional quality tier name; empty means wildcard.
	std::string qualityTier;
};

/** @brief Variant metadata extracted from an `.epak` manifest's tagged fields. */
struct PackageVariantDescriptor {
	/// @brief Declared platform tag, or empty if universal.
	std::string platform;
	/// @brief Declared graphics API tag, or empty if universal.
	std::string graphicsApi;
	/// @brief Declared texture family, if present and recognized.
	std::optional<TextureTargetProfile> textureProfile;
	/// @brief Declared quality tier tag, or empty if unspecified.
	std::string qualityTier;
	/// @brief Optional priority tie-breaker (higher wins).
	std::int32_t priority = 0;
};

/** @brief Extracts variant metadata from @p archive's `ElvVersionedArchive` manifest fields. */
[[nodiscard]] MH_EUPH_API PackageVariantDescriptor describePackageVariant(
		const PackageArchiveReader& archive);

/** @brief Compatible archive paired with its computed selection score. */
struct ResolvedPackageArchive {
	std::string id;                         ///< Caller-assigned archive id.
	const PackageArchiveReader* archive = nullptr; ///< Non-owning pointer to the reader.
	PackageVariantDescriptor descriptor {}; ///< Extracted variant metadata.
	int score = 0;                          ///< Selection score (higher is more preferred).
};

/** @brief Matched archive entry and resolved path inside that archive. */
struct ResolvedPackageEntry {
	std::string archiveId;                          ///< Winning archive id.
	const PackageArchiveReader* archive = nullptr;  ///< Non-owning pointer to the archive.
	const PackageArchiveEntry* entry = nullptr;     ///< Winning TOC entry.
	std::string resolvedPath;                       ///< Concrete path inside @ref archive.
	std::optional<TextureTargetProfile> textureProfile; ///< Winning texture profile, if any.
};

/**
 * @brief Resolves logical asset paths across mounted `.epak` archives using a device variant profile.
 *
 * Supports both multi-archive packs (separate `desktop-bc.epak`, `mobile-astc.epak` overlays
 * tagged via `variant.*` manifest fields) and single-archive variant subpaths
 * (`variants/<profile>/<path>`, `<stem>.<profile><ext>`, and profile-native extensions).
 */
class MH_EUPH_API PackageVariantResolver {
public:
	/** @brief Registers or replaces a borrowed archive reader under @p id. */
	void addArchive(std::string id, const PackageArchiveReader* archive);
	/** @brief Removes the archive registered under @p id; returns false if absent. */
	bool removeArchive(std::string_view id);
	/** @brief Clears all registered archives. */
	void clear() noexcept;
	/** @brief Number of registered archives. */
	[[nodiscard]] std::size_t archiveCount() const noexcept { return archives_.size(); }

	/**
	 * @brief Computes deterministic candidate paths for @p logicalPath ordered by preference.
	 *
	 * Always ends with @p logicalPath itself as the final fallback.
	 */
	[[nodiscard]] static std::vector<std::string> candidatePaths(std::string_view logicalPath,
			const PackageVariantProfile& profile);

	/**
	 * @brief Returns compatible archives sorted from most preferred to least preferred.
	 */
	[[nodiscard]] std::vector<ResolvedPackageArchive> selectArchives(
			const PackageVariantProfile& profile) const;

	/**
	 * @brief Finds the best matching entry for @p logicalPath under @p profile.
	 */
	[[nodiscard]] std::optional<ResolvedPackageEntry> resolveEntry(std::string_view logicalPath,
			const PackageVariantProfile& profile) const;

	/**
	 * @brief Opens a read-only `Elv::Io::Device` for the best matching variant entry.
	 * @param logicalPath Logical asset path requested by the caller.
	 * @param profile Target platform/API/texture profile.
	 * @param out Receives the opened entry device on success.
	 * @param resolvedPath Optional sink receiving the concrete path inside the winning archive.
	 * @param message Optional diagnostic reason sink.
	 * @return `PackageArchiveStatus::Ok` on success, or `BadLayout` when no archive matches.
	 */
	[[nodiscard]] PackageArchiveStatus openEntryDevice(std::string_view logicalPath,
			const PackageVariantProfile& profile, std::unique_ptr<Elv::Io::Device>& out,
			std::string* resolvedPath = nullptr, std::string* message = nullptr) const;

private:
	struct Entry {
		std::string id;
		const PackageArchiveReader* archive = nullptr;
		PackageVariantDescriptor descriptor {};
		std::size_t order = 0;
	};
	std::vector<Entry> archives_;
	std::size_t nextOrder_ = 0;
};

} // namespace Io
} // namespace Euph

#endif // EUPHPACKAGEVARIANT_HPP
