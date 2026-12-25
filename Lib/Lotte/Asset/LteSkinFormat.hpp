#ifndef LTESKINFORMAT_HPP
#define LTESKINFORMAT_HPP
/**
 * @file LteSkinFormat.hpp
 * @brief The `.lskin` record: one joint-index space, its inverse bind matrices, its identity.
 *
 * ```text
 * u32  magic        'LSKN' (0x4C534B4E)
 * u16  major        1
 * u16  minor        0
 * u16  flags        must be 0
 * str  name         skin identity: every mesh that indexes this joint order names it
 * str  skeleton     master skeleton name; every joint below resolves in that skeleton
 * u32  jointCount   at most 256: the range of the U8x4 JOINTS_0 channel
 *   rep jointCount times: str masterJointName   (position = the value JOINTS_0 holds)
 * u32  inverseBindCount   0 means every inverse bind matrix is the identity
 *   rep inverseBindCount times: f32 affine[12]  (3x4, row order: row r, column c at r*4+c)
 * ```
 *
 * The joint list is the index space: position `j` is the value a `JOINTS_0` component holds and
 * the row `Gfx::SkinPalette` composes. Names, not master indices, keep a skin valid when the
 * master skeleton grows or is reordered ([`docs/ASSET_PIPELINE.md`](../../../docs/ASSET_PIPELINE.md)
 * §2.3.2). An absent bind array (`inverseBindCount == 0`) is identity for every joint, which is
 * what glTF means by a missing `inverseBindMatrices` accessor and what
 * `Asset::readInverseBindMatrices` produces.
 *
 * Nothing here names a palette: the matrix-or-dual-quaternion and SSBO-or-texture choices are
 * the runtime's (`GFX/LteSkinPalette.hpp`), so neither bumps this record's version.
 *
 * Frozen at `major = 1, minor = 0`: fields are appended and `minor` grows.
 *
 * @section lte_skin_format_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | magic/version/status/string framing | `Asset/LteRecordFormat.hpp` | a second record frame |
 * | the joint index space | `Asset::GltfSkin::joints`, `Gfx::SkinPalette` sizing | a second skin model |
 * | inverse bind matrices | `Asset::readInverseBindMatrices` (`Plugins/Gltf/LteGltfMesh.hpp`) | a second bind-pose reader |
 * | the "absent means identity" rule | `Scene::SceneSkinNode::setInverseBindMatrices` | a second convention |
 */
#include <Lotte/Asset/LteRecordFormat.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Lotte {
namespace Asset {

/// @brief Magic number of a `.lskin` file: the bytes `LSKN`.
inline constexpr std::uint32_t SkinFileMagic = 0x4C534B4Eu;
/// @brief Major version this build writes and the only one it reads.
inline constexpr std::uint16_t SkinFileMajor = 1;
/// @brief Minor version this build writes; a newer one is read as far as this reader goes.
inline constexpr std::uint16_t SkinFileMinor = 0;
/// @brief Most joints one skin may list: the 256 values a `U8x4` joint index can hold.
inline constexpr std::uint32_t SkinJointLimit = 256u;
/// @brief Bytes one inverse bind matrix occupies on the wire: 3x4 affine floats.
inline constexpr std::size_t SkinAffineFloats = 12u;

/**
 * @brief Writes the affine 3x4 rows of @p matrix.
 * @param matrix Column-vector matrix; its translation is column 3.
 * @param affine Receives row `r`, column `c` at `affine[r * 4 + c]`; row 3 is implicit.
 */
MH_LOTTE_API void affineFromMatrix(const glm::mat4& matrix, float affine[SkinAffineFloats]) noexcept;

/**
 * @brief Rebuilds a column-vector matrix from 3x4 affine rows.
 * @param affine Row `r`, column `c` at `affine[r * 4 + c]`.
 * @return The matrix; its last row is `(0, 0, 0, 1)`.
 */
[[nodiscard]] MH_LOTTE_API glm::mat4 matrixFromAffine(const float affine[SkinAffineFloats]) noexcept;

/// @brief A skin: one joint index space, its bind matrices and the skeleton it belongs to.
struct SkinRecord {
	/// @brief Skin identity.
	std::string name;
	/// @brief Master skeleton name (`SkeletonRecord::name`).
	std::string skeleton;
	/// @brief Master joint names; position = the value a `JOINTS_0` component holds.
	std::vector<std::string> joints;
	/// @brief One matrix per joint, or empty when every inverse bind matrix is the identity.
	std::vector<glm::mat4> inverseBindMatrices;

	/**
	 * @brief Resolves a master joint name to its local index.
	 * @param jointName Name to look up.
	 * @return The local index, or `-1` when the skin does not carry that joint.
	 */
	[[nodiscard]] std::int32_t findJoint(std::string_view jointName) const noexcept;
	/**
	 * @brief One joint's inverse bind matrix.
	 * @param joint Local joint index.
	 * @return The matrix, or the identity when the record has none for it.
	 */
	[[nodiscard]] glm::mat4 inverseBind(std::uint32_t joint) const noexcept;
};

/// @brief A read's outcome: the status, a reason, and the record when it succeeded.
struct SkinReadResult {
	RecordStatus status = RecordStatus::Ok; ///< How the read ended.
	std::string message;                    ///< Why it failed; empty on success.
	std::optional<SkinRecord> record;       ///< The record, when the read succeeded.
	/// @brief True when the record was read.
	[[nodiscard]] bool ok() const noexcept
	{
		return status == RecordStatus::Ok && record.has_value();
	}
};

/**
 * @brief Reads one `.lskin` record.
 * @param device Device positioned at the record.
 * @return The result; on failure @ref SkinReadResult::message says why.
 */
[[nodiscard]] MH_LOTTE_API SkinReadResult readSkinRecord(Elv::Io::Device& device);

/**
 * @brief Writes one `.lskin` record.
 * @param device Device to write to.
 * @param record Record to write; validated before anything is written.
 * @return The outcome; `BadLayout` names the first invalid field.
 */
[[nodiscard]] MH_LOTTE_API RecordWriteResult writeSkinRecord(Elv::Io::Device& device,
		const SkinRecord& record);

} // namespace Asset
} // namespace Lotte

#endif // LTESKINFORMAT_HPP
