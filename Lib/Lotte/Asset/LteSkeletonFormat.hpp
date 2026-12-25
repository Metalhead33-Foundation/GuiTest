#ifndef LTESKELETONFORMAT_HPP
#define LTESKELETONFORMAT_HPP
/**
 * @file LteSkeletonFormat.hpp
 * @brief The `.lskel` record: a master skeleton's names, hierarchy, rest pose and anchors.
 *
 * ```text
 * u32  magic        'LSKL' (0x4C534B4C)
 * u16  major        1
 * u16  minor        0
 * u16  flags        must be 0
 * str  name         the skeleton's identity: skins and clips reference it by this name
 * i32  rootJoint    -1 when there is no single root
 * u32  jointCount
 *   rep jointCount times: str name, i32 parent, f32 restT[3], f32 restR[4] (xyzw), f32 restS[3]
 * u32  anchorCount
 *   rep anchorCount times: str name, i32 joint, f32 position[3], f32 forward[3], f32 up[3]
 * ```
 *
 * Everything is big endian through `Elv::Io::DataStream`; a `str` is the stream's
 * counted-with-null form (`LteRecordFormat.hpp`). `parent` is `-1` for a root and otherwise
 * less than the joint's own index, so a pose composes in one pass. An anchor's `joint` is
 * `-1` for the skeleton's local space. `restR` is `(x, y, z, w)` - glTF's order, which is
 * `glm::quat`'s order here - and `restT` / `restS` are metres and a scale, Y-up right-handed.
 *
 * The record is **frozen at `major = 1, minor = 0`**: fields are appended and `minor` grows,
 * never reordered ([`docs/BINARY_FORMATS.md`](../../../docs/BINARY_FORMATS.md) §6).
 *
 * @section lte_skeleton_format_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | magic/version/status/string framing | `Asset/LteRecordFormat.hpp` | a second record frame |
 * | `(name, position, forward, up)` anchor frame | `Asset::MeshTag` (`LteAnimationMetadata.hpp`) | a second tag shape |
 * | rest pose components | `glm::vec3` / `glm::quat`, the types `Asset::GltfNode` carries | a second transform record |
 * | joint names as the interface | `GltfSkin::joints`, `GltfNode::name` (`Plugins/Gltf/LteGltfIO.hpp`) | a name-to-index map inside the record |
 */
#include <Lotte/Asset/LteRecordFormat.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Lotte {
namespace Asset {

/// @brief Magic number of a `.lskel` file: the bytes `LSKL`.
inline constexpr std::uint32_t SkeletonFileMagic = 0x4C534B4Cu;
/// @brief Major version this build writes and the only one it reads.
inline constexpr std::uint16_t SkeletonFileMajor = 1;
/// @brief Minor version this build writes; a newer one is read as far as this reader goes.
inline constexpr std::uint16_t SkeletonFileMinor = 0;
/// @brief Most joints one record may list.
inline constexpr std::uint32_t SkeletonJointLimit = 65535u;
/// @brief Most anchors one record may list.
inline constexpr std::uint32_t SkeletonAnchorLimit = 65535u;

/// @brief One joint: its name, its parent and its rest-pose local transform.
struct SkeletonJoint {
	/// @brief Joint name; the identity skins and clips use, unique in the record.
	std::string name;
	/// @brief Parent joint index, or `-1` for a root; always less than the joint's own index.
	std::int32_t parent = -1;
	/// @brief Rest-pose local translation, in metres.
	glm::vec3 restTranslation { 0.0f };
	/// @brief Rest-pose local rotation, `(x, y, z, w)`.
	glm::quat restRotation { 1.0f, 0.0f, 0.0f, 0.0f };
	/// @brief Rest-pose local scale.
	glm::vec3 restScale { 1.0f };
};

/// @brief One named frame: `MeshTag`'s shape, on a joint or on the skeleton itself.
struct SkeletonAnchor {
	/// @brief Anchor name; unique in the record.
	std::string name;
	/// @brief Joint the frame hangs on, or `-1` for the skeleton's local space.
	std::int32_t joint = -1;
	/// @brief Local-space position.
	glm::vec3 position { 0.0f };
	/// @brief Local-space forward axis.
	glm::vec3 forward { 0.0f, 0.0f, 1.0f };
	/// @brief Local-space up axis.
	glm::vec3 up { 0.0f, 1.0f, 0.0f };
};

/// @brief A master skeleton: the shared naming hierarchy a skin or a clip refers to.
struct SkeletonRecord {
	/// @brief Skeleton identity; referenced by a skin's `skeleton` field.
	std::string name;
	/// @brief The root joint, or `-1` when the skeleton has several roots or none.
	std::int32_t rootJoint = -1;
	/// @brief Joints in topological order; a parent precedes its children.
	std::vector<SkeletonJoint> joints;
	/// @brief Named attachment frames.
	std::vector<SkeletonAnchor> anchors;

	/**
	 * @brief Resolves a joint name to its index.
	 * @param jointName Name to look up.
	 * @return The index, or `-1` when no joint has that name.
	 */
	[[nodiscard]] std::int32_t findJoint(std::string_view jointName) const noexcept;
	/**
	 * @brief Resolves an anchor name.
	 * @param anchorName Name to look up.
	 * @return The anchor, or null when no anchor has that name.
	 */
	[[nodiscard]] const SkeletonAnchor* findAnchor(std::string_view anchorName) const noexcept;
};

/// @brief A read's outcome: the status, a reason, and the record when it succeeded.
struct SkeletonReadResult {
	RecordStatus status = RecordStatus::Ok; ///< How the read ended.
	std::string message;                    ///< Why it failed; empty on success.
	std::optional<SkeletonRecord> record;   ///< The record, when the read succeeded.
	/// @brief True when the record was read.
	[[nodiscard]] bool ok() const noexcept
	{
		return status == RecordStatus::Ok && record.has_value();
	}
};

/**
 * @brief Reads one `.lskel` record.
 * @param device Device positioned at the record.
 * @return The result; on failure @ref SkeletonReadResult::message says why.
 */
[[nodiscard]] MH_LOTTE_API SkeletonReadResult readSkeletonRecord(Elv::Io::Device& device);

/**
 * @brief Writes one `.lskel` record.
 * @param device Device to write to.
 * @param record Record to write; validated before anything is written.
 * @return The outcome; `BadLayout` names the first invalid field.
 */
[[nodiscard]] MH_LOTTE_API RecordWriteResult writeSkeletonRecord(Elv::Io::Device& device,
		const SkeletonRecord& record);

} // namespace Asset
} // namespace Lotte

#endif // LTESKELETONFORMAT_HPP
