#ifndef LTEMODELFORMAT_HPP
#define LTEMODELFORMAT_HPP
/**
 * @file LteModelFormat.hpp
 * @brief The `.lmodel` record: a transform-free model-binding descriptor.
 *
 * ```text
 * u32  magic           'LMDL' (0x4C4D444C)
 * u16  major           1
 * u16  minor           0
 * u16  flags           must be 0
 * str  name            model identity
 * str  skeleton        optional master skeleton path (`.lskel`)
 * str  skin            optional skin path (`.lskin`)
 * str  morph           optional morph-set path (`.lmorph`)
 * f32  shadowBias      base shadow bias multiplier (`LodChain::shadowBias`)
 * u32  lodCount        1..ModelLodLimit, finest first
 *   rep lodCount times:
 *     str mesh             `.lmesh` asset path
 *     f32 minScreenError   descending threshold into the next coarser LOD
 *     f32 shadowBiasScale  per-LOD shadow bias multiplier (> 0)
 * u32  materialCount   0..ModelMaterialLimit
 *   rep materialCount times:
 *     u32 slot             submesh material slot (unique within the record)
 *     str material         `.lss` material asset path
 *     str materialName     optional material name inside the script
 * u32  clipCount       0..ModelClipLimit
 *   rep clipCount times:
 *     str clip             default `.lanim` clip asset path
 * str  viseme          optional `.lvis` asset path
 * str  visemeMap       optional `.lvmap` asset path
 * ```
 *
 * This descriptor is deliberately **transform-free**: it carries no position, rotation, scale or
 * parent link, so it binds a reusable model's geometry, LODs, materials and rig records without
 * becoming a scene or world format ([`docs/ASSET_PIPELINE.md`](../../../docs/ASSET_PIPELINE.md)
 * §6). Placement belongs to `Scene` nodes owned by the application.
 *
 * Frozen at `major = 1, minor = 0`: new fields are appended and `minor` grows.
 *
 * @section lte_model_format_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | magic/version/status/string framing | `Asset/LteRecordFormat.hpp` (`Elv::Io::DataStream<Big>`) | a second record frame |
 * | LOD thresholds and shadow bias | `Gfx::LodChain`, `Gfx::LodMeshChain` (`GFX/LteLod.hpp`) | a second LOD table |
 * | `.lmesh` reading | `Gfx::readMesh` (`GFX/LteMeshFormat.hpp`) | a second mesh loader |
 */
#include <Lotte/Asset/LteRecordFormat.hpp>
#include <Lotte/GFX/LteLod.hpp>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Lotte {
namespace Asset {

/// @brief Magic number of a `.lmodel` file: the bytes `LMDL`.
inline constexpr std::uint32_t ModelFileMagic = 0x4C4D444Cu;
/// @brief Major version this build writes and the only one it reads.
inline constexpr std::uint16_t ModelFileMajor = 1;
/// @brief Minor version this build writes; a newer one is read as far as this reader goes.
inline constexpr std::uint16_t ModelFileMinor = 0;
/// @brief Maximum number of LOD entries in one `.lmodel` record.
inline constexpr std::uint32_t ModelLodLimit = 32u;
/// @brief Maximum number of submesh material bindings in one `.lmodel` record.
inline constexpr std::uint32_t ModelMaterialLimit = 4096u;
/// @brief Maximum number of default clip references in one `.lmodel` record.
inline constexpr std::uint32_t ModelClipLimit = 4096u;

/// @brief One LOD entry in a @ref ModelRecord, ordered finest first.
struct ModelLodEntry {
	/// @brief `.lmesh` asset path for this level.
	std::string mesh;
	/// @brief Screen-space error threshold separating this level from the next coarser level.
	float minScreenError = 0.0f;
	/// @brief Per-LOD shadow bias multiplier (must be finite and positive).
	float shadowBiasScale = 1.0f;
};

/// @brief Pairs a submesh material slot with a `.lss` material asset reference.
struct ModelMaterialBinding {
	/// @brief Submesh material slot index (`MeshSubmesh::material`).
	std::uint32_t slot = 0;
	/// @brief `.lss` material asset path.
	std::string material;
	/// @brief Optional material name within @ref material.
	std::string materialName;
};

/**
 * @brief Transform-free model-binding descriptor.
 *
 * Pairs LOD `.lmesh` paths, per-slot `.lss` material bindings, optional rig records (`.lskel`,
 * `.lskin`, `.lmorph`), default `.lanim` clips and optional viseme references without storing
 * any world/local transform.
 */
struct MH_LOTTE_API ModelRecord {
	/// @brief Model identity (required, non-empty).
	std::string name;
	/// @brief Optional `.lskel` master skeleton asset path.
	std::string skeleton;
	/// @brief Optional `.lskin` skin asset path.
	std::string skin;
	/// @brief Optional `.lmorph` morph-set asset path.
	std::string morph;
	/// @brief Base shadow bias multiplier (`>= 0`, forwarded to `Gfx::LodChain::shadowBias`).
	float shadowBias = 1.0f;
	/// @brief Ordered LOD entries, finest first (1..@ref ModelLodLimit).
	std::vector<ModelLodEntry> lods;
	/// @brief Submesh material bindings (unique @ref ModelMaterialBinding::slot values).
	std::vector<ModelMaterialBinding> materials;
	/// @brief Optional default `.lanim` clip asset paths.
	std::vector<std::string> defaultClips;
	/// @brief Optional `.lvis` viseme asset path.
	std::string viseme;
	/// @brief Optional `.lvmap` viseme map asset path.
	std::string visemeMap;

