#ifndef LTEVISEMEFORMAT_HPP
#define LTEVISEMEFORMAT_HPP
/**
 * @file LteVisemeFormat.hpp
 * @brief The `.lvis` draft: a speech (viseme) track and the expansion that will play it.
 *
 * **Status: a draft, not a format.** This is the record of
 * [`docs/ASSET_PIPELINE.md`](../../../docs/ASSET_PIPELINE.md) §2.4 and §2.3.6: the timed
 * sequence of visible mouth shapes an analyser produces for one voice line. The layout below is
 * the draft; its reader and writer exist as declarations and return
 * `RecordStatus::NotImplemented` until the first voice line needs them, and nothing about it is
 * frozen before that.
 *
 * ```text
 * u32  magic        'LVIS' (0x4C564953)
 * u16  major        1
 * u16  minor        0
 * u16  flags        0
 * str  trackName
 * str  audioAsset   the sound Haruka plays alongside; the record carries no samples
 * f32  duration     seconds, the audio clip's length
 * u32  visemeCount
 *   rep visemeCount times: str viseme    // the vocabulary; the index is what a key stores
 * u32  keyCount
 *   rep keyCount times: f32 time, u16 visemeIndex, f32 amount   // times monotonic
 * ```
 *
 * The record carries the analysis result and nothing else: no audio samples (`Euphemy` decodes,
 * `Haruka` plays), no morph deltas (`Gfx::MorphTargetSet`), no phoneme timing (provenance only,
 * never in a cooked file), no target indices (the viseme map owns them).
 *
 * **How it will run: no new sampler.** `expandVisemeTrack` turns the track and one viseme map
 * into an ordinary `ClipRecord`: each key becomes a `ClipKey` of a `Weights` track - the path
 * `SceneAnimationPath::MorphWeights` samples - whose vector is the amount times the viseme's map
 * weights, sized to the morph set's target count. `SceneAnimationManager` then plays it beside
 * blink, look-at and emotion tracks through the interpolation it already has. The function is
 * declared here and returns an empty clip until it is written.
 *
 * @section lte_viseme_format_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the record frame, status and limits | `Asset/LteRecordFormat.hpp` | a second header or status enum |
 * | the expanded clip | `ClipRecord`, `ClipTrack`, `ClipKey` (`Asset/LteClipFormat.hpp`) | a second weights track or sampler |
 * | the viseme-to-target translation | `VisemeMap` (`Asset/LteVisemeMap.hpp`) | a morph index inside the track |
 * | the weight vector's length | `Gfx::MorphTargetSet` (`GFX/LteMorphTarget.hpp`) | a per-track target count |
 */
#include <Lotte/Asset/LteClipFormat.hpp>
#include <Lotte/Asset/LteRecordFormat.hpp>
#include <Lotte/Asset/LteVisemeMap.hpp>
#include <Lotte/GFX/LteMorphTarget.hpp>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace Lotte {
namespace Asset {

/// @brief Magic number of a `.lvis` file: the bytes `LVIS`.
inline constexpr std::uint32_t VisemeFileMagic = 0x4C564953u;
/// @brief Major version the draft proposes; not frozen.
inline constexpr std::uint16_t VisemeFileMajor = 1;
/// @brief Minor version the draft proposes; not frozen.
inline constexpr std::uint16_t VisemeFileMinor = 0;
/// @brief Most viseme names one track may list (a speech's archetypes are about a dozen).
inline constexpr std::uint32_t VisemeVocabularyLimit = 64u;
/// @brief Most keys one track may list.
inline constexpr std::uint32_t VisemeKeyLimit = 1u << 20;

/// @brief One viseme keyframe: when, which viseme and how strongly.
struct VisemeKey {
	/// @brief Time in seconds from the start of the audio clip; monotonic within a track.
	float time = 0.0f;
	/// @brief Viseme name (`AA`, `M`, `sil`); resolves in the track's vocabulary and in a face's
	///        `VisemeMap`.
	std::string viseme;
	/// @brief Blend weight in `[0, 1]`; zero is the closed mouth, not "no key".
	float amount = 0.0f;
};

/// @brief A speech (viseme) track: one voice line's analysis result.
struct VisemeTrack {
	/// @brief Track identity: a voice line pairs one track with one sound.
	std::string name;
	/// @brief Name of the audio asset the track was analysed from.
	std::string audioAsset;
	/// @brief Length in seconds, the audio clip's.
	float duration = 0.0f;
	/// @brief The viseme vocabulary the keys use.
	std::vector<std::string> vocabulary;
	/// @brief The keys, ascending in time.
	std::vector<VisemeKey> keys;
};

/// @brief A read's outcome: the status, a reason, and the track when it succeeded.
struct VisemeTrackReadResult {
	RecordStatus status = RecordStatus::NotImplemented; ///< How the read ended.
	std::string message;                                ///< Why it failed; empty on success.
	std::optional<VisemeTrack> track;                   ///< The track, when the read succeeded.
	/// @brief True when the track was read.
	[[nodiscard]] bool ok() const noexcept
	{
		return status == RecordStatus::Ok && track.has_value();
	}
};

//! TODO: implement the `.lvis` reader and writer (docs/ASSET_PIPELINE.md §2.4) once the layout
//! is frozen; the vocabulary is a string table with `u16` indices in keys, the keys' times are
//! monotonic and their amounts are in `[0, 1]`.

/**
 * @brief Reads one `.lvis` record.
 * @param device Device positioned at the record.
 * @return `RecordStatus::NotImplemented`: **the reader is not written yet**.
 */
[[nodiscard]] MH_LOTTE_API VisemeTrackReadResult readVisemeTrack(Elv::Io::Device& device);

/**
 * @brief Writes one `.lvis` record.
 * @param device Device to write to.
 * @param track Track to write.
 * @return `RecordStatus::NotImplemented`: **the writer is not written yet**.
 */
[[nodiscard]] MH_LOTTE_API RecordWriteResult writeVisemeTrack(Elv::Io::Device& device,
		const VisemeTrack& track);

//! TODO: implement the expansion (docs/ASSET_PIPELINE.md §2.4 "How it runs: no new sampler"):
//! one `ClipKey` per viseme key, weights = amount times the map's sparse binding scattered into
//! a `MorphTargetSet::targetCount()`-sized vector; a viseme the map does not name resolves to
//! zeros and never fails the clip; the result interpolates linearly.

/**
 * @brief Expands a viseme track against one face's viseme map into an ordinary clip.
 * @param track Track to expand.
 * @param map The face's viseme map; a viseme it does not name contributes zeros.
 * @param morphs The morph set the weights are sized by.
 * @param clipName Identity of the resulting clip; empty keeps the track's name.
 * @return The clip; **empty until the expansion is written**.
 */
[[nodiscard]] MH_LOTTE_API ClipRecord expandVisemeTrack(const VisemeTrack& track,
		const VisemeMap& map, const Gfx::MorphTargetSet& morphs, std::string clipName = {});

} // namespace Asset
} // namespace Lotte

#endif // LTEVISEMEFORMAT_HPP
