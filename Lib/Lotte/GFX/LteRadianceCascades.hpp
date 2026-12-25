#ifndef LTERADIANCECASCADES_HPP
#define LTERADIANCECASCADES_HPP
/**
 * @file LteRadianceCascades.hpp
 * @brief The 2D radiance-cascade tier: interval algebra, the cascade ladder, a flatland CPU
 *        reference and the compute dispatch seam (`docs/graphics/RENDERING_ROADMAP.md` §5.5).
 *
 * @section lte_radiance_cascades_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the irradiance contract GI answers to | `Material::IrradianceField` (`Material/LteLighting.hpp`), `Material::IrradianceProbeGrid` | a second GI interface |
 * | GPU buffers, pipelines, dispatch | `ResourceFactory`, `Buffer`, `Lotte::ComputePipeline`, `CommandBuffer` | a compute wrapper |
 * | a compute-pass pattern | `Gfx::ProbeUpdatePass` (`GFX/LteProbeUpdate.hpp`) | a second recorder style |
 * | the storage-buffer layout of a compute stage | `Kld::StorageBufferBindingLayout`, set 3 | a struct-packing convention |
 *
 * ## What the tier is, and what it is not
 *
 * A *radiance cascade* stores, per probe, a **radiance interval** `L[a,b](p, w)`: the radiance a
 * ray sees over the range `[a, b]` plus the transmittance through it. Two operations make the
 * hierarchy work: @ref Lotte::Gfx::mergeRadianceIntervals (`L[a,c] = L[a,b] + T[a,b] * L[b,c]`,
 * `T[a,c] = T[a,b] * T[b,c]`) and the shift `L[a+x, b+x](p, w) = L[a, b](p + x w, w)` that turns
 * one traced interval into a longer one. Cascade `i` covers `[t_i, t_{i+1}]` with probe spacing
 * `dp_i = 2^i * dp_0` and angular resolution `Q_i = growth^i * Q_0`, so the probe count quarters per
 * level in 2D while the angular count grows, and the whole chain stays under `2 * M_0` texels.
 *
 * This is the **2D flatland** case - the roadmap's first target and the paper's own proof of
 * concept: a grid of emissive/opaque cells, probes on a 2D lattice, one angular fan per probe.
 * It is a *reference* that the compute pass transcribes; the 3D probe grid stays with
 * `IrradianceProbeGrid` and no part of this file claims to replace it.
 *
 * The numbers the paper leaves open are pinned here (see @ref Lotte::Gfx::RadianceCascadeSettings): cascade 0's
 * probe spacing and angular count, the per-level growth (the paper's `2`, the Radiant 2D
 * implementation's `4`), the range ladder (`span_i = baseRange * 2^i`) and the merge order
 * (near-to-far).
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <vector>

namespace Lotte {
namespace Gfx {

/**
 * @brief What a ray sees over one range `[a, b]`, plus the transmittance through it.
 *
 * `radiance` is the emission collected inside the interval (no occlusion of it by what is
 * beyond), `transmittance` the fraction of light from beyond the interval that survives it.
 * Merging near-to-far is the only combination the cascade needs.
 */
struct RadianceInterval {
	glm::fvec3 radiance { 0.0f };
	float transmittance = 1.0f;
};

/**
 * @brief Merges a near interval `[a, b]` with the far one `[b, c]`.
 * @param nearInterval What `[a, b]` sees.
 * @param farInterval What `[b, c]` sees.
 * @return `{ near.radiance + near.transmittance * far.radiance,
 *            near.transmittance * far.transmittance }`.
 */
[[nodiscard]] inline RadianceInterval mergeRadianceIntervals(const RadianceInterval& nearInterval,
		const RadianceInterval& farInterval) noexcept
{
	return RadianceInterval {
		nearInterval.radiance + nearInterval.transmittance * farInterval.radiance,
		nearInterval.transmittance * farInterval.transmittance
	};
}

/**
 * @brief The extend operation: merges an interval with the same interval shifted by its length.
 * @param interval What `[a, b]` sees from `p`.
 * @param shifted What `[a, b]` sees from `p + (b - a) * w` - i.e. `[b, 2b - a]` from `p`.
 * @return The merged interval over `[a, 2b - a]`.
 */
