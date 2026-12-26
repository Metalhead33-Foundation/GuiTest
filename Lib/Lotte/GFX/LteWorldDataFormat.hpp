#ifndef LTEWORLDDATAFORMAT_HPP
#define LTEWORLDDATAFORMAT_HPP
/**
 * @file LteWorldDataFormat.hpp
 * @brief Versioned binary codecs and GPU upload helpers for Lotte world payloads.
 *
 * Covers the three CPU world-data structs from `GFX/LteWorldData.hpp` and
 * `Material/LteProbeGrid.hpp` using `Asset::RecordStream`
 * (`Elv::Io::DataStream<Elv::Util::Endian::Big>`):
 *
 * - **`.lprobe` (`'LPRB'`, v1.0):** `Material::IrradianceProbeGrid` (bounds, counts, fallback,
 *   L2 `ShIrradiance` coefficients) + `packProbeGridGpuData` / `uploadProbeGridBuffer` matching
 *   `ProbeUpdatePass` and `ForwardPass::setProbeBuffer` (`ShProbeFloat4s` float4s per probe).
 * - **`.lfog` (`'LFOG'`, v1.0):** `FogVolumeScene` (ambient term + `FogVolume` array) +
 *   `packFroxelVolumeGpuData` / `uploadFroxelVolumeTexture` / `bakeAndUploadFogVolume`.
 * - **`.lsky` (`'LSKY'`, v1.0):** `SkyShellRecord` (`SkyShell` parameters, optional cubemap asset
 *   paths and optional embedded HDR `Material::CubemapImage` payloads) +
 *   `packCubemapGpuData` / `uploadCubemapTextureArray` (6-layer `Texture2DArray`).
 *
 * Frozen at `major = 1, minor = 0`: new fields are appended and `minor` grows.
 *
 * @section lte_world_data_format_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | header/version/string/count framing | `Asset/LteRecordFormat.hpp` (`Elv::Io::DataStream<Big>`) | a second binary codec |
 * | probe storage and SH basis | `Material::IrradianceProbeGrid`, `Material::ShProbeFloat4s` | a second probe layout |
 * | fog scene and baking | `FogVolumeScene`, `FroxelVolume`, `bakeFogVolume` (`GFX/LteWorldData.hpp`) | a second fog baker |
 * | sky shells and cubemap order | `SkyShell`, `Material::CubemapImage` (`+X,-X,+Y,-Y,+Z,-Z`) | a second cubemap convention |
 * | GPU buffer/texture recording | `ResourceFactory` (`GFX/LteResourceFactory.hpp`) | a second upload path |
 */
#include <Lotte/Asset/LteRecordFormat.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/GFX/LteWorldData.hpp>
#include <Lotte/Material/LteEnvironment.hpp>
#include <Lotte/Material/LteProbeGrid.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace Lotte {
namespace Gfx {

/// @brief Magic number of a `.lprobe` file: the bytes `LPRB`.
inline constexpr std::uint32_t ProbeGridFileMagic = 0x4C505242u;
/// @brief Major version of `.lprobe`.
inline constexpr std::uint16_t ProbeGridFileMajor = 1;
/// @brief Minor version of `.lprobe`.
inline constexpr std::uint16_t ProbeGridFileMinor = 0;
/// @brief Maximum probes permitted in one `.lprobe` file.
inline constexpr std::uint32_t ProbeGridMaxProbes = 1u << 20;

/// @brief Magic number of a `.lfog` file: the bytes `LFOG`.
inline constexpr std::uint32_t FogSceneFileMagic = 0x4C464F47u;
/// @brief Major version of `.lfog`.
inline constexpr std::uint16_t FogSceneFileMajor = 1;
/// @brief Minor version of `.lfog`.
inline constexpr std::uint16_t FogSceneFileMinor = 0;
/// @brief Maximum fog volume boxes permitted in one `.lfog` file.
inline constexpr std::uint32_t FogSceneMaxVolumes = 65536u;

/// @brief Magic number of a `.lsky` file: the bytes `LSKY`.
inline constexpr std::uint32_t SkyShellFileMagic = 0x4C534B59u;
/// @brief Major version of `.lsky`.
inline constexpr std::uint16_t SkyShellFileMajor = 1;
/// @brief Minor version of `.lsky`.
inline constexpr std::uint16_t SkyShellFileMinor = 0;
/// @brief Maximum cubemap face edge length permitted in one `.lsky` file.
inline constexpr std::uint32_t SkyShellMaxCubemapSize = 4096u;

/// @brief Outcome of reading one `.lprobe` record.
struct ProbeGridReadResult {
	Asset::RecordStatus status = Asset::RecordStatus::Ok; ///< How the read ended.
	std::string message;                                  ///< Failure reason; empty on success.
	std::optional<Material::IrradianceProbeGrid> grid;    ///< Loaded grid on success.

