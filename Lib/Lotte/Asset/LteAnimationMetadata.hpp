#ifndef LTEANIMATIONMETADATA_HPP
#define LTEANIMATIONMETADATA_HPP
/**
 * @file LteAnimationMetadata.hpp
 * @brief Format-neutral animation notify tracks and mesh LOD/tag metadata.
 *
 * Animation notifications are named events at normalised clip times; `advanceAnimationNotifies`
 * turns a previous/current time pair into the events that fired, including loop wrap-around.
 * Mesh metadata carries per-level LOD switch distances and named attachment tags (position and
 * orientation), so gameplay can look up an attachment or pick a LOD without knowing the importer.
 */
#include <Lotte/LotteLib.hpp>
#include <glm/glm.hpp>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace Lotte {
namespace Asset {

/** @brief One animation event at a normalised clip time in `[0, 1]`. */
struct AnimationNotify {
	std::string name;          ///< Event name (footstep, effect, gameplay event).
	float normalisedTime = 0.0f; ///< Clip time in `[0, 1]`.
};

/** @brief Notify track of one animation clip. */
struct AnimationClipMetadata {
	std::string clipName;                    ///< Clip identity.
	float durationSeconds = 0.0f;            ///< Clip length in seconds.
	std::vector<AnimationNotify> notifies;   ///< Events at normalised times.
};

/** @brief One notify reported by @ref advanceAnimationNotifies. */
struct FiredNotify {
	std::string name;      ///< Event name.
	float normalisedTime = 0.0f; ///< Clip time it fired at.
};

/**
 * @brief Reports the notifies crossed between two normalised clip times.
 * @param previousTime Time before the step, in `[0, 1]`.
 * @param currentTime Time after the step, in `[0, 1]`.
 * @param clip Clip metadata.
 * @param loop True when the clip wraps from 1 back to 0.
 * @return Notifies in fired order: non-loop `(previous, current]`; loop wrap `(previous, 1]` then
 *         `[0, current]`; equal times report nothing.
 */
[[nodiscard]] MH_LOTTE_API std::vector<FiredNotify> advanceAnimationNotifies(float previousTime,
float currentTime, const AnimationClipMetadata& clip, bool loop);

/** @brief One mesh LOD level and the view distance up to which it is selected. */
struct MeshLodLevel {
	std::uint32_t level = 0;   ///< Level index (0 = finest).
	std::string meshName;      ///< Mesh asset for this level.
	float maxDistance = 0.0f;  ///< Largest view distance using this level.
};

/** @brief A named attachment point on a mesh. */
struct MeshTag {
	std::string name;          ///< Tag identity.
	glm::vec3 position { 0.0f }; ///< Local-space position.
	glm::vec3 forward { 0.0f, 0.0f, 1.0f }; ///< Local-space forward axis.
	glm::vec3 up { 0.0f, 1.0f, 0.0f };      ///< Local-space up axis.
};

/** @brief Format-neutral mesh metadata: LOD levels and attachment tags. */
struct MeshMetadata {
	std::string name;                 ///< Mesh identity.
	std::vector<MeshLodLevel> lods;   ///< LOD levels in declaration order.
	std::vector<MeshTag> tags;        ///< Attachment tags.
};

/**
 * @brief Selects a LOD level for a view distance.
 * @return Index into @ref MeshMetadata::lods (not the level number) of the first entry whose
 *         `maxDistance` is at least @p viewDistance; the last entry when beyond every threshold;
 *         0 for an empty list.
 */
[[nodiscard]] MH_LOTTE_API std::size_t selectMeshLod(const MeshMetadata& metadata,
		float viewDistance) noexcept;

/// @brief Finds a tag by name, or null.
[[nodiscard]] MH_LOTTE_API const MeshTag* findMeshTag(const MeshMetadata& metadata,
		std::string_view name) noexcept;

/// @brief Tag orientation and position as a world-space matrix (normalised basis).
[[nodiscard]] MH_LOTTE_API glm::mat4 meshTagTransform(const MeshTag& tag) noexcept;

} // namespace Asset
} // namespace Lotte
#endif // LTEANIMATIONMETADATA_HPP
