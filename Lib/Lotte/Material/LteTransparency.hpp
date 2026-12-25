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
 * | hashed alpha | `hashedAlpha`, `hashedAlphaObjectSpace` | coverage without ordering: the screen-space hash converges under TAA, the object-space two-scale hash is stable with no history at all |
 * | weighted blended OIT | `WeightedBlendedBuffer` | compositing that is order-independent *by construction*, so it has an exact CPU reference |
 *
 * @section lte_transparency_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the draw order a sorted pass needs | `std::stable_sort` over one entry array | a hand-rolled insertion sort |
 * | which answer a material takes | `AlphaMode` / `RenderState` (`LteMaterialModel.hpp`) | a second alpha policy |
 * | the noise for hashed alpha | an interleaved-gradient hash, the same family `Elv::Util::OrderedDither` uses | a texture lookup |
 * | the object-space lattice hash | `Euph::Util::Noise::cellRandom3D` (`Euphemy/Util/EuphNoise.hpp`) | a private hash in the style of `sin(dot(...))` |
 * | the stochastic layer index | `interleavedGradientNoise` in this header | a second hash or a blue-noise table |
 * | the `[0, 1]` clamps | `Elv::Util::clamp01` | a private `clamp` |
 *
 * The *pipeline state* (blend factors, depth-write off, the transparent queue) is
 * `MaterialDescription::state`'s job; this header never records a command.
 */
#include <Lotte/LotteLib.hpp>
#include <Elvavena/Util/Math/ElvMathUtil.hpp>
#include <Euphemy/Util/EuphNoise.hpp>
#include <glm/glm.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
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

/// @brief Ratio between the coarse and the fine lattice cell of @ref objectSpaceNoise.
inline constexpr float kHashedAlphaCoarseRatio = 4.0f;
/// @brief Seed the coarse octave of @ref objectSpaceNoise mixes its cells with.
inline constexpr std::uint32_t kHashedAlphaCoarseSeed = 0x9e3779b9u;

/**
 * @brief The object-space, two-scale noise @ref hashedAlphaObjectSpace compares against.
 * @param objectPosition Fragment position in object space: the mesh's own space, after morph
 *        targets or skinning but before the node's model matrix - the space a moving object
 *        carries with it.
 * @param cellSize Object-space edge of one fine lattice cell, in the mesh's units.
 * @param seed Stable per-object seed; two instances of one mesh use different seeds so they do
 *        not share a stipple.
 * @return A value in `[0, 1)`.
 *
 * Two lattice octaves of `Euph::Util::Noise::cellRandom3D`: a fine one at `cellSize` and a coarse
 * one `kHashedAlphaCoarseRatio` times larger, summed modulo one. The sum of two uniforms is
 * uniform again, so the coverage contract stays exact, while the pattern carries both a fine
 * grain and a large-scale blotch - one scale alone reads as a regular screen-door at a distance
 * and as blocks up close. Nothing here reads the screen position or a frame index: the pattern
 * belongs to the object, so a static object's stipple is stable with **no temporal history**
 * (no TAA), and an animated one carries it along. The shader twin is `procObjectSpaceNoise` in
 * `Lotte/Shaders/procedural_noise.hlsl`.
 */
[[nodiscard]] inline float objectSpaceNoise(const glm::vec3& objectPosition, float cellSize = 0.05f,
											std::uint32_t seed = 0u) noexcept
{
	const float inverse = 1.0f / std::max(cellSize, 1e-6f);
	const glm::fvec3 scaled = objectPosition * inverse;
	const glm::fvec3 fine = glm::floor(scaled);
	const glm::fvec3 coarse = glm::floor(scaled / kHashedAlphaCoarseRatio);
	const float sum =
		Euph::Util::Noise::cellRandom3D(static_cast<std::int32_t>(fine.x),
			static_cast<std::int32_t>(fine.y), static_cast<std::int32_t>(fine.z), seed)
		+ Euph::Util::Noise::cellRandom3D(static_cast<std::int32_t>(coarse.x),
			static_cast<std::int32_t>(coarse.y), static_cast<std::int32_t>(coarse.z),
			seed ^ kHashedAlphaCoarseSeed);
	return sum - std::floor(sum);
}