	/// @brief True when the read succeeded.
	[[nodiscard]] bool ok() const noexcept
	{
		return status == Asset::RecordStatus::Ok && grid.has_value();
	}
};

/// @brief Outcome of reading one `.lfog` record.
struct FogSceneReadResult {
	Asset::RecordStatus status = Asset::RecordStatus::Ok; ///< How the read ended.
	std::string message;                                  ///< Failure reason; empty on success.
	std::optional<FogVolumeScene> scene;                  ///< Loaded fog scene on success.

	/// @brief True when the read succeeded.
	[[nodiscard]] bool ok() const noexcept
	{
		return status == Asset::RecordStatus::Ok && scene.has_value();
	}
};

/// @brief Serializable sky-shell asset combining @ref SkyShell with cubemap refs or payloads.
struct SkyShellRecord {
	/// @brief Shell geometry and scrolling cloud parameters.
	SkyShell shell {};
	/// @brief Optional asset path to the outer sky cubemap.
	std::string skyCubemap;
	/// @brief Optional asset path to the cloud cubemap.
	std::string cloudCubemap;
	/// @brief Optional embedded HDR outer sky cubemap (`+X,-X,+Y,-Y,+Z,-Z`).
	std::optional<Material::CubemapImage> embeddedSky;
	/// @brief Optional embedded HDR cloud cubemap (`+X,-X,+Y,-Y,+Z,-Z`).
	std::optional<Material::CubemapImage> embeddedClouds;
};

/// @brief Outcome of reading one `.lsky` record.
struct SkyShellReadResult {
	Asset::RecordStatus status = Asset::RecordStatus::Ok; ///< How the read ended.
	std::string message;                                  ///< Failure reason; empty on success.
	std::optional<SkyShellRecord> record;                 ///< Loaded record on success.

