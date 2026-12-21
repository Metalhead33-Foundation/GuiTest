#ifndef LTETRANSPARENCY_HPP
#define LTETRANSPARENCY_HPP
/**
 * @file LteTransparency.hpp
 * @brief The transparency seams of `docs/graphics/RENDERING_ROADMAP.md` §5.6: sorting, hashed
 *        alpha and weight-blended order-independent compositing.
 *
 * §5.6 has three answers and this header places one seam for each, because a renderer has to pick
 * per material rather than per engine:
 *
 * | Answer | Seam | Why it is a seam |
 * |---|---|---|
 * | sorted blending | `TransparencyQueue` | the *order* is CPU work; a GPU pass still needs the sorted list handed to it |
 * | hashed alpha | `hashedAlpha` | coverage without ordering, and the pattern is a property of the screen position and the frame, not of the GPU |
 * | weighted blended OIT | `WeightedBlendedBuffer` | compositing that is order-independent *by construction*, so it has an exact CPU reference |
 *
 * @section lte_transparency_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the draw order a sorted pass needs | `std::stable_sort` over one entry array | a hand-rolled insertion sort |
 * | which answer a material takes | `AlphaMode` / `RenderState` (`LteMaterialModel.hpp`) | a second alpha policy |
 * | the noise for hashed alpha | an interleaved-gradient hash, the same family `Elv::Util::OrderedDither` uses | a texture lookup |
 * | the `[0, 1]` clamps | `Elv::Util::clamp01` | a private `clamp` |
 *
 * The *pipeline state* (blend factors, depth-write off, the transparent queue) is
 * `MaterialDescription::state`'s job; this header never records a command.
 */