/**
 * @brief The object-space hashed-alpha coverage test: stable with no temporal history.
 * @param alpha The fragment's opacity, `[0, 1]`.
 * @param objectPosition Fragment position in object space.
 * @param cellSize Object-space edge of one fine lattice cell.
 * @param seed Stable per-object seed.
 * @return True when the fragment is kept.
 *
 * The same coverage contract as @ref hashedAlpha - a fragment of opacity `a` survives when the
 * noise is below `a`, so the expected coverage is exactly `a` - but the noise is a property of
 * the object instead of the pixel and the frame. That is what makes it usable without TAA: the
 * stipple does not shimmer when the frame advances or the camera moves, and it travels with a
 * moving object. `[transparency]` pins the coverage and the stability; `[transparency][taa]`
 * pins the "no history" property against the screen-space hash.
 */
[[nodiscard]] inline bool hashedAlphaObjectSpace(float alpha, const glm::vec3& objectPosition,
		float cellSize = 0.05f, std::uint32_t seed = 0u) noexcept
{
	const float coverage = Elv::Util::clamp01(alpha);
	if (coverage >= 1.0f) {
		return true;
	}
	if (coverage <= 0.0f) {
		return false;
	}
	return objectSpaceNoise(objectPosition, cellSize, seed) < coverage;
}

/// @brief Most samples @ref stochasticCoverageMask spans - one `uint` mask, as GL, Vulkan and D3D
///        all cap a target at 32 samples.
inline constexpr std::uint32_t kStochasticMaxSamples = 32u;

/**
 * @brief The stochastic transparency coverage mask of one fragment over @p sampleCount samples.
 * @param alpha The fragment's opacity, `[0, 1]`.
 * @param sampleCount Multisample count of the target; clamped to `[1, kStochasticMaxSamples]`.
 * @param screenPosition Pixel coordinate.
 * @param frame Frame index; the partial sample rotates over time so a temporal resolve converges.
 * @return A bit mask: bit `i` is set when sample `i` of the pixel is covered.
 *
 * The stochastic transparency layer (§5.6): instead of blending or discarding the whole pixel, a
 * fragment claims a *subset* of the target's samples, so the multisampled resolve averages the
 * surface in proportion to its alpha. The count is `floor(alpha * samples + noise)`: its
 * expectation is exactly `alpha * samples`, it is never off by more than one sample, and the
 * leftover partial sample is what the per-frame noise rotates. Which samples are claimed is the
 * sample order rotated by a per-pixel constant, so the subset is not always the low bits - the
 * hardware's sample positions are not spread evenly over the sub-pixel square, so a low-bits-only
 * mask would bias the resolved centroid.
 *
 * The per-sample twin a shader runs once per sample is @ref stochasticCoverage; the HLSL twins
 * are `procStochasticCoverageBit` (`procedural_noise.hlsl`) and `coverage_probe.frag.hlsl`, which
 * writes the mask through `SV_Coverage`.
 */
[[nodiscard]] inline std::uint32_t stochasticCoverageMask(float alpha, std::uint32_t sampleCount,
		const glm::fvec2& screenPosition, std::uint32_t frame) noexcept
{
	const std::uint32_t samples = std::clamp(sampleCount, 1u, kStochasticMaxSamples);
	const float coverage = Elv::Util::clamp01(alpha);
	if (coverage >= 1.0f) {
		return samples >= kStochasticMaxSamples ? 0xFFFFFFFFu : ((1u << samples) - 1u);
	}
	if (coverage <= 0.0f) {
		return 0u;
	}
	const float noise = interleavedGradientNoise(screenPosition, frame);
	const std::uint32_t count =
		std::min(samples, static_cast<std::uint32_t>(coverage * float(samples) + noise));
	const std::uint32_t rotation = static_cast<std::uint32_t>(
		interleavedGradientNoise(screenPosition, 0u) * float(samples)) % samples;
	std::uint32_t mask = 0u;
	for (std::uint32_t index = 0u; index < count; ++index) {
		mask |= 1u << ((index + rotation) % samples);
	}
	return mask;
}