[[nodiscard]] inline RadianceInterval extendRadianceInterval(const RadianceInterval& interval,
		const RadianceInterval& shifted) noexcept
{
	return mergeRadianceIntervals(interval, shifted);
}

/** @brief Pins the parameters the paper leaves to the implementation. */
struct RadianceCascadeSettings {
	/** @brief Number of cascades in the chain; at least one. */
	std::uint32_t cascadeCount = 4;
	/** @brief Directions of cascade 0's angular fan; at least one. */
	std::uint32_t angularCount = 4;
	/** @brief Probe spacing of cascade 0 (`dp_0`); cascade `i` is `2^i` times coarser. */
	float probeSpacing = 128.0f;
	/** @brief Range of cascade 0 (`span_0`); cascade `i` spans `baseRange * 2^i`. */
	float baseRange = 64.0f;
	/**
	 * @brief Angular growth per cascade (`Q_i = angularCount * growth^i`).
	 *
	 * The paper's factor is 2; Radiant 2D used 4 and reported it looked better per unit cost.
	 * The ladder computes the counts, the CPU chain and the shader read the ladder - so the
	 * choice is one number here.
	 */
	float angularGrowth = 2.0f;
};

/** @brief One cascade of the ladder: what it covers, how finely, and how many texels it needs. */
struct RadianceCascadeLevel {
	/** @brief Probe spacing `dp_i`; cascade 0's spacing times `2^i`. */
	float probeSpacing = 0.0f;
	/** @brief Angular texels `Q_i` per probe. */
	std::uint32_t angularCount = 0;
	/** @brief Interval start `t_i`; cascade 0 starts at zero. */
	float rangeStart = 0.0f;
	/** @brief Interval end `t_{i+1}`. */
	float rangeEnd = 0.0f;
	/** @brief Probes along the field's x axis. */
	std::uint32_t probesX = 0;
	/** @brief Probes along the field's y axis. */
	std::uint32_t probesY = 0;

	/** @brief Probes in this cascade. */
	[[nodiscard]] std::uint32_t probes() const noexcept { return probesX * probesY; }
	/** @brief Intervals stored, `probes * angularCount`. */
	[[nodiscard]] std::uint32_t texels() const noexcept { return probesX * probesY * angularCount; }
};

/**
 * @brief Builds the cascade ladder for a field extent.
 * @param settings Cascade counts and the ladder's start values.
 * @param width Field width in cells; @param height Field height in cells.
 * @return One level per cascade, finest first.
 *
 * Level `i` has `probeSpacing = dp_0 * 2^i`, `angularCount = Q_0 * growth^i`,
 * `rangeStart = sum of the earlier spans`, `rangeEnd = rangeStart + span_0 * 2^i`, and
 * `probesX/Y = ceil(extent / probeSpacing)` (at least one probe per axis).
 */
[[nodiscard]] MH_LOTTE_API std::vector<RadianceCascadeLevel> radianceCascadeLadder(
		const RadianceCascadeSettings& settings, std::uint32_t width, std::uint32_t height);

/** @brief Texel accounting for a chain, and whether it stays inside the paper's memory bound. */
struct RadianceCascadeBudget {
	/** @brief Texels of cascade 0 (`M_0`). */
	std::uint32_t texels0 = 0;
	/** @brief Texels of every cascade together. */
	std::uint32_t totalTexels = 0;
	/** @brief `totalTexels / max(texels0, 1)`. */
	float ratio = 0.0f;
	/**
	 * @brief True when `totalTexels < 2 * texels0`.
	 *
	 * The paper's bound for the 2D case: probe count quarters per level while angular count
	 * grows, so `M_i ~ M_0 / 2^i` and the chain converges. A `growth` that overshoots breaks it,
	 * which is what this flag reports (not an error: the chain still runs).
	 */
	bool withinMemoryBound = false;
};

/** @brief Texel accounting for @p ladder; see @ref RadianceCascadeBudget. */
[[nodiscard]] MH_LOTTE_API RadianceCascadeBudget radianceCascadeBudget(
		const std::vector<RadianceCascadeLevel>& ladder);

