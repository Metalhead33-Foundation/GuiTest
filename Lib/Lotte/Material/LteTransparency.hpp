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

/// @brief Power moments @ref MomentTransmittanceBuffer stores: `b0..b3`, two atoms.
inline constexpr std::uint32_t kMomentCount = 4u;
/// @brief Opacity the moment tier clamps a fragment to, so its absorbance `-ln(1 - a)` stays finite.
inline constexpr float kMomentMaxCoverage = 0.999f;
/// @brief Warped-depth tolerance of the moment match: layers closer than this in `[-1, 1]` read as one.
///
/// The reconstructed atoms sit at the fragment depths up to rounding, so the cumulative query
/// counts an atom at `z <= depth + kMomentDepthEpsilon`: the fragment's own atom is then always
/// inside its own transmittance, which the self-exclusion of @ref momentFragmentContribution
/// relies on.
inline constexpr float kMomentDepthEpsilon = 1e-4f;

/**
 * @brief A pixel's absorbance moments: the moment-based OIT state (§5.6).
 *
 * Moment-based OIT (Münstermann et al. 2018) treats the transparent stack as an absorbing medium:
 * a fragment of opacity `a` at depth `z` absorbs `tau = -ln(1 - a)` over its slab, so the optical
 * depth along the ray is a finite measure on the depth axis. Its first power moments
 * `b_k = sum(tau_i * z_i^k)` are additive - no ordering, no atomics, no layers - and the
 * transmittance in front of a depth is `exp(-F(z))` with `F` that measure's cumulative
 * distribution, reconstructed from the moments by a moment match (see
 * @ref reconstructMomentAbsorbance). The colour half is a second additive pass into an
 * accumulation target, weighted by the reconstructed transmittance
 * (@ref momentFragmentContribution), and @ref resolveMomentTransmittance composites the two over
 * the opaque scene with the same energy renormalisation the weighted-blended tier uses.
 */
struct MomentTransmittanceBuffer {
	/// @brief `b_k = sum(tau_i * z_i^k)` for `k = 0..kMomentCount-1`; `b0` is the total absorbance.
	std::array<float, kMomentCount> moments { 0.0f, 0.0f, 0.0f, 0.0f };
};

/**
 * @brief The logarithmic depth warp the moments are taken in: `near -> -1`, `far -> +1`.
 * @param viewDepth View-space depth of the fragment.
 * @param nearPlane Near end of the transparent range (clamped to at least `1e-4`).
 * @param farPlane Far end; forced above @p nearPlane.
 * @return `2 * ln(clamp(depth, near, far) / near) / ln(far / near) - 1`.
 *
 * A log warp puts equal numbers of fragments in equal depth intervals whatever the scene's scale
 * - the same reason the cluster grid and the fog march have a logarithmic slice mode - and keeps
 * the moments in `[-1, 1]` where their powers neither overflow nor vanish. The shader twin is
 * `momentDepth` in `moment_emit.frag.hlsl` / `moment_composite.frag.hlsl`.
 */
[[nodiscard]] inline float momentDepth(float viewDepth, float nearPlane, float farPlane) noexcept
{
	const float near = std::max(nearPlane, 1e-4f);
	const float far = std::max(farPlane, near * 1.0001f);
	const float span = std::log(far / near);
	const float depth = std::clamp(viewDepth, near, far);
	const float t = span > 1e-6f ? std::log(depth / near) / span : 0.0f;
	return 2.0f * t - 1.0f;
}

/**
 * @brief The absorbance `-ln(1 - a)` one fragment contributes to the moments.
 * @param alpha The fragment's opacity, `[0, 1]`; clamped to @ref kMomentMaxCoverage.
 * @return The optical depth; `0` for zero opacity.
 */
[[nodiscard]] inline float momentAbsorbance(float alpha) noexcept
{
	const float coverage = std::min(Elv::Util::clamp01(alpha), kMomentMaxCoverage);
	return coverage > 0.0f ? -std::log(1.0f - coverage) : 0.0f;
}

/**
 * @brief Adds one fragment's absorbance moments (pass one of the moment tier).
 * @param buffer The pixel's moments.
 * @param alpha The fragment's opacity, `[0, 1]`.
 * @param depth Warped depth `z` in `[-1, 1]` from @ref momentDepth.
 *
 * Additive over fragments in any order - that is the whole point of the tier.
 */
inline void accumulateMomentTransmittance(MomentTransmittanceBuffer& buffer, float alpha,
float depth) noexcept
{
	const float absorbance = momentAbsorbance(alpha);
	if (absorbance <= 0.0f) {
		return;
	}
	float power = 1.0f;
	for (std::uint32_t index = 0u; index < kMomentCount; ++index) {
		buffer.moments[index] += absorbance * power;
		power *= depth;
	}
}

/**
 * @brief The cumulative absorbance `F(z)` in front of a depth, reconstructed from the moments.
 * @param buffer The pixel's moments.
 * @param depth Warped depth `z` in `[-1, 1]`.
 * @return The absorbance of every fragment nearer than @p depth.
 *
 * Four power moments determine a two-atom measure exactly: the atoms are the roots of the monic
 * orthogonal polynomial `z^2 + c1 z + c0` of the moment sequence (the 2x2 Hankel solve
 * `[b0 b1; b1 b2] [c0; c1] = -[b2; b3]`) and their weights reproduce `b0` and `b1`. A stack of
 * at most two fragments is therefore reconstructed *exactly*; a deeper stack is approximated by
 * its two dominant layers. When the moment sequence admits no real roots - more than two
 * fragments overlap into a wider distribution than two atoms can carry - the discriminant is
 * clamped to a double root at `-c1 / 2`. The shader twin is `momentReconstructTransmittance` in
 * `moment_composite.frag.hlsl`.
 */
