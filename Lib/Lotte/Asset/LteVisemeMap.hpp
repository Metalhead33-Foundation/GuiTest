#ifndef LTEVISEMEMAP_HPP
#define LTEVISEMEMAP_HPP
/**
 * @file LteVisemeMap.hpp
 * @brief The `.lvmap` draft: one face rig's viseme-to-morph-weights map (text, hand-edited).
 *
 * **Status: a draft, not a format.** The record is the map of
 * [`docs/ASSET_PIPELINE.md`](../../../docs/ASSET_PIPELINE.md) §2.4 and §2.3.6: a face rig's
 * translation from a viseme name to the sparse set of morph targets that show it. It is text
 * because a person tunes it, like a `.lss` surface script
 * ([`docs/BINARY_FORMATS.md`](../../../docs/BINARY_FORMATS.md) §1), and its reader and writer
 * return `false` with a `//! TODO` until the first voice line needs it. What is decided here is
 * the *shape* - one block per viseme, target names from `Gfx::MorphTarget::name`, weights as
 * numbers - so the map can be authored and reviewed before a parser exists.
 *
 * ```text
 * face "face#0"                                     // the morph record the names index
 * viseme "AA" { jawOpen 0.8; mouthStretch 0.2; }
 * viseme "M"  { mouthClose 1.0; }
 * ```
 *
 * An unknown or missing viseme resolves to zeros and never fails the track: a voice line is
 * expanded against one map (`Asset/LteVisemeFormat.hpp`'s `expandVisemeTrack`) into an ordinary
 * `ClipRecord` whose `Weights` path carries the weights, and a face without a mouth still loads
 * the track.
 *
 * @section lte_viseme_map_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the parse diagnostic a hand-edited text reports | `Material::ScriptDiagnostic` (`Material/LteSurfaceScript.hpp`) | a second line/message pair |
 * | the target a viseme moves | `Gfx::MorphTarget::name` (`GFX/LteMorphTarget.hpp`) | a morph-target index owned by the map |
 * | the face it binds | the morph record's name (`Asset/MorphRecord::name`, `Asset/LteMorphFormat.hpp`) | a second face-rig identity |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Material/LteSurfaceScript.hpp>
#include <cstdint>
#include <istream>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

namespace Lotte {
namespace Asset {

/// @brief One morph target a viseme moves, by name.
struct VisemeWeight {
	/// @brief Target name, as `Gfx::MorphTarget::name` spells it (`jawOpen`).
	std::string target;
	/// @brief Contribution in `[0, 1]`; the viseme's weight for this target.
	float weight = 0.0f;
};

/// @brief One viseme: the sparse set of targets it moves.
struct VisemeBinding {
	/// @brief Viseme name (`AA`, `M`, `sil`); the vocabulary is the face's, not a fixed list.
	std::string viseme;
	/// @brief Sparse: only the targets the viseme moves and how far.
	std::vector<VisemeWeight> weights;
};

/// @brief A face rig's viseme map.
struct VisemeMap {
	/// @brief The morph record (its @ref MorphRecord::name) the target names index.
	std::string face;
	/// @brief One binding per viseme this rig can show.
	std::vector<VisemeBinding> visemes;

	/**
	 * @brief Finds one viseme's binding.
	 * @param viseme Viseme name to look up.
	 * @return The binding, or null when the map does not name that viseme (which resolves to
	 *         zeros, never an error).
	 */
	[[nodiscard]] const VisemeBinding* find(std::string_view viseme) const noexcept;
};

//! TODO: implement the `.lvmap` parser (docs/ASSET_PIPELINE.md §2.4): one `face` line, one
//! `viseme "<name>" { <target> <weight>; ... }` block per viseme, `#` comments, line numbers in
//! the diagnostics. The layout above is the draft; it is not frozen until the first voice line.

/**
 * @brief Parses an `.lvmap` text into a map.
 * @param input Text stream positioned at the map.
 * @param output Receives the map.
 * @param diagnostics Optional sink; the draft reports one diagnostic and clears nothing else.
 * @return False: **the reader is not written yet** (see the `TODO` above).
 */
[[nodiscard]] MH_LOTTE_API bool parseVisemeMap(std::istream& input, VisemeMap& output,
		std::vector<Lotte::Material::ScriptDiagnostic>* diagnostics = nullptr);

/**
 * @brief Writes a map as `.lvmap` text.
 * @param output Stream to write to.
 * @param map Map to write.
 * @return False: **the writer is not written yet** (see the `TODO` above).
 */
[[nodiscard]] MH_LOTTE_API bool writeVisemeMap(std::ostream& output, const VisemeMap& map);

} // namespace Asset
} // namespace Lotte

#endif // LTEVISEMEMAP_HPP