/** @brief A 2D flatland field: per-cell emission and opacity. */
struct FlatlandRadianceField {
	std::uint32_t width = 0;
	std::uint32_t height = 0;
	/** @brief World size of one cell. */
	float cellSize = 1.0f;
	/** @brief Emission per cell, row-major `y * width + x`. */
	std::vector<glm::fvec3> emission;
	/** @brief Opacity per cell in `[0, 1]`; `1` blocks the ray completely. */
	std::vector<float> opacity;

	/** @brief An empty (vacuum) field of @p width x @p height cells. */
	[[nodiscard]] static FlatlandRadianceField create(std::uint32_t width, std::uint32_t height,
			float cellSize = 1.0f);
	/** @brief Sets one cell; out-of-range cells are ignored. */
	void setCell(std::uint32_t x, std::uint32_t y, const glm::fvec3& cellEmission,
			float cellOpacity);
	/** @brief Emission at a world position (nearest cell, vacuum outside). */
	[[nodiscard]] glm::fvec3 emissionAt(glm::vec2 position) const noexcept;
	/** @brief Opacity at a world position (nearest cell, `0` outside). */
	[[nodiscard]] float opacityAt(glm::vec2 position) const noexcept;
	/** @brief World extent `(width * cellSize, height * cellSize)`. */
	[[nodiscard]] glm::vec2 extent() const noexcept;
};

/**
 * @brief Traces one radiance interval through @p field.
 * @param field The flatland scene.
 * @param origin Where the ray starts.
 * @param direction Direction; normalized here, a zero vector returns the vacuum interval.
 * @param rangeStart Where the interval begins along the ray.
 * @param rangeLength How long it is.
 * @param steps Samples along the interval; at least one.
 * @return The interval: emission accumulated with the transmittance in front of it, and the
 *         product of `(1 - opacity)` over the samples.
 *
 * The step is `rangeLength / steps`, sampled at the midpoint of each segment (the cell the
 * segment centre falls in). A ray that has lost all transmittance stops early and keeps it at
 * zero. This is the interval's resolution knob: cascade 0 traces its whole span in one call.
 */
[[nodiscard]] MH_LOTTE_API RadianceInterval traceRadianceInterval(const FlatlandRadianceField& field,
		glm::vec2 origin, glm::vec2 direction, float rangeStart, float rangeLength,
		std::uint32_t steps);

/** @brief The built chain: one interval grid per cascade, plus the settings that made it. */
struct RadianceCascadeChain {
	RadianceCascadeSettings settings;
	std::vector<RadianceCascadeLevel> ladder;
	/** @brief `levels[i]` is level `i`'s grid: `((y * probesX + x) * angularCount + k)`. */
	std::vector<std::vector<RadianceInterval>> levels;
};

/**
 * @brief Builds every cascade of the chain from @p field (the CPU reference).
 *
 * Level 0 is traced: probe `(x, y)` sits at `((x + 0.5) * dp_0, (y + 0.5) * dp_0)` and each of its
 * `Q_0` directions is one @ref traceRadianceInterval over `[t_0, t_1]`, with `steps = angularCount`
 * samples so the reference's cost is documented by the settings.
 *
 * Level `i > 0` is derived, never traced: its interval `[t_i, t_{i+1}]` at probe `p` and direction
 * `w` is level `i - 1`'s interval sampled at `p + span_{i-1} * w` with direction `w` - the shift
 * `L[a+x, b+x](p, w) = L[a, b](p + x w, w)` - bilinearly interpolated in space over the four
 * surrounding probes of level `i - 1` and linearly between the two directions bracketing `w`.
 * Traced once, derived for the rest: that is the paper's "extend by shifting", and it is why the
 * chain's cost stays under twice cascade 0.
 */
[[nodiscard]] MH_LOTTE_API RadianceCascadeChain buildRadianceCascadeChain(
		const FlatlandRadianceField& field, const RadianceCascadeSettings& settings);

/**
 * @brief Samples one level's interval at a world position and an angle.
 * @param chain Chain from @ref buildRadianceCascadeChain.
 * @param level Level index; out of range returns the vacuum interval.
 * @param position World position.
 * @param angle Direction in radians; wrapped to `[0, 2 pi)`.
 * @return Bilinear in position (clamped to the level's probe grid), linear between the two
 *         neighbouring directions - the paper's "plain linear in space and direction".
 */