	/**
	 * @brief Converts @ref lods and @ref shadowBias into a @ref Lotte::Gfx::LodChain.
	 * @return The LOD chain with `lods[0 .. n-2].minScreenError` as descending thresholds.
	 */
	[[nodiscard]] Lotte::Gfx::LodChain toLodChain() const;

	/**
	 * @brief Finds the material binding for @p slot.
	 * @param slot Submesh material slot index.
	 * @return The matching binding, or `nullptr` when unbound.
	 */
	[[nodiscard]] const ModelMaterialBinding* findMaterialBinding(std::uint32_t slot) const noexcept;
};

/// @brief Outcome of reading one `.lmodel` record.
struct ModelReadResult {
	RecordStatus status = RecordStatus::Ok; ///< How the read ended.
	std::string message;                    ///< Failure reason; empty on success.
	std::optional<ModelRecord> record;      ///< The record when the read succeeded.

	/// @brief True when the record was read and validated.
	[[nodiscard]] bool ok() const noexcept
	{
		return status == RecordStatus::Ok && record.has_value();
	}
};

/**
 * @brief Reads and validates one `.lmodel` record.
 * @param device Device positioned at the start of the record.
 * @return The read outcome; @ref ModelReadResult::message describes any failure.
 */
[[nodiscard]] MH_LOTTE_API ModelReadResult readModelRecord(Elv::Io::Device& device);

/**
 * @brief Validates and writes one `.lmodel` record.
 * @param device Writable device.
 * @param record Record to serialize; validated before any bytes are written.
 * @return The write outcome; `BadLayout` names the first invalid field.
 */
[[nodiscard]] MH_LOTTE_API RecordWriteResult writeModelRecord(Elv::Io::Device& device,
		const ModelRecord& record);

/**
 * @brief Loads every LOD `.lmesh` referenced by @p record into a @ref Lotte::Gfx::LodMeshChain.
 * @param record Validated model descriptor whose `lods` are ordered finest first.
 * @param openDevice Callback that opens an `Elv::Io::Device` for each `lod.mesh` path.
 * @param errorOut Optional output string receiving the first failure message.
 * @return The populated `LodMeshChain`, or `std::nullopt` if any device or mesh read fails.
 */
[[nodiscard]] MH_LOTTE_API std::optional<Lotte::Gfx::LodMeshChain> loadModelLodMeshChain(
		const ModelRecord& record,
		const std::function<std::unique_ptr<Elv::Io::Device>(std::string_view)>& openDevice,
		std::string* errorOut = nullptr);

} // namespace Asset
} // namespace Lotte

#endif // LTEMODELFORMAT_HPP
