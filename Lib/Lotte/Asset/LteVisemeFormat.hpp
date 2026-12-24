#ifndef LTEVISEMEFORMAT_HPP
#define LTEVISEMEFORMAT_HPP
/**
 * @file LteVisemeFormat.hpp
 * @brief The `.lvis` record: a speech (viseme) track and the expansion that plays it.
 *
 * **Frozen at `major = 1, minor = 0`.** This is the record of
 * [`docs/ASSET_PIPELINE.md`](../../../docs/ASSET_PIPELINE.md) §2.4 and §2.3.6: the timed
 * sequence of visible mouth shapes an analyser produces for one voice line. The layout below is
 * implemented by `readVisemeTrack` and `writeVisemeTrack`; `Tools/VoiceAnalyser` writes it from
 * a recorded line (four analyser modes). Fields are appended and `minor` grows, like every
 * other record.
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
 * **How it runs: no new sampler.** `expandVisemeTrack` turns the track and one viseme map
 * into an ordinary `ClipRecord`: each key becomes a `ClipKey` of a `Weights` track - the path
 * `SceneAnimationPath::MorphWeights` samples - whose vector is the amount times the viseme's map
 * weights, sized to the morph set's target count. `SceneAnimationManager` then plays it beside
 * blink, look-at and emotion tracks through the interpolation it already has. The expansion
 * runs at load time in the Sandbox (`GltfSceneView::initializeVisemeClips`, one `.lvmap` per
 * mesh) or at cook time in `AssetConverter expand-visemes`; both produce the same keys.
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
/// @brief Major version this build writes and the only one it reads.
inline constexpr std::uint16_t VisemeFileMajor = 1;
/// @brief Minor version this build writes; a newer one is read as far as this reader goes.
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
	RecordStatus status = RecordStatus::Ok; ///< How the read ended.
	std::string message;                                ///< Why it failed; empty on success.
	std::optional<VisemeTrack> track;                   ///< The track, when the read succeeded.
	/// @brief True when the track was read.
	[[nodiscard]] bool ok() const noexcept
	{
		return status == RecordStatus::Ok && track.has_value();
	}
};

/**
 * @brief Reads one `.lvis` record.
 * @param device Device positioned at the record.
 * @return The result; a corrupt file reports `BadMagic`/`BadVersion`/`BadLayout`/`Truncated`.
 */
[[nodiscard]] MH_LOTTE_API VisemeTrackReadResult readVisemeTrack(Elv::Io::Device& device);

/**
 * @brief Writes one `.lvis` record.
 * @param device Device to write to.
 * @param track Track to write.
 * @return The outcome; `BadLayout` names the first invalid field.
 */
[[nodiscard]] MH_LOTTE_API RecordWriteResult writeVisemeTrack(Elv::Io::Device& device,
		const VisemeTrack& track);

/**
 * @brief Expands a viseme track against one face's viseme map into an ordinary clip.
 * @param track Track to expand.
 * @param map The face's viseme map; a viseme it does not name contributes zeros.
 * @param morphs The morph set the weights are sized by.
 * @param clipName Identity of the resulting clip; empty keeps the track's name.
 * @return The clip: one `ClipPath::Weights` track named after `map.face`, one linear key per
 *         viseme key; an empty clip when the track has no keys or the set has no targets. The
 *         weights are given a light shoulder across three keys (`[0.15, 0.70, 0.15]`, zero
 *         outside the clip) where that raises them, never lowers them: a viseme key holds one
 *         shape, so without the shoulder a shape would cut in and out in one hop instead of
 *         overlapping its neighbours, and because a local maximum keeps its own value a
 *         one-key vowel is not flattened on the way.
 */
[[nodiscard]] MH_LOTTE_API ClipRecord expandVisemeTrack(const VisemeTrack& track,
		const VisemeMap& map, const Gfx::MorphTargetSet& morphs, std::string clipName = {});

} // namespace Asset
} // namespace Lotte

#endif // LTEVISEMEFORMAT_HPP