[[nodiscard]] MH_LOTTE_API RadianceInterval sampleRadianceCascade(
		const RadianceCascadeChain& chain, std::uint32_t level, glm::vec2 position, float angle);

/**
 * @brief Merges every cascade at a position and direction into the full-range interval.
 * @param chain Chain from @ref buildRadianceCascadeChain.
 * @param position World position.
 * @param angle Direction in radians.
 * @return `merge` of the levels in ladder order, each sampled at the position and angle - the
 *         read-out side of the merge relation:
 *         `L[0, t_n] = merge(L[0, t_1], merge(L[t_1, t_2], ...))`.
 */
[[nodiscard]] MH_LOTTE_API RadianceInterval mergeRadianceCascades(
		const RadianceCascadeChain& chain, glm::vec2 position, float angle);

/**
 * @brief The diffuse read-out: the merged interval's radiance averaged over cascade 0's fan.
 * @param chain Chain from @ref buildRadianceCascadeChain.
 * @param position World position.
 * @return Mean radiance over the `Q_0` directions of cascade 0, each direction merging the whole
 *         chain.
 *
 * Diffuse light is low-frequency, so the paper integrates cascade 0's few directions after
 * merging everything onto it rather than over every cascade's fan.
 */
[[nodiscard]] MH_LOTTE_API glm::fvec3 diffuseRadiance(const RadianceCascadeChain& chain,
		glm::vec2 position);

/**
 * @brief Records the 2D cascade passes into one storage buffer of `float4` intervals.
 *
 * Per interval the buffer holds `(radiance.rgb, transmittance)`; the chain's levels are packed in
 * ladder order, level 0 first. `radiance_cascade.comp` has two modes: `0` traces cascade 0 from
 * the field buffer (each probe and direction one raymarch), `1` derives a level from its
 * predecessor (the shift and bilinear sample of the reference) - one dispatch per level, so the
 * whole chain is @ref cascadeCount dispatches.
 */
class MH_LOTTE_API RadianceCascadePass {
public:
	RadianceCascadePass();
	~RadianceCascadePass();
	RadianceCascadePass(const RadianceCascadePass&) = delete;
	RadianceCascadePass& operator=(const RadianceCascadePass&) = delete;
	RadianceCascadePass(RadianceCascadePass&&) noexcept;
	RadianceCascadePass& operator=(RadianceCascadePass&&) noexcept;

	/**
	 * @brief Creates the pass, its field buffer and its interval buffer.
	 * @throws std::invalid_argument When the field is empty or the settings have no cascade.
	 */
	[[nodiscard]] static RadianceCascadePass create(ResourceFactory& factory,
			const FlatlandRadianceField& field, const RadianceCascadeSettings& settings);
	/** @brief True when the pipeline and both buffers exist. */
	[[nodiscard]] bool isValid() const noexcept { return pipeline_.id() != 0; }
	/** @brief Levels in this pass's ladder. */
	[[nodiscard]] std::uint32_t cascadeCount() const noexcept
	{
		return static_cast<std::uint32_t>(ladder_.size());
	}
	/** @brief Total intervals stored in @ref cascadeBuffer. */
	[[nodiscard]] std::uint32_t cascadeTexels() const noexcept { return totalTexels_; }
	/** @brief The ladder the pass was created with. */
	[[nodiscard]] const std::vector<RadianceCascadeLevel>& ladder() const noexcept
	{
		return ladder_;
	}
	/** @brief The storage buffer of `float4` intervals the passes write. */
	[[nodiscard]] Kld::HandleId cascadeBuffer() const noexcept { return cascade_.id(); }
	/** @brief Records @ref cascadeCount compute dispatches: trace level 0, then merge the rest. */
	void record(CommandBuffer& commands);

private:
	ResourceFactory* factory_ = nullptr;
	std::uint32_t totalTexels_ = 0;
	std::uint32_t fieldWidth_ = 0;
	std::uint32_t fieldHeight_ = 0;
	std::vector<RadianceCascadeLevel> ladder_;
	Lotte::ComputePipeline pipeline_;
	Buffer field_;
	Buffer cascade_;
	Buffer uniforms_;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTERADIANCECASCADES_HPP