	/// @brief True when the read succeeded.
	[[nodiscard]] bool ok() const noexcept
	{
		return status == Asset::RecordStatus::Ok && record.has_value();
	}
};

/// @name `.lprobe` (`IrradianceProbeGrid`) codec and GPU upload
///@{
/** @brief Validates and writes @p grid to @p device in `.lprobe` v1.0 format. */
[[nodiscard]] MH_LOTTE_API Asset::RecordWriteResult writeProbeGrid(
		Elv::Io::Device& device, const Material::IrradianceProbeGrid& grid);
/** @brief Reads and validates one `.lprobe` v1.0 record from @p device. */
[[nodiscard]] MH_LOTTE_API ProbeGridReadResult readProbeGrid(Elv::Io::Device& device);
/**
 * @brief Packs @p grid into the GPU SSBO layout (`probeCount * ShProbeFloat4s` `float4`s).
 *
 * Matches `ProbeUpdatePass` and `ForwardPass::setProbeBuffer` (`rgb` = SH coefficient, `w = 0`).
 */
[[nodiscard]] MH_LOTTE_API std::vector<glm::fvec4> packProbeGridGpuData(
		const Material::IrradianceProbeGrid& grid);
/**
 * @brief Creates a `BUFFER_USAGE_STORAGE` buffer containing @p grid's packed L2 SH probes.
 * @throws std::invalid_argument When @p grid is invalid or exceeds @p maxProbes.
 */
[[nodiscard]] MH_LOTTE_API Buffer uploadProbeGridBuffer(ResourceFactory& factory,
		const Material::IrradianceProbeGrid& grid, std::uint32_t maxProbes = 1024u);
///@}

/// @name `.lfog` (`FogVolumeScene`) codec and GPU upload
///@{
/** @brief Validates and writes @p scene to @p device in `.lfog` v1.0 format. */
[[nodiscard]] MH_LOTTE_API Asset::RecordWriteResult writeFogVolumeScene(
		Elv::Io::Device& device, const FogVolumeScene& scene);
/** @brief Reads and validates one `.lfog` v1.0 record from @p device. */
[[nodiscard]] MH_LOTTE_API FogSceneReadResult readFogVolumeScene(Elv::Io::Device& device);
/**
 * @brief Packs a CPU @ref FroxelVolume into `RGBA32F` voxel order (`rgb` = inscatter, `a` = T).
 */
[[nodiscard]] MH_LOTTE_API std::vector<glm::fvec4> packFroxelVolumeGpuData(
		const FroxelVolume& volume);
/**
 * @brief Uploads @p volume to a `RGBA32F` 3D texture, retaining the packed buffer until submit.
 * @throws std::invalid_argument When @p volume is empty or inconsistent.
 */
[[nodiscard]] MH_LOTTE_API Texture uploadFroxelVolumeTexture(ResourceFactory& factory,
		const FroxelVolume& volume, std::uint32_t usage = Kld::IMAGE_USAGE_SAMPLED);
/**
 * @brief Bakes @p scene over `[minimum, maximum]` with @p counts and uploads the 3D texture.
 * @throws std::invalid_argument When @p counts contains zero or baking yields an empty volume.
 */
[[nodiscard]] MH_LOTTE_API Texture bakeAndUploadFogVolume(ResourceFactory& factory,
		const FogVolumeScene& scene, const glm::vec3& minimum, const glm::vec3& maximum,
		glm::uvec3 counts, std::uint32_t usage = Kld::IMAGE_USAGE_SAMPLED);
///@}

/// @name `.lsky` (`SkyShellRecord`) codec and GPU upload
///@{
/** @brief Validates and writes @p record to @p device in `.lsky` v1.0 format. */
[[nodiscard]] MH_LOTTE_API Asset::RecordWriteResult writeSkyShell(
		Elv::Io::Device& device, const SkyShellRecord& record);
/** @brief Reads and validates one `.lsky` v1.0 record from @p device. */
[[nodiscard]] MH_LOTTE_API SkyShellReadResult readSkyShell(Elv::Io::Device& device);
/**
 * @brief Packs a six-face @ref Material::CubemapImage into `RGBA32F` array-layer order.
 *
 * Layer order matches `Material::CubemapImage`: `+X, -X, +Y, -Y, +Z, -Z`.
 */
[[nodiscard]] MH_LOTTE_API std::vector<glm::fvec4> packCubemapGpuData(
		const Material::CubemapImage& cube);
/**
 * @brief Uploads @p cube as a six-layer `RGBA32F` `Texture2DArray`, retaining data until submit.
 * @throws std::invalid_argument When @p cube is invalid or exceeds 16-bit texture extents.
 */
[[nodiscard]] MH_LOTTE_API Texture uploadCubemapTextureArray(ResourceFactory& factory,
		const Material::CubemapImage& cube, std::uint32_t usage = Kld::IMAGE_USAGE_SAMPLED);
///@}

} // namespace Gfx
} // namespace Lotte

#endif // LTEWORLDDATAFORMAT_HPP
