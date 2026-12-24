#ifndef LTECLIPFORMAT_HPP
#define LTECLIPFORMAT_HPP
/**
 * @file LteClipFormat.hpp
 * @brief The `.lanim` record: a clip's tracks, keyed by target name, and its notifies.
 *
 * ```text
 * u32  magic        'LANM' (0x4C414E4D)
 * u16  major        1
 * u16  minor        0
 * u16  flags        must be 0
 * str  name         clip identity
 * f32  duration     seconds
 * u32  targetCount  interned target names
 *   rep targetCount times: str target
 * u32  trackCount
 *   rep trackCount times: u32 target, u8 path, u8 interpolation, u32 componentsPerKey,
 *                         u32 keyCount, f32 time[keyCount],
 *                         f32 value[keyCount * componentsPerKey]
 * u32  notifyCount
 *   rep notifyCount times: str name, f32 normalisedTime
 * ```
 *
 * `path` selects the namespace its target name lives in: `Translation`, `Rotation` and `Scale`
 * address a master joint (`Asset/LteSkeletonFormat.hpp`), `Visibility` a mesh, and `Weights` a
 * morph record (`Asset/LteMorphFormat.hpp`) whose target order is the value vector
 * (`componentsPerKey` is its target count). The enum mirrors `Scene::SceneAnimationPath` one for
 * one; a clip keeps names and the runtime resolves them to `SceneNodeId`, so a reordered
 * skeleton does not remap it.
 *
 * `interpolation` is `Step` or `Linear` - the two `SceneAnimationTrack::sample` implements
 * (hold, lerp, and slerp for a rotation). A glTF `CubicSpline` is baked to linear keys by the
 * converter and never stored, so the record has no tangents. `time` is in seconds; only notifies
 * are normalised.
 *
 * Frozen at `major = 1, minor = 0`: fields are appended and `minor` grows.
 *
 * @section lte_clip_format_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the notify track | `Asset::AnimationNotify` | a second notify shape |
 * | the sampler's vocabulary | `Scene::SceneAnimationPath`, `SceneAnimationInterpolation` (`Scene/LteSceneAnimation.hpp`) | a third path enum with other values |
 * | magic/version/status/string framing | `Asset/LteRecordFormat.hpp` | a second record frame |
 */
#include <Lotte/Asset/LteAnimationMetadata.hpp>
#include <Lotte/Asset/LteRecordFormat.hpp>
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace Lotte {
namespace Asset {

/// @brief Magic number of a `.lanim` file: the bytes `LANM`.
inline constexpr std::uint32_t ClipFileMagic = 0x4C414E4Du;
/// @brief Major version this build writes and the only one it reads.
inline constexpr std::uint16_t ClipFileMajor = 1;
/// @brief Minor version this build writes; a newer one is read as far as this reader goes.
inline constexpr std::uint16_t ClipFileMinor = 0;
/// @brief Most target names one record may intern.
inline constexpr std::uint32_t ClipTargetLimit = 4096u;
/// @brief Most tracks one record may list.
inline constexpr std::uint32_t ClipTrackLimit = 4096u;
/// @brief Most keys one track may list.
inline constexpr std::uint32_t ClipKeyLimit = 1u << 20;
/// @brief Most notifies one record may list.
inline constexpr std::uint32_t ClipNotifyLimit = 4096u;

/// @brief What a track drives; the value mirrors `Scene::SceneAnimationPath` one for one.
enum class ClipPath : std::uint8_t {
	Translation = 0, ///< A master joint's local translation (3 floats).
	Rotation = 1,    ///< A master joint's local rotation quaternion, xyzw (4 floats).
	Scale = 2,       ///< A master joint's local scale (3 floats).
	Visibility = 3,  ///< A mesh's visibility (1 float).
	Weights = 4      ///< A morph record's weights (`componentsPerKey` floats per key).
};

/// @brief How the keys of a track combine; mirrors `Scene::SceneAnimationInterpolation`.
enum class ClipInterpolation : std::uint8_t {
	Step = 0,  ///< Hold the previous key.
	Linear = 1 ///< Interpolate (slerp for a rotation).
};

/**
 * @brief Scalar components one key of @p path carries.
 * @param path Track path.
 * @return 3 for Translation/Scale, 4 for Rotation, 1 for Visibility, 0 for Weights.
 */
[[nodiscard]] inline constexpr std::uint32_t clipPathComponents(ClipPath path) noexcept
{
	switch (path) {
	case ClipPath::Translation:
	case ClipPath::Scale:
		return 3u;
	case ClipPath::Rotation:
		return 4u;
	case ClipPath::Visibility:
		return 1u;
	case ClipPath::Weights:
	default:
		return 0u;
	}
}

/// @brief One keyframe: a time in seconds and its value.
struct ClipKey {
	/// @brief Time in seconds, monotonic within a track.
	float time = 0.0f;
	/// @brief Scalar value for Translation, Rotation, Scale and Visibility.
	std::array<float, 4> value {};
	/// @brief Target weights for a Weights track; empty for every other path.
	std::vector<float> weights;
};

/// @brief One named track: what it drives, how it interpolates, and its keys.
struct ClipTrack {
	/// @brief Target name: a master joint, a mesh or a morph record, by `path`.
	std::string target;
	/// @brief Which property `target` drives.
	ClipPath path = ClipPath::Translation;
	/// @brief How the keys combine.
	ClipInterpolation interpolation = ClipInterpolation::Linear;
	/// @brief The keys, ascending in time.
	std::vector<ClipKey> keys;
};

/// @brief A clip: its tracks, its length and its notifies.
struct ClipRecord {
	/// @brief Clip identity.
	std::string name;
	/// @brief Length in seconds.
	float duration = 0.0f;
	/// @brief The tracks.
	std::vector<ClipTrack> tracks;
	/// @brief Named events at normalised `[0, 1]` times.
	std::vector<AnimationNotify> notifies;
};


/// @brief A read's outcome: the status, a reason, and the record when it succeeded.
struct ClipReadResult {
	RecordStatus status = RecordStatus::Ok; ///< How the read ended.
	std::string message;                    ///< Why it failed; empty on success.
	std::optional<ClipRecord> record;       ///< The record, when the read succeeded.
	/// @brief True when the record was read.
	[[nodiscard]] bool ok() const noexcept
	{
		return status == RecordStatus::Ok && record.has_value();
	}
};

/**
 * @brief Reads one `.lanim` record.
 * @param device Device positioned at the record.
 * @return The result; on failure @ref ClipReadResult::message says why.
 */
[[nodiscard]] MH_LOTTE_API ClipReadResult readClipRecord(Elv::Io::Device& device);

/**
 * @brief Writes one `.lanim` record.
 * @param device Device to write to.
 * @param record Record to write; validated before anything is written.
 * @return The outcome; `BadLayout` names the first invalid field.
 */
[[nodiscard]] MH_LOTTE_API RecordWriteResult writeClipRecord(Elv::Io::Device& device,
		const ClipRecord& record);

} // namespace Asset
} // namespace Lotte

#endif // LTECLIPFORMAT_HPP