#include <Lotte/LotteLib.hpp>
#include <Elvavena/Util/Math/ElvMathUtil.hpp>
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace Lotte {
namespace Material {

/**
 * @brief Interleaved-gradient noise: a cheap, well-distributed `[0, 1)` value per pixel.
 * @param screenPosition Pixel coordinate (fractional positions are allowed).
 * @param frame Frame index, so the pattern animates instead of being a fixed stipple.
 * @return A value in `[0, 1)`.
 *
 * The interleaved gradient noise of Jimenez's SIGGRAPH 2014 talk: `fract(52.9829189 *
 * fract(0.06711056 x + 0.00583715 y))`, with the frame folded in as an offset along the golden
 * ratio. It is deterministic, needs no texture and has no visible axes, which is exactly what
 * hashed alpha and stochastic effects want.
 */
[[nodiscard]] inline float interleavedGradientNoise(const glm::fvec2& screenPosition,
													std::uint32_t frame) noexcept
{
	const float frameOffset = static_cast<float>(frame % 64u) * 0.61803398875f;
	const float inner =
		0.06711056f * screenPosition.x + 0.00583715f * screenPosition.y + frameOffset;
	const float wrapped = inner - std::floor(inner);
	const float value = 52.9829189f * wrapped;
	return value - std::floor(value);
}

/**
 * @brief The hashed-alpha coverage test.
 * @param alpha The fragment's opacity, `[0, 1]`.
 * @param screenPosition Pixel coordinate.
 * @param frame Frame index (or a stable per-draw id).
 * @return True when the fragment is kept.
 *
 * A fragment with opacity `a` survives when the noise is below `a`, so the expected coverage is
 * exactly `a` - which is what makes the result average to the same image as sorted blending
 * without needing the sort. `alpha >= 1` always keeps and `alpha <= 0` always discards, which
 * `[transparency]` pins.
 */
[[nodiscard]] inline bool hashedAlpha(float alpha, const glm::fvec2& screenPosition,
									  std::uint32_t frame) noexcept
{
	const float coverage = Elv::Util::clamp01(alpha);
	if (coverage >= 1.0f) {
		return true;
	}
	if (coverage <= 0.0f) {
		return false;
	}
	return interleavedGradientNoise(screenPosition, frame) < coverage;
}

/**
 * @brief The sorted-blend seam: a back-to-front list of transparent draws.
 *
 * A renderer adds one entry per draw (with the depth of the draw's centre), asks for the order and
 * records the draws in it. The queue owns no GPU resource and no state - it is the *ordering* half
 * of sorted blending, which is the half a backend cannot fix for you.
 */
class TransparencyQueue {
public:
	/** @brief One queued draw. */
	struct Entry {
		/// @brief View-space depth of the draw; larger is farther from the camera.
		float depth = 0.0f;
		/// @brief The caller's index (a draw id, a mesh slot, ...).
		std::uint32_t id = 0;
	};

	/** @brief Empties the queue. */
	void clear() noexcept { entries_.clear(); }

	/**
	 * @brief Appends one draw.
	 * @param depth View-space depth of the draw's centre.
	 * @param id Caller's identifier.
	 */
	void add(float depth, std::uint32_t id) { entries_.push_back(Entry { depth, id }); }

	/** @brief Number of queued draws. */
	[[nodiscard]] std::size_t size() const noexcept { return entries_.size(); }

	/** @brief The queued draws, in insertion order. */
	[[nodiscard]] const std::vector<Entry>& entries() const noexcept { return entries_; }

	/**
	 * @brief Sorts the queue back to front.
	 * @return Identifiers in draw order: the farthest first.
	 *
	 * `std::stable_sort` on the depth, so two draws at the same depth keep their submission order -
	 * which is what makes the frame reproducible instead of depending on the sort's internals.
	 */
	[[nodiscard]] std::vector<std::uint32_t> order() const
	{
		std::vector<Entry> sorted = entries_;
		std::stable_sort(sorted.begin(), sorted.end(),
						 [](const Entry& left, const Entry& right) {
							 return left.depth > right.depth;
						 });
		std::vector<std::uint32_t> ids;
		ids.reserve(sorted.size());
		for (const Entry& entry : sorted) {
			ids.push_back(entry.id);
		}
		return ids;
	}

private:
	std::vector<Entry> entries_;
};

/**
 * @brief The weight-blended OIT accumulation buffer, one pixel's worth.
 *
 * The WBOIT construction of McGuire and Bavoil: an additive accumulation of premultiplied
 * `colour * alpha * weight` and a multiplicative revealage term. Resolving is
 * `accum.rgb / max(accum.a, eps)`, composited over the background by `1 - revealage`, which is
 * order-independent because both halves are commutative.
 */
struct WeightedBlendedBuffer {
	/// @brief Premultiplied colour times weight in `rgb`; weight in `a`.
	glm::fvec4 accumulation { 0.0f };
	/// @brief Product of `(1 - alpha)`; `1` means "nothing in front".
	float revealage = 1.0f;
};

/// @brief Default WBOIT weight scale: the numerator of the depth-shaped weight.
inline constexpr float kWboitWeightScale = 10.0f;
/// @brief Epsilon keeping the depth-shaped weight finite at zero distance.
inline constexpr float kWboitWeightEpsilon = 1e-5f;
/// @brief Lower clamp on the shaped weight, so a distant fragment still contributes.
inline constexpr float kWboitWeightFloor = 1e-2f;
/// @brief Upper clamp on the shaped weight, so a near fragment cannot wash the sum out.
inline constexpr float kWboitWeightCeiling = 3.0e3f;

/**
 * @brief The depth-shaped WBOIT weight, before coverage is folded in.
 * @param depth View-space depth or camera distance; larger is farther. The emit shader feeds
 *        the Euclidean camera distance (`length(cameraPosition - worldPosition)`), which has the
 *        same ordering and keeps the same twin; the formula only needs a positive distance.
 * @param weightScale Tuning knob for the depth weight; the default follows the paper's shape.
 * @return `clamp(weightScale / (epsilon + depth^3), floor, ceiling)`.
 *
 * This is the half of @ref accumulateWeightedBlended both the CPU reference and the emit shaders
 * (`Lotte/Shaders/wboit_common.hlsl`, `wboitWeight`) own: a depth-shaped ramp that keeps a near
 * surface from being washed out by a far one, with clamps so neither extreme diverges. The named
 * constants are what `[transparency][wboit][shader]` checks the embedded fragments against.
 */
[[nodiscard]] inline float weightedBlendedWeight(float depth,
												 float weightScale = kWboitWeightScale) noexcept
{
	const float distance = std::max(depth, 0.0f);
	const float shaped = weightScale / (kWboitWeightEpsilon + distance * distance * distance);
	return std::clamp(shaped, kWboitWeightFloor, kWboitWeightCeiling);
}

/**
 * @brief Accumulates one transparent fragment into a WBOIT pixel.
 * @param buffer The pixel's buffer.
 * @param colour Linear colour of the fragment.
 * @param alpha Its opacity, `[0, 1]`.
 * @param depth View-space depth or camera distance; fed to the weight so nearby surfaces
 *        dominate.
 * @param weightScale Tuning knob for the depth weight; the default follows the paper's shape.
 */
inline void accumulateWeightedBlended(WeightedBlendedBuffer& buffer, const glm::fvec3& colour,
									  float alpha, float depth,
									  float weightScale = kWboitWeightScale) noexcept
{
	const float coverage = Elv::Util::clamp01(alpha);
	if (coverage <= 0.0f) {
		return;
	}
	// The paper's weight: a depth-shaped ramp that keeps a near surface from being washed out by a
	// far one, plus a floor so a barely visible fragment still contributes its revealage.
	const float weight = coverage * weightedBlendedWeight(depth, weightScale);
	buffer.accumulation += glm::fvec4(colour * coverage * weight, coverage * weight);
	buffer.revealage *= (1.0f - coverage);
}

/**
 * @brief Resolves a WBOIT pixel into a colour to composite over the opaque image.
 * @param buffer The accumulated pixel.
 * @return The premultiplied colour, with `1 - revealage` as its source alpha.
 *
 * `accum.rgb / max(accum.a, eps)` is the weighted average of the fragments, and the caller blends it
 * with the revealage as its alpha - the standard two-line resolve, kept here so the CPU reference
 * and any shader agree on the epsilon.
 */
[[nodiscard]] inline glm::fvec4 resolveWeightedBlended(const WeightedBlendedBuffer& buffer) noexcept
{
	if (buffer.accumulation.a <= 1e-5f) {
		return glm::fvec4(0.0f, 0.0f, 0.0f, 0.0f);
	}
	const glm::vec3 colour = glm::fvec3(buffer.accumulation) / buffer.accumulation.a;
	return glm::fvec4(colour, 1.0f - Elv::Util::clamp01(buffer.revealage));
}

/**
 * @brief Composites a resolved WBOIT pixel over an opaque background.
 * @param background Linear opaque scene colour.
 * @param buffer The pixel's accumulated buffer.
 * @return `mix(background, weightedColour, 1 - revealage)`; unchanged when empty.
 *
 * The resolve shader transcribes this same expression; keeping it here gives the tests an exact
 * reference for the final blend rather than only for the divided colour.
 */
[[nodiscard]] inline glm::vec3 compositeWeightedBlended(const glm::vec3& background,
		const WeightedBlendedBuffer& buffer) noexcept
{
	if (buffer.accumulation.a <= 1e-5f) {
		return background;
	}
	const float alpha = 1.0f - Elv::Util::clamp01(buffer.revealage);
	const glm::vec3 weighted = glm::fvec3(buffer.accumulation) / buffer.accumulation.a;
	return glm::mix(background, weighted, alpha);
}

} // namespace Material
} // namespace Lotte

#endif // LTETRANSPARENCY_HPP