/**
 * @brief One sample's stochastic coverage decision.
 * @param alpha The fragment's opacity, `[0, 1]`.
 * @param sampleIndex Sample to test, `0..sampleCount-1`; out-of-range samples are never covered.
 * @param sampleCount Multisample count of the target.
 * @param screenPosition Pixel coordinate.
 * @param frame Frame index.
 * @return True when sample @p sampleIndex is covered - bit @p sampleIndex of
 *         @ref stochasticCoverageMask for the same inputs.
 *
 * The per-sample form is what `coverage_probe.frag.hlsl` runs, once per sample under
 * `SV_SampleIndex`: the hardware tests whether the bit is set for that sample instead of
 * discarding the whole fragment.
 */
[[nodiscard]] inline bool stochasticCoverage(float alpha, std::uint32_t sampleIndex,
		std::uint32_t sampleCount, const glm::fvec2& screenPosition,
		std::uint32_t frame) noexcept
{
	const std::uint32_t samples = std::clamp(sampleCount, 1u, kStochasticMaxSamples);
	if (sampleIndex >= samples) {
		return false;
	}
	return (stochasticCoverageMask(alpha, samples, screenPosition, frame) & (1u << sampleIndex)) != 0u;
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

/**
 * @brief The view-depth range a WBOIT weight is normalised over (§5.6).
 *
 * `nearPlane` is the view distance the curve treats as "at the camera" and `farPlane` the one
 * where it reaches @ref kWboitWeightFloor - normally the camera's own planes. Normalising over
 * the scene span is what makes the weight scale-invariant: the un-normalised `scale / d^3` curve
 * hit its floor at about ten world units, so in any larger scene every fragment past ten units
 * weighed the same and the blend went depth-blind.
 */
struct WboitWeightRange {
	float nearPlane = 0.0f;  ///< View distance of the near end of the curve.
	float farPlane = 100.0f; ///< View distance where the weight reaches the floor.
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
 * @brief Spans at which the shaped weight reaches @ref kWboitWeightFloor -
 *        `cbrt(kWboitWeightScale / kWboitWeightFloor) = 10`.
 *
 * The normalised curve multiplies the span fraction by this so that the floor lands exactly on
 * `farPlane`; the ceiling band is then the nearest `cbrt(scale / ceiling) / 10 = 1.5%` of the
 * span instead of a fixed ten world units.
 */
inline constexpr float kWboitWeightFloorSpan = 10.0f;

/**
 * @brief The depth-shaped WBOIT weight, before coverage is folded in.
 * @param depth View-space depth: the axial distance `dot(cameraPosition - worldPosition,
 *        forward)`. The emit shader feeds the same quantity (`wboitViewDepth` in
 *        `Lotte/Shaders/wboit_common.hlsl`), not the Euclidean camera distance - a fragment at
 *        the edge of a wide view is farther from the eye but no deeper than the one in front.
 * @param range View-depth range the curve is normalised over; the camera's near/far planes.
 * @param weightScale Tuning knob for the depth weight; the default follows the paper's shape.
 * @return `clamp(weightScale / (epsilon + (floorSpan * t)^3), floor, ceiling)` with
 *         `t = max(depth - near, 0) / (far - near)`.
 *
 * This is the half of @ref accumulateWeightedBlended both the CPU reference and the emit shaders
 * (`Lotte/Shaders/wboit_common.hlsl`, `wboitWeight`) own: a depth-shaped ramp that keeps a near
 * surface from being washed out by a far one, with clamps so neither extreme diverges. At
 * `t = 0` the weight is @ref kWboitWeightCeiling, at `t = 1` it is @ref kWboitWeightFloor, and
 * the floor is only reached again beyond the far plane (`t = 10` spans). The named constants are
 * what `[transparency][wboit][shader]` checks the embedded fragments against.
 */
[[nodiscard]] inline float weightedBlendedWeight(float depth, const WboitWeightRange& range = {},
												 float weightScale = kWboitWeightScale) noexcept
{
	const float span = std::max(range.farPlane - range.nearPlane, 1e-4f);
	const float t = std::max(depth - range.nearPlane, 0.0f) / span;
	const float distance = kWboitWeightFloorSpan * t;
	const float shaped = weightScale / (kWboitWeightEpsilon + distance * distance * distance);
	return std::clamp(shaped, kWboitWeightFloor, kWboitWeightCeiling);
}

/**
 * @brief Accumulates one transparent fragment into a WBOIT pixel.
 * @param buffer The pixel's buffer.
 * @param colour Linear colour of the fragment.
 * @param alpha Its opacity, `[0, 1]`.
 * @param depth View-space depth; fed to the weight so nearby surfaces dominate.
 * @param range View-depth range the weight is normalised over.
 * @param weightScale Tuning knob for the depth weight; the default follows the paper's shape.
 *
 * The GPU packing of the same numbers is attachment 0 = `rgb` premultiplied weighted colour with
 * the revealage in `a`, attachment 1 (`R16F`) = the weight sum `accumulation.a`; the emit stage
 * writes both in one pass (see `WboitPass`).
 */
inline void accumulateWeightedBlended(WeightedBlendedBuffer& buffer, const glm::fvec3& colour,
									  float alpha, float depth,
									  const WboitWeightRange& range = {},
									  float weightScale = kWboitWeightScale) noexcept
{
	const float coverage = Elv::Util::clamp01(alpha);
	if (coverage <= 0.0f) {
		return;
	}
	// The paper's weight: a depth-shaped ramp that keeps a near surface from being washed out by a
	// far one, plus a floor so a barely visible fragment still contributes its revealage.
	const float weight = coverage * weightedBlendedWeight(depth, range, weightScale);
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

/// @brief Maximum layers a @ref LayeredWeightedBlendedBuffer holds (`kWboitMaxLayers`).
inline constexpr std::uint32_t kWboitMaxLayers = 3u;

/**
 * @brief The stochastic WBOIT layer index for one fragment.
 * @param screenPosition Pixel coordinate of the fragment.
 * @param frame Frame index (the same seed the shaders read from `WboitEmitInfo`).
 * @param layerCount Number of layers in use, `1..kWboitMaxLayers`.
 * @return A layer in `[0, layerCount)`, or `0` when there is only one layer.
 *
 * The layer is drawn from @ref interleavedGradientNoise, so every fragment goes to exactly one
 * layer and the expected selection across pixels/frames is uniform. Stochastic selection is
 * what removes the banding a hard depth-bucketed layer count produces; the noise is what the
 * temporal resolve hides, exactly like the hashed-alpha path. The shader twin is
 * `wboitLayerFor` in `Lotte/Shaders/wboit_common.hlsl`.
 */
[[nodiscard]] inline std::uint32_t wboitLayerIndex(const glm::fvec2& screenPosition,
												   std::uint32_t frame,
												   std::uint32_t layerCount) noexcept
{
	if (layerCount <= 1u) {
		return 0u;
	}
	const float noise = interleavedGradientNoise(screenPosition, frame);
	const std::uint32_t layer = static_cast<std::uint32_t>(noise * float(layerCount));
	return std::min(layer, layerCount - 1u);
}

/**
 * @brief One pixel's layered WBOIT state: `kWboitMaxLayers` weighted buckets and their depth
 *        moments.
 *
 * Each layer is an independent @ref WeightedBlendedBuffer, so within a bucket the commutative
 * sums keep WBOIT's order independence. Layers are composited in depth order at resolve, which
 * is the order fidelity the single-bucket version lacks. `depthMoment[layer]` is the sum of
 * `weight * distance` (the same weight mass that lands in `accumulation.a`), so the layer's
 * mean depth is `depthMoment / accumulation.a`; the emit shaders write the same moment into
 * attachment 2 (`R16F`) of the layer's target with the same additive blend, next to the weight
 * sum in attachment 1.
 */
struct LayeredWeightedBlendedBuffer {
	/// @brief One weighted bucket per layer.
	std::array<WeightedBlendedBuffer, kWboitMaxLayers> layers {};
	/// @brief Sum of `weight * distance` per layer; the mean depth divides by `accumulation.a`.
	std::array<float, kWboitMaxLayers> depthMoment {};
};

/**
 * @brief Accumulates one fragment into @p layer of a layered buffer.
 * @param buffer The pixel's layered buffer.
 * @param colour Linear colour of the fragment.
 * @param alpha Its opacity, `[0, 1]`.
 * @param depth View-space depth.
 * @param layer Layer index, `0..kWboitMaxLayers-1`; ignored when out of range.
 * @param range View-depth range the weight is normalised over.
 * @param weightScale Tuning knob for the depth weight.
 */
inline void accumulateLayeredWeightedBlended(LayeredWeightedBlendedBuffer& buffer,
											 const glm::fvec3& colour, float alpha, float depth,
											 std::uint32_t layer,
											 const WboitWeightRange& range = {},
											 float weightScale = kWboitWeightScale) noexcept
{
	if (layer >= kWboitMaxLayers) {
		return;
	}
	const float coverage = Elv::Util::clamp01(alpha);
	if (coverage <= 0.0f) {
		return;
	}
	const float distance = std::max(depth, 0.0f);
	const float weight = coverage * weightedBlendedWeight(distance, range, weightScale);
	const float contribution = coverage * weight;
	buffer.layers[layer].accumulation += glm::fvec4(colour * contribution, contribution);
	buffer.layers[layer].revealage *= (1.0f - coverage);
	buffer.depthMoment[layer] += contribution * distance;
}

/**
 * @brief Accumulates one fragment into the stochastic layer for @p screenPosition / @p frame.
 * @param buffer The pixel's layered buffer.
 * @param colour Linear colour of the fragment.
 * @param alpha Its opacity, `[0, 1]`.
 * @param depth View-space depth.
 * @param screenPosition Pixel coordinate of the fragment.
 * @param frame Frame index.
 * @param layerCount Number of layers in use.
 * @param range View-depth range the weight is normalised over.
 * @param weightScale Tuning knob for the depth weight.
 */
inline void scatterWeightedBlended(LayeredWeightedBlendedBuffer& buffer, const glm::fvec3& colour,
								   float alpha, float depth, const glm::fvec2& screenPosition,
								   std::uint32_t frame, std::uint32_t layerCount,
								   const WboitWeightRange& range = {},
								   float weightScale = kWboitWeightScale) noexcept
{
	const std::uint32_t layer = wboitLayerIndex(screenPosition, frame, layerCount);
	accumulateLayeredWeightedBlended(buffer, colour, alpha, depth, layer, range, weightScale);
}

/**
 * @brief Composites the non-empty layers of a layered buffer over @p background.
 * @param background Linear opaque scene colour.
 * @param buffer The pixel's layered buffer.
 * @param layerCount Number of layers to composite, clamped to `kWboitMaxLayers`.
 * @return The layers sorted by mean depth and composited back to front, each with
 *         @ref compositeWeightedBlended's own `mix(background, weightedColour, 1 - revealage)`.
 *
 * With one layer (or one non-empty layer) this is exactly @ref compositeWeightedBlended. With
 * several layers the farthest mean depth is applied first, so a near layer's coverage sits over
 * the far layer's colour instead of the two sharing one weighted average. The layered resolve
 * shader (`wboit_resolve_layered.comp.hlsl`) transcribes the same selection sort and mix.
 */
[[nodiscard]] inline glm::vec3 compositeLayeredWeightedBlended(
		const glm::vec3& background, const LayeredWeightedBlendedBuffer& buffer,
		std::uint32_t layerCount = kWboitMaxLayers) noexcept
{
	struct LayerEntry {
		float meanDepth = 0.0f;
		std::uint32_t layer = 0;
	};
	std::array<LayerEntry, kWboitMaxLayers> order {};
	std::size_t count = 0;
	const std::uint32_t limit = std::min<std::uint32_t>(layerCount, kWboitMaxLayers);
	for (std::uint32_t layer = 0; layer < limit; ++layer) {
		const WeightedBlendedBuffer& entry = buffer.layers[layer];
		if (entry.accumulation.a <= 1e-5f) {
			continue;
		}
		order[count++] = LayerEntry {
			buffer.depthMoment[layer] / entry.accumulation.a, layer
		};
	}
	// Back-to-front: the farthest mean depth is composited first, so nearer layers sit over it.
	std::stable_sort(order.begin(), order.begin() + static_cast<std::ptrdiff_t>(count),
					 [](const LayerEntry& left, const LayerEntry& right) {
						 return left.meanDepth > right.meanDepth;
					 });
	glm::vec3 result = background;
	for (std::size_t index = 0; index < count; ++index) {
		const WeightedBlendedBuffer& entry = buffer.layers[order[index].layer];
		const float alpha = 1.0f - Elv::Util::clamp01(entry.revealage);
		const glm::vec3 weighted = glm::fvec3(entry.accumulation) / entry.accumulation.a;
		result = glm::mix(result, weighted, alpha);
	}
	return result;
}

} // namespace Material
} // namespace Lotte

#endif // LTETRANSPARENCY_HPP