[[nodiscard]] inline float reconstructMomentAbsorbance(const MomentTransmittanceBuffer& buffer,
float depth) noexcept
{
	const float b0 = buffer.moments[0];
	if (!(b0 > 1e-8f)) {
		return 0.0f;
	}
	const float b1 = buffer.moments[1];
	const float b2 = buffer.moments[2];
	const float b3 = buffer.moments[3];
	const float determinant = b0 * b2 - b1 * b1;
	float c0 = 0.0f;
	float c1 = 0.0f;
	if (std::fabs(determinant) > 1e-5f * std::max(b0 * b2, 1e-12f)) {
		c0 = (b1 * b3 - b2 * b2) / determinant;
		c1 = (b1 * b2 - b0 * b3) / determinant;
	} else {
		// A rank-one moment sequence is a single fragment: the polynomial is `(z - mean)^2`, a
		// double root at the fragment depth. The plain solve would put both atoms at the origin.
		const float mean = b1 / b0;
		c0 = mean * mean;
		c1 = -2.0f * mean;
	}
	const float discriminant = c1 * c1 - 4.0f * c0;
	float z1 = -0.5f * c1;
	float z2 = z1;
	if (discriminant > 0.0f) {
		const float root = std::sqrt(discriminant);
		z1 = 0.5f * (-c1 - root);
		z2 = 0.5f * (-c1 + root);
	}
	float w1 = 0.5f * b0;
	float w2 = 0.5f * b0;
	if (z2 - z1 > 1e-6f) {
		w1 = (b1 - b0 * z2) / (z1 - z2);
		w2 = b0 - w1;
	}
	w1 = std::max(w1, 0.0f);
	w2 = std::max(w2, 0.0f);
	float absorbance = 0.0f;
	if (z1 <= depth + kMomentDepthEpsilon) {
		absorbance += w1;
	}
	if (z2 <= depth + kMomentDepthEpsilon) {
		absorbance += w2;
	}
	return absorbance;
}

/**
 * @brief The transmittance in front of @p depth: `exp(-F(z))` from the moments.
 * @param buffer The pixel's moments.
 * @param depth Warped depth `z` in `[-1, 1]`.
 * @return A transmittance in `[0, 1]`; `1` in front of every fragment.
 */
[[nodiscard]] inline float reconstructMomentTransmittance(const MomentTransmittanceBuffer& buffer,
float depth) noexcept
{
	return std::exp(-reconstructMomentAbsorbance(buffer, depth));
}

/**
 * @brief The transmittance behind the whole stack: `exp(-b0)`.
 * @param buffer The pixel's moments.
 * @return The exact product of `(1 - alpha_i)` under the absorbance clamp; not reconstructed.
 */
[[nodiscard]] inline float momentTotalTransmittance(const MomentTransmittanceBuffer& buffer) noexcept
{
	return std::exp(-std::max(buffer.moments[0], 0.0f));
}

/**
 * @brief One fragment's colour contribution in the moment tier (pass two).
 * @param buffer The pixel's moments, already complete (pass one ran first).
 * @param colour Linear colour of the fragment.
 * @param alpha Its opacity, `[0, 1]`.
 * @param depth Warped depth `z` in `[-1, 1]`.
 * @return `(colour * alpha * T_before, alpha * T_before)` - the premultiplied colour and the weight
 *         the accumulation target adds.
 *
 * `F(z)` counts the fragment's own absorbance too (the moment target already holds every
 * fragment), so dividing the reconstructed transmittance by the fragment's own `(1 - alpha)`
 * brings it back to the transmittance *in front* of it - no depth comparison, no epsilon. With
 * at most two fragments the result is the exact sorted alpha blend.
 */
[[nodiscard]] inline glm::fvec4 momentFragmentContribution(const MomentTransmittanceBuffer& buffer,
const glm::fvec3& colour, float alpha, float depth) noexcept
{
	const float coverage = std::min(Elv::Util::clamp01(alpha), kMomentMaxCoverage);
	if (!(coverage > 0.0f) || !(buffer.moments[0] > 1e-8f)) {
		return glm::fvec4(0.0f);
	}
	const float behind = reconstructMomentTransmittance(buffer, depth);
	const float transmittance = behind / (1.0f - coverage);
	const float weight = coverage * transmittance;
	return glm::fvec4(colour * weight, weight);
}

/**
 * @brief Composites the moment tier over the opaque background.
 * @param background Linear opaque scene colour.
 * @param accumulated The colour accumulation: `rgb` the sum of
 *        @ref momentFragmentContribution colours, `a` the sum of their weights.
 * @param buffer The pixel's moments.
 * @return `(accumulated.rgb + background * T_total) / (accumulated.a + T_total)`.
 *
 * The division is the energy renormalisation of the weighted-blended tier: with an exact moment
 * match `accumulated.a + T_total` is `1` and the division is the identity, and where the two-atom
 * reconstruction misplaces a layer it keeps the total energy instead of brightening or darkening
 * the pixel. An empty pixel resolves to the background.
 */
[[nodiscard]] inline glm::fvec3 resolveMomentTransmittance(const glm::fvec3& background,
const glm::fvec4& accumulated, const MomentTransmittanceBuffer& buffer) noexcept
{
	const float total = momentTotalTransmittance(buffer);
	const float denominator = accumulated.a + total;
	if (!(denominator > 1e-6f)) {
		return background;
	}
	return (glm::fvec3(accumulated) + background * total) / denominator;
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

