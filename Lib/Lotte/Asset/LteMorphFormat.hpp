#ifndef LTEMORPHFORMAT_HPP
#define LTEMORPHFORMAT_HPP
/**
 * @file LteMorphFormat.hpp
 * @brief The `.lmorph` record: one primitive's morph targets - dense, named, with their range.
 *
 * ```text
 * u32  magic        'LMRF' (0x4C4D5246)
 * u16  major        1
 * u16  minor        0
 * u16  flags        must be 0
 * str  name         record identity (the converter names it <mesh>#<primitive>)
 * str  meshName     the .lmesh record whose vertex order the deltas index
 * u32  baseVertexCount
 * u32  baseHash     FNV-1a over the base positions (morphBaseHash); 0 = not checked
 * u32  targetCount
 *   rep targetCount times: str name, f32 defaultWeight, f32 minWeight, f32 maxWeight,
 *                          u8 channels     (1 position, 2 normal, 4 tangent; else BadLayout)
 * rep targetCount times, per set channel in the order position, normal, tangent:
 *        f32 delta[baseVertexCount * 3]
 * ```
 *
 * One record per primitive, deltas dense: `baseVertexCount` deltas per set channel, the shape
 * `Gfx::MorphTarget` already has and `Gfx::UploadedMorphTargets` uploads
 * (`(target * vertexCount + vertex) * 3` texels). A channel the target does not move is a clear
 * bit in `channels`. The record *is* a `Gfx::MorphTargetSet` - vertex count, targets in weight
 * order, default weights - plus two names and the base hash, so a reader hands the consumer its
 * own type.
 *
 * The weight range is per target (`MorphTarget::minWeight` / `maxWeight`): glTF puts no range on
 * a weight and a negative corrective shape is legitimate, so the record and
 * `Gfx::MorphTargetSet::setWeight` say the same thing instead of clamping to `[0, 1]`.
 *
 * Frozen at `major = 1, minor = 0`: fields are appended and `minor` grows.
 *
 * @section lte_morph_format_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the morph model | `Gfx::MorphTarget`, `Gfx::MorphTargetSet` | a second delta or weight model |
 * | the dense delta order | `Asset::buildMorphTargetSet`, `Gfx::UploadedMorphTargets` | a sparse index and its expansion rule |
 * | magic/version/status/string framing | `Asset/LteRecordFormat.hpp` | a second record frame |
 */
#include <Lotte/Asset/LteRecordFormat.hpp>
#include <Lotte/GFX/LteMeshData.hpp>
#include <Lotte/GFX/LteMorphTarget.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace Lotte {
namespace Asset {

/// @brief Magic number of a `.lmorph` file: the bytes `LMRF`.
inline constexpr std::uint32_t MorphFileMagic = 0x4C4D5246u;
/// @brief Major version this build writes and the only one it reads.
inline constexpr std::uint16_t MorphFileMajor = 1;
/// @brief Minor version this build writes; a newer one is read as far as this reader goes.
inline constexpr std::uint16_t MorphFileMinor = 0;
/// @brief `channels` bit: the target moves positions.
inline constexpr std::uint8_t MorphChannelPosition = 1u;
/// @brief `channels` bit: the target tilts normals.
inline constexpr std::uint8_t MorphChannelNormal = 2u;
/// @brief `channels` bit: the target changes tangents.
inline constexpr std::uint8_t MorphChannelTangent = 4u;
/// @brief Most targets one record may list.
inline constexpr std::uint32_t MorphTargetLimit = 4096u;
/// @brief Most base vertices one record may describe.
inline constexpr std::uint32_t MorphVertexLimit = 1u << 20;

/**
 * @brief FNV-1a 32 over a base vertex list's positions.
 * @param positions Base positions in vertex order.
 * @return Each coordinate as big-endian IEEE-754 f32 bits, x, y, z per vertex, folded into an
 *         FNV-1a 32 hash.
 *
 * The hash lets a reader detect a re-cooked mesh whose vertex order moved under the deltas
 * ([`docs/ASSET_PIPELINE.md`](../../../docs/ASSET_PIPELINE.md) §2.3.6); it is over the positions
 * rather than the vertex bytes, so the vertex format cannot change it.
 */
[[nodiscard]] MH_LOTTE_API std::uint32_t morphBaseHash(std::span<const glm::vec3> positions) noexcept;

/**
 * @brief The base hash of a built mesh's POSITION channel.
 * @param mesh Mesh whose positions are hashed, in vertex order.
 * @return @ref morphBaseHash of the positions; a mesh without positions hashes as zeros.
 */
[[nodiscard]] MH_LOTTE_API std::uint32_t morphBaseHash(const Gfx::MeshData& mesh) noexcept;

/// @brief A morph record: the set itself plus its identity and the mesh it belongs to.
struct MorphRecord {
	/// @brief Record identity, unique among the morphs of one asset.
	std::string name;
	/// @brief The `.lmesh` record name the deltas index.
	std::string meshName;
	/// @brief @ref morphBaseHash of the base positions, or 0 for "not checked".
	std::uint32_t baseHash = 0;
	/// @brief The targets (with names and ranges) and the default weights.
	Gfx::MorphTargetSet set;
};

/// @brief A read's outcome: the status, a reason, and the record when it succeeded.
struct MorphReadResult {
	RecordStatus status = RecordStatus::Ok; ///< How the read ended.
	std::string message;                    ///< Why it failed; empty on success.
	std::optional<MorphRecord> record;      ///< The record, when the read succeeded.
	/// @brief True when the record was read.
	[[nodiscard]] bool ok() const noexcept
	{
		return status == RecordStatus::Ok && record.has_value();
	}
};

/**
 * @brief Reads one `.lmorph` record.
 * @param device Device positioned at the record.
 * @return The result; on failure @ref MorphReadResult::message says why.
 */
[[nodiscard]] MH_LOTTE_API MorphReadResult readMorphRecord(Elv::Io::Device& device);

/**
 * @brief Writes one `.lmorph` record.
 * @param device Device to write to.
 * @param record Record to write; validated before anything is written.
 * @return The outcome; `BadLayout` names the first invalid field.
 */
[[nodiscard]] MH_LOTTE_API RecordWriteResult writeMorphRecord(Elv::Io::Device& device,
		const MorphRecord& record);

} // namespace Asset
} // namespace Lotte

#endif // LTEMORPHFORMAT_HPP
