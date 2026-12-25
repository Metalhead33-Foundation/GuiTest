#ifndef LTERADIANCECASCADES_HPP
#define LTERADIANCECASCADES_HPP
/**
 * @file LteRadianceCascades.hpp
 * @brief The radiance-cascade tiers - flatland (2D) and volume (3D): interval algebra, the
 *        cascade ladder, CPU references and the compute dispatch seam
 *        (`docs/graphics/RENDERING_ROADMAP.md` §5.5).
 *
 * @section lte_radiance_cascades_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the irradiance contract GI answers to | `Material::IrradianceField` (`Material/LteLighting.hpp`), `Material::IrradianceProbeGrid` | a second GI interface |
 * | GPU buffers, pipelines, dispatch | `ResourceFactory`, `Buffer`, `Lotte::ComputePipeline`, `CommandBuffer` | a compute wrapper |
 * | a compute-pass pattern | `Gfx::ProbeUpdatePass` (`GFX/LteProbeUpdate.hpp`) | a second recorder style |
 * | the storage-buffer layout of a compute stage | `Kld::StorageBufferBindingLayout`, set 3 | a struct-packing convention |
 * | the volume domain's angular grid | `Material::cubemapFaceUv`/`cubemapFaceDirection` (`Material/LteEnvironment.hpp`), the CPU twins of `ibl_common.hlsl` | a second direction-to-grid rule (an octahedral encoder would be one) |
 * | the volume producer's boxes | `Elv::Util::Aabb` (`Elvavena/Util/Math/ElvBounds.hpp`) | a second bounds type |
 * | the consumer side | `Material::IrradianceField` - `CascadeIrradianceField` implements it | a cascade-only consumer contract |
 * | the specular read-out | `mergeRadianceIntervals` over a prefix of the ladder | a second cone integrator |
 * | temporal reuse | `glm::mix` per interval (`blendRadianceCascades`) | a reprojection matrix - a world-space cascade has no camera in its indices |
 * | the shader read-out | `radiance_cascade.hlsl` + `ForwardPass::setCascadeBuffer`, answering the same ambient term the probe grid answers | a second ambient path in the forward shader |
 *
 * ## What the tiers are, and what they are not
 *
 * A *radiance cascade* stores, per probe, a **radiance interval** `L[a,b](p, w)`: the radiance a
 * ray sees over the range `[a, b]` plus the transmittance through it. Two operations make the
 * hierarchy work: @ref Lotte::Gfx::mergeRadianceIntervals (`L[a,c] = L[a,b] + T[a,b] * L[b,c]`,
 * `T[a,c] = T[a,b] * T[b,c]`) and the shift `L[a+x, b+x](p, w) = L[a, b](p + x w, w)` that turns
 * one traced interval into a longer one. Cascade `i` covers `[t_i, t_{i+1}]` with probe spacing
 * `dp_i = 2^i * dp_0` and angular resolution `Q_i = growth^i * Q_0`, so the probes quarter per
 * level in flatland and eighth per level in a volume while the angular resolution grows, and the
 * chain stays under `2 * M_0` texels either way.
 *
 * Two domains, one ladder and one algebra (@ref Lotte::Gfx::RadianceCascadeDomain):
 *
 * - **Flatland (2D)** - the roadmap's first target and the paper's own proof of concept: a grid
 *   of emissive/opaque cells, probes on a 2D lattice, one angular fan of `Q_i` directions per
 *   probe (`FlatlandRadianceField`, the `glm::vec2`/`float` overloads, `radiance_cascade.comp`).
 * - **Volume (3D)** - the paper's world-space case: `VoxelRadianceField`, probes on a 3D lattice,
 *   and a **cube-map direction grid** of `6 * Q_i^2` intervals per probe in the tree's own face
 *   convention (`VoxelRadianceField`'s `glm::vec3` overloads, `radiance_cascade3d.comp`). This is a
 *   probe lattice with angular maps, *not* voxel cone tracing or a voxelised GI volume: no
 *   voxelisation pass runs and nothing traverses a volume per pixel. The study ruled that route
 *   out for large worlds.
 *
 * Both are *references* the compute passes transcribe. The irradiance probe grid
 * (`Material::IrradianceProbeGrid`, `GFX/LteProbeUpdate`) stays the shipped GI path - the 3D
 * cascade is a second, denser form of the same idea (position + direction instead of L2 SH per
 * probe), and no part of this file claims to replace it.
 *
 * ## What feeds a chain, and what reads it
 *
 * - **Producer**: `voxeliseRadianceVolume` rasterises scene boxes (`Elv::Util::Aabb` plus emission
 *   and opacity) into a `VoxelRadianceField`, and `flatlandRadianceFieldAt` slices a layer for the
 *   2D tier, so neither tier has to be authored voxel by voxel. The **screen-space producer** goes
 *   the other way: `traceScreenRadianceInterval` / `buildScreenRadianceChain` (CPU) and
 *   `RadianceCascadeProducerPass` over `radiance_cascade_producer.comp` (GPU) trace cascade 0
 *   against the rendered depth and emission buffers - one invocation per (probe, cube-map texel),
 *   the hit rule "first sample at or behind the recorded surface" - and derive the rest through
 *   `RadianceCascadePass::recordDerived`. What the emission buffer holds is the caller's call: the
 *   lit scene colour double counts the direct light, an emissive-only target does not.
 * - **Read-outs**: `mergeRadianceCascades` at a direction, `diffuseRadiance` (the L0 band),
 *   `specularRadiance` (the cone prefix `0..radianceCascadeConeLevel`), `CascadeIrradianceField`,
 *   which answers the `Material::IrradianceField` seam so a caller that takes a probe grid can be
 *   handed a cascade, and - for a shader - `radianceCascadeReadout(ladder)`, the 48-byte ladder
 *   descriptor `radiance_cascade.hlsl`'s `CascadeLevelInfo` mirrors. `ForwardPass::setCascadeBuffer`
 *   binds it and the interval buffer at set 3 slots 7 and 8; `lambert.frag`'s ambient term reads
 *   the cascade ahead of the probe grid.
 * - **Cost**: `radianceCascadeCost` reports what one frame's dispatches, invocations, samples and
 *   bytes are, from the ladder and the trace settings alone - the denominator §5.5 asks for.
 * - **Temporal reuse**: `blendRadianceCascades` (and the pass's `RadianceCascadeTemporal`) mixes the
 *   previous frame's chain in. No camera reprojection is involved because the probes are in the
 *   world.
 *
 * The numbers the paper leaves open are pinned here (see @ref Lotte::Gfx::RadianceCascadeSettings):
 * cascade 0's probe spacing and angular count, the per-level growth (the paper's `2`, the Radiant
 * 2D implementation's `4`), the range ladder (`span_i = baseRange * 2^i`), the merge order
 * (near-to-far) and the cone rule (@ref Lotte::Gfx::radianceCascadeConeLevel).
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/Material/LteEnvironment.hpp>
#include <Lotte/Material/LteLighting.hpp>
#include <Elvavena/Util/Math/ElvBounds.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <span>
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

/**
 * @brief Which space a cascade chain resolves.
 *
 * The paper's two-dimensionality budget (its §2.5) is the reason these are the two: a flatland
 * lattice quarters its probes per level while the angular fan doubles (`M_i ~ M_0 / 2^i`), and a
 * 3D lattice eighths its probes while the cube-map grid quadruples (`M_i ~ M_0 / 2^i` again).
 */
enum class RadianceCascadeDomain : std::uint8_t {
	/** 2D: probes on a flatland lattice, one angular fan of `angularCount` directions each. */
	Flatland,
	/** 3D: probes on a voxel lattice, one cube-map direction grid (`6 * angularCount^2`) each. */
	Volume
};

/** @brief Pins the parameters the paper leaves to the implementation. */
struct RadianceCascadeSettings {
	/** @brief Number of cascades in the chain; at least one. */
	std::uint32_t cascadeCount = 4;
	/**
	 * @brief Angular resolution of cascade 0.
	 *
	 * In the flatland domain it is the number of directions of the probe's fan; in the volume
	 * domain it is the edge length of each cube face of the probe's direction map, so a probe
	 * carries `6 * angularCount^2` intervals. Either way cascade `i` multiplies it by
	 * `angularGrowth^i`.
	 */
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
	/**
	 * @brief Which space the ladder is built in: a flatland field or a voxel volume.
	 *
	 * `Flatland` is every earlier 2D contract: a 2D probe lattice with one fan of directions per
	 * probe. `Volume` is the paper's 3D world-space case: a 3D probe lattice whose probes each
	 * carry a cube-map direction grid (`6 * angularCount^2`), so the chain resolves direction as
	 * well as position. See @ref Lotte::Gfx::RadianceCascadeLevel::directionsPerProbe.
	 */
	RadianceCascadeDomain domain = RadianceCascadeDomain::Flatland;
};

/** @brief One cascade of the ladder: what it covers, how finely, and how many texels it needs. */
struct RadianceCascadeLevel {
	/** @brief Domain the level was built for (@ref RadianceCascadeDomain). */
	RadianceCascadeDomain domain = RadianceCascadeDomain::Flatland;
	/** @brief Probe spacing `dp_i`; cascade 0's spacing times `2^i`. */
	float probeSpacing = 0.0f;
	/** @brief Angular resolution `Q_i` per probe: fan directions (flatland) or face edge (volume). */
	std::uint32_t angularCount = 0;
	/** @brief Interval start `t_i`; cascade 0 starts at zero. */
	float rangeStart = 0.0f;
	/** @brief Interval end `t_{i+1}`. */
	float rangeEnd = 0.0f;
	/** @brief Probes along the field's x axis. */
	std::uint32_t probesX = 0;
	/** @brief Probes along the field's y axis. */
	std::uint32_t probesY = 0;
	/** @brief Probes along the field's z axis; `1` in the flatland domain. */
	std::uint32_t probesZ = 1;

	/** @brief Probes in this cascade. */
	[[nodiscard]] std::uint32_t probes() const noexcept { return probesX * probesY * probesZ; }
	/**
	 * @brief Intervals one probe carries.
	 *
	 * Flatland: one per fan direction (`angularCount`). Volume: one per cube-map texel, six faces
	 * of `angularCount` x `angularCount`.
	 */
	[[nodiscard]] std::uint32_t directionsPerProbe() const noexcept
	{
		return domain == RadianceCascadeDomain::Volume
			? 6u * angularCount * angularCount : angularCount;
	}
	/** @brief Intervals stored, `probes() * directionsPerProbe()`. */
	[[nodiscard]] std::uint32_t texels() const noexcept
	{
		return probes() * directionsPerProbe();
	}
};

/**
 * @brief Builds the cascade ladder for a field extent.
 * @param settings Cascade counts, the ladder's start values and the domain.
 * @param width Field width in cells; @param height Field height in cells.
 * @param depth Field depth in cells; `1` for the flatland domain (ignored there).
 * @return One level per cascade, finest first.
 *
 * Level `i` has `probeSpacing = dp_0 * 2^i`, `angularCount = Q_0 * growth^i`,
 * `rangeStart = sum of the earlier spans`, `rangeEnd = rangeStart + span_0 * 2^i`, and
 * `probesX/Y/Z = ceil(extent / probeSpacing)` (at least one probe per axis, `probesZ = 1` in the
 * flatland domain). The texel count per level follows @ref RadianceCascadeLevel::texels.
 */
[[nodiscard]] MH_LOTTE_API std::vector<RadianceCascadeLevel> radianceCascadeLadder(
		const RadianceCascadeSettings& settings, std::uint32_t width, std::uint32_t height,
		std::uint32_t depth = 1u);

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
	 * The paper's bound for either domain: probes quarter (flatland) or eighth (volume) per level
	 * while the angular resolution grows, so `M_i ~ M_0 / 2^i` and the chain converges. A `growth`
	 * that overshoots breaks it - every level then costs `M_0` or more - which is what this flag
	 * reports (not an error: the chain still runs).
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
	/**
	 * @brief `levels[i]` is level `i`'s grid, `probes() * directionsPerProbe()` intervals.
	 *
	 * Flatland: `((y * probesX + x) * angularCount + k)`, `k` walking the fan. Volume:
	 * `(probe * directionsPerProbe()) + (face * angularCount + ty) * angularCount + tx`, `probe`
	 * being `(z * probesY + y) * probesX + x` and the texel index the cube-map one. The two
	 * builders set `settings.domain` from the field they were given.
	 */
	std::vector<std::vector<RadianceInterval>> levels;
};

/**
 * @brief Builds every cascade of the chain from @p field (the CPU reference, flatland).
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
 * @brief A 3D voxel radiance field: per-voxel emission and opacity (the 3D twin of the flatland
 *        field).
 *
 * The 2D field and this one are separate types on purpose: the sampling API takes a `glm::vec2`
 * and a `glm::vec3` respectively, and one type cannot answer both without a name for each
 * dimension. The cell contract is the same - emission in front of each cell's `1 - opacity`,
 * nearest cell, vacuum outside the extent - so the trace, the chain and the read-out share their
 * interval algebra and ladder with the flatland tier.
 */
struct VoxelRadianceField {
	std::uint32_t width = 0;
	std::uint32_t height = 0;
	std::uint32_t depth = 0;
	/** @brief World size of one voxel. */
	float cellSize = 1.0f;
	/** @brief Emission per voxel, row-major `(z * height + y) * width + x`. */
	std::vector<glm::fvec3> emission;
	/** @brief Opacity per voxel in `[0, 1]`; `1` blocks the ray completely. */
	std::vector<float> opacity;

	/** @brief An empty (vacuum) volume of @p width x @p height x @p depth voxels. */
	[[nodiscard]] static VoxelRadianceField create(std::uint32_t width, std::uint32_t height,
			std::uint32_t depth, float cellSize = 1.0f);
	/** @brief Sets one voxel; out-of-range voxels are ignored. */
	void setCell(std::uint32_t x, std::uint32_t y, std::uint32_t z,
			const glm::fvec3& cellEmission, float cellOpacity);
	/** @brief Emission at a world position (nearest voxel, vacuum outside). */
	[[nodiscard]] glm::fvec3 emissionAt(glm::vec3 position) const noexcept;
	/** @brief Opacity at a world position (nearest voxel, `0` outside). */
	[[nodiscard]] float opacityAt(glm::vec3 position) const noexcept;
	/** @brief World extent `(width, height, depth) * cellSize`. */
	[[nodiscard]] glm::vec3 extent() const noexcept;
};

/**
 * @brief Traces one radiance interval through a volume.
 * @param field The voxel scene.
 * @param origin Where the ray starts.
 * @param direction Direction; normalized here, a zero vector returns the vacuum interval.
 * @param rangeStart Where the interval begins along the ray.
 * @param rangeLength How long it is.
 * @param steps Samples along the interval; at least one.
 * @return The interval: emission accumulated with the transmittance in front of it, and the
 *         product of `(1 - opacity)` over the samples.
 *
 * The 3D twin of the flatland trace: the same midpoint march and early out at zero transmittance,
 * over nearest-voxel samples.
 */
[[nodiscard]] MH_LOTTE_API RadianceInterval traceRadianceInterval(const VoxelRadianceField& field,
		glm::vec3 origin, glm::vec3 direction, float rangeStart, float rangeLength,
		std::uint32_t steps);

/**
 * @brief Builds every cascade of a volume chain from @p field (the CPU reference, 3D).
 *
 * Level 0 is traced: probe `(x, y, z)` sits at `((x + 0.5), (y + 0.5), (z + 0.5)) * dp_0` and each
 * of its `6 * Q_0^2` cube-map texels is one @ref traceRadianceInterval along the texel's
 * direction (the tree's own cube-face convention, `Material::cubemapFaceUv` /
 * `cubemapFaceDirection`, so the angular grid is the one the environment and the IBL prefilter
 * already use), with `steps = angularCount` samples.
 *
 * Level `i > 0` is derived, never traced: its interval `[t_i, t_{i+1}]` at probe `p` and
 * direction `w` is level `i - 1`'s interval sampled at `p + span_{i-1} * w` with direction `w` -
 * trilinearly in space over the eight surrounding probes and bilinearly inside the cube face.
 * The ladder's probes eighth per level while the face edge doubles, which is the paper's
 * `M_i ~ M_0 / 2^i` for the 3D world-space case.
 */
[[nodiscard]] MH_LOTTE_API RadianceCascadeChain buildRadianceCascadeChain(
		const VoxelRadianceField& field, const RadianceCascadeSettings& settings);

/**
 * @brief Samples one level of a volume chain at a world position and a direction.
 * @param chain Chain from the volume @ref buildRadianceCascadeChain.
 * @param level Level index; out of range returns the vacuum interval.
 * @param position World position.
 * @param direction Direction; normalized here, a zero direction returns the vacuum interval.
 * @return Trilinear in position (clamped to the level's probe lattice), bilinear inside the cube
 *         face that @ref Lotte::Material::cubemapFaceUv picks for @p direction, with the face's
 *         border clamped (the same per-face rule `Material::sampleCubemap` uses).
 */
[[nodiscard]] MH_LOTTE_API RadianceInterval sampleRadianceCascade(
		const RadianceCascadeChain& chain, std::uint32_t level, glm::vec3 position,
		glm::vec3 direction);

/**
 * @brief Merges every cascade of a volume chain at a position and direction.
 * @param chain Chain from the volume @ref buildRadianceCascadeChain.
 * @param position World position.
 * @param direction Direction; normalized here.
 * @return `merge` of the levels in ladder order, each sampled at the position and direction.
 */
[[nodiscard]] MH_LOTTE_API RadianceInterval mergeRadianceCascades(
		const RadianceCascadeChain& chain, glm::vec3 position, glm::vec3 direction);

/**
 * @brief The volume diffuse read-out: the merged radiance averaged over the six axis directions.
 * @param chain Chain from the volume @ref buildRadianceCascadeChain.
 * @param position World position.
 * @return Mean radiance over `+X,-X,+Y,-Y,+Z,-Z`, each direction merging the whole chain.
 *
 * The six axis directions are the six cube-face centres: equal solid angle, so the mean is the
 * sphere's L0 band of the cascade's radiance field - the volume counterpart of the flatland
 * fan mean.
 */
[[nodiscard]] MH_LOTTE_API glm::fvec3 diffuseRadiance(const RadianceCascadeChain& chain,
		glm::vec3 position);

/**
 * @brief The angular width of one direction texel of a level, in radians.
 *
 * Flatland: the fan's spacing `2 pi / Q_i`. Volume: a cube face spans `pi / 2` across its edge, so
 * a face of `Q_i` texels gives `(pi / 2) / Q_i`. This is the number the specular cone query
 * compares a lobe against; it shrinks as `Q_i` grows.
 */
[[nodiscard]] MH_LOTTE_API float radianceCascadeTexelAngle(
		const RadianceCascadeLevel& level) noexcept;

/**
 * @brief The cascade a specular cone query stops at.
 * @param chain Chain from either builder; an empty chain returns `0`.
 * @param coneWidth Full angular width of the specular lobe, in radians; clamped to `[0, pi]`.
 * @return The finest level index whose texel angle fits inside @p coneWidth, i.e. the coarsest
 *         cascade that still resolves the cone; when no level resolves it, the last level.
 *
 * The read-out merges levels `0..returned`: the finer levels are narrower than the cone and
 * sharpen the near intervals, and the query stops at the first cascade that fits because a
 * coarser cascade's texels are wider than the cone and would smear the reflection past its own
 * lobe. The consequence is the paper's specular trade-off: a narrow cone (a mirror) fits only
 * the finest cascades, so it reaches only as far as they do - it merges the whole ladder when the
 * cone is narrower than the finest texel - while a wide lobe is answered by fewer cascades and
 * therefore sees less far.
 */
[[nodiscard]] MH_LOTTE_API std::uint32_t radianceCascadeConeLevel(const RadianceCascadeChain& chain,
		float coneWidth) noexcept;

/**
 * @brief The specular read-out (flatland): the merge of levels `0..coneLevel` at an angle.
 * @param chain Chain from @ref buildRadianceCascadeChain (flatland).
 * @param position World position.
 * @param angle Direction in radians.
 * @param coneWidth Full angular width of the lobe in radians; see @ref radianceCascadeConeLevel.
 * @return `merge` of the sampled levels in ladder order - the same relation the diffuse read-out
 *         uses, over the prefix the cone admits instead of the whole ladder.
 */
[[nodiscard]] MH_LOTTE_API RadianceInterval specularRadiance(const RadianceCascadeChain& chain,
		glm::vec2 position, float angle, float coneWidth);

/**
 * @brief The specular read-out (volume): the merge of levels `0..coneLevel` at a direction.
 * @param chain Chain from the volume @ref buildRadianceCascadeChain.
 * @param position World position.
 * @param direction Cone centre; normalized here, a zero direction returns the vacuum interval.
 * @param coneWidth Full angular width of the lobe in radians; see @ref radianceCascadeConeLevel.
 * @return `merge` of the sampled levels in ladder order over the cone's prefix.
 */
[[nodiscard]] MH_LOTTE_API RadianceInterval specularRadiance(const RadianceCascadeChain& chain,
		glm::vec3 position, glm::vec3 direction, float coneWidth);

/**
 * @brief Blends a chain with the previous frame's chain: the temporal rule.
 * @param previous Last frame's chain, same ladder as @p current.
 * @param current This frame's chain.
 * @param alpha Weight of @p current in `[0, 1]`; `1` is "no history", `0` is "history only".
 * @return A chain whose every interval is `mix(previous, current, alpha)`, both radiance and
 *         transmittance; @p current itself when the ladders differ or @p alpha is `1`.
 *
 * A world-space cascade needs no camera reprojection: the probes sit in the world, so last frame's
 * chain is valid this frame wherever the field did not change - the temporal step is a blend, not
 * a reprojection (a screen-space tier is the one that reprojects). The GPU twin is the compute
 * passes' mode 2, which writes the blend and keeps it as the next frame's history.
 */
[[nodiscard]] MH_LOTTE_API RadianceCascadeChain blendRadianceCascades(
		const RadianceCascadeChain& previous, const RadianceCascadeChain& current, float alpha);

/**
 * @brief Temporal reuse settings for @ref RadianceCascadePass - the GPU twin of
 *        @ref blendRadianceCascades.
 *
 * When `enabled`, the pass keeps a history buffer of the chain's interval count, allocates the
 * `radiance_cascade_temporal.comp` pipeline, and records one extra dispatch after the ladder:
 * `blended = mix(history, current, blend)` written to both the chain buffer and the history, so
 * the next frame reads this frame's result as its history. Off by default: a pass that does not
 * ask for it records exactly the dispatches it always did.
 */
struct RadianceCascadeTemporal {
	/** @brief Keeps a history buffer and records the blend dispatch. */
	bool enabled = false;
	/** @brief Weight of the current frame in `[0, 1]`; `1` discards the history for that frame. */
	float blend = 0.1f;
};

/**
 * @brief What one frame of a chain costs: dispatches, invocations, samples and bytes.
 *
 * The deterministic half of §5.5's "GI costs a frame" question: the numbers follow from the ladder
 * and the trace settings alone. Level 0's texels each march `steps = max(1, angularCount)` field
 * samples; every higher level's texel reads the previous level `corners` times (`2 x 2` probes x
 * `2` fan directions = 8 in flatland, `2 x 2 x 2` probes x `2 x 2` face texels = 32 in a volume);
 * every texel of every level is written once; an interval and a field cell are 16 bytes each.
 */
struct RadianceCascadeCost {
	/// @brief Compute dispatches for the chain: one per cascade.
	std::uint32_t dispatches = 0;
	/// @brief Invocations of cascade 0's trace (`M_0`).
	std::uint32_t traceInvocations = 0;
	/// @brief Invocations of the derived cascades (`total - M_0`).
	std::uint32_t deriveInvocations = 0;
	/// @brief Field samples the trace mode takes (`traceInvocations * steps`).
	std::uint32_t traceSamples = 0;
	/// @brief Interval reads the derive mode takes (`deriveInvocations * corners`).
	std::uint32_t deriveReads = 0;
	/// @brief Interval writes (`totalTexels`).
	std::uint32_t intervalWrites = 0;
	/// @brief Bytes the chain's interval buffer occupies.
	std::uint64_t cascadeBytes = 0;
	/// @brief Bytes the field buffer occupies.
	std::uint64_t fieldBytes = 0;
	/// @brief Bytes moved per frame: writes + field samples + derive reads, 16 bytes each.
	std::uint64_t trafficBytes = 0;
};

/** @brief What one frame of @p ladder costs; see @ref RadianceCascadeCost. */
[[nodiscard]] MH_LOTTE_API RadianceCascadeCost radianceCascadeCost(
		const std::vector<RadianceCascadeLevel>& ladder, const RadianceCascadeSettings& settings,
		std::uint32_t fieldCells);

/**
 * @brief One scene box the volume producer rasterises: an occluder, an emitter, or both.
 *
 * `bounds` is the box in world space - what a scene instance's `Elv::Util::Aabb` already is - and
 * `emission`/`opacity` are the two numbers the voxel trace needs per cell.
 */
struct RadianceVolumeSource {
	Elv::Util::Aabb bounds;
	/** @brief Emission the box adds to every voxel whose centre it covers. */
	glm::vec3 emission { 0.0f };
	/** @brief Opacity in `[0, 1]`; overlapping boxes keep the strongest occluder. */
	float opacity = 0.0f;
};

/**
 * @brief The volume producer: rasterises scene boxes into a @ref VoxelRadianceField.
 * @param extent World size the field covers, measured from the world origin - a
 *        `VoxelRadianceField` has no origin of its own, its cell `(i, j, k)` sits at
 *        `((i, j, k) + 0.5) * cellSize`, so a scene volume that starts elsewhere is translated by
 *        the caller before it is rasterised.
 * @param cellSize World size of one voxel; the field is `ceil(extent / cellSize)` per axis (at
 *        least one voxel per axis, so a flat extent still produces a field).
 * @param sources Boxes to rasterise, in the field's own space; a voxel whose centre falls inside a
 *        box (inclusive on both corners) adds that box's emission and takes the larger of its
 *        opacity and the voxel's.
 * @return The field; vacuum where no box covers a voxel centre, or an empty field when the extent
 *         is not positive.
 *
 * This is the world-space producer the 3D tier was missing: the field comes from scene data
 * (instance bounds plus their emission and opacity) instead of being authored voxel by voxel. The
 * voxel-centre test is the same nearest-cell sampling the trace does, so a producer and a
 * hand-built field of the same scene agree on every decision the trace makes. A screen-space
 * producer - marching the forward pass's depth/emissive buffer from the camera - is still open:
 * it needs the camera and the depth target, which a `VoxelRadianceField` does not carry.
 */
[[nodiscard]] MH_LOTTE_API VoxelRadianceField voxeliseRadianceVolume(const glm::vec3& extent,
		float cellSize, std::span<const RadianceVolumeSource> sources);

/**
 * @brief The flatland slice of a volume: layer @p z of @p field as a @ref FlatlandRadianceField.
 * @param field Volume to slice.
 * @param z Layer index; out of range returns an empty field.
 * @return `width x height` cells at @p z, same `cellSize`, same emission and opacity per cell.
 *
 * Lets the 2D tier be driven by the same scene data the 3D tier is: slice a produced volume and
 * the flatland chain sees that layer.
 */
[[nodiscard]] MH_LOTTE_API FlatlandRadianceField flatlandRadianceFieldAt(
		const VoxelRadianceField& field, std::uint32_t z);

/**
 * @brief The screen-space scene the producer marches: a depth buffer and a linear emission buffer,
 *        plus the camera that maps between them and the world.
 *
 * The CPU twin of what the producer shader binds: `depth` is the normalized `[0, 1]` depth every
 * backend's depth target holds (after `Gfx::depthToViewSpace` / the sampled `sceneDepth`),
 * `emission` the linear colour the ray collects when it reaches a surface, and the two matrices the
 * **canonical** (y-up, `[0, 1]`-depth) pair `Gfx::Camera::canonicalViewProjection()` and its
 * inverse - the same convention `ScreenSpaceReflectionPass` marches with. Pixels are row-major
 * `y * width + x` from the top-left corner.
 */
struct ScreenRadianceScene {
	std::uint32_t width = 0;
	std::uint32_t height = 0;
	/** @brief Normalized depth per pixel, `0` at the near plane and `1` at the far plane. */
	std::vector<float> depth;
	/** @brief Linear emission (radiance) per pixel; an empty buffer reads as black. */
	std::vector<glm::fvec3> emission;
	/** @brief Canonical view-projection: world -> clip. */
	glm::mat4 viewProjection { 1.0f };
	/** @brief Its inverse: clip -> world. */
	glm::mat4 inverseViewProjection { 1.0f };
	/** @brief Eye position, world space. */
	glm::vec3 cameraPosition { 0.0f };
};

/** @brief What the screen-space march needs to know: samples per interval and the hit tolerance. */
struct ScreenRadianceTrace {
	/** @brief Samples along an interval; at least one. */
	std::uint32_t steps = 8;
	/** @brief Normalized-depth slack before a sample counts as behind the recorded surface. */
	float tolerance = 0.02f;
};

/**
 * @brief Traces one radiance interval against a screen-space scene: the producer's CPU twin.
 * @param scene Depth and emission buffers plus the camera.
 * @param origin Where the ray starts, world space.
 * @param direction Direction; normalized here, a zero vector returns the vacuum interval.
 * @param rangeStart Where the interval begins along the ray.
 * @param rangeLength How long it is.
 * @param trace Samples per interval and the hit tolerance.
 * @return The interval: the emission of the first surface the ray reaches, plus the transmittance
 *         through the interval (`1` when no sample reached a surface).
 *
 * A sample is `origin + direction * (rangeStart + (i + 0.5) * step)`. It is projected with
 * `viewProjection`; a sample outside the frustum, or in front of the recorded depth by more than
 * `tolerance`, is empty space and the march continues. The first sample at or behind the recorded
 * surface is a hit: its pixel's emission is added with the transmittance in front of it, the
 * transmittance becomes zero and the march stops. That is the screen-space counterpart of
 * `traceRadianceInterval`'s "emission in front of the cell that occludes it", and like it the
 * result is a `RadianceInterval` so the same ladder, derive, merge and read-out apply.
 */
[[nodiscard]] MH_LOTTE_API RadianceInterval traceScreenRadianceInterval(
		const ScreenRadianceScene& scene, glm::vec3 origin, glm::vec3 direction,
		float rangeStart, float rangeLength, const ScreenRadianceTrace& trace);

/**
 * @brief Builds a volume chain whose level 0 is traced against a screen-space scene.
 * @param scene The depth and emission buffers to march.
 * @param extent World size the cascade covers from the origin; the ladder's probes are
 *        `ceil(extent / probeSpacing)` per axis, exactly as they are for a voxel field.
 * @param settings Cascade counts and ladder start values (`domain` is forced to `Volume`).
 * @param trace Samples per interval and the hit tolerance.
 * @return The chain: level 0 traced through @p scene by @ref traceScreenRadianceInterval, every
 *         higher level derived from the level before it by the paper's shift - the same ladder,
 *         layout and derive as the voxel builder, without a voxel field.
 *
 * This is the producer's reference: the chain layout, the derive and every read-out are the ones
 * the voxel tier already uses.
 */
[[nodiscard]] MH_LOTTE_API RadianceCascadeChain buildScreenRadianceChain(
		const ScreenRadianceScene& scene, const glm::vec3& extent,
		const RadianceCascadeSettings& settings, const ScreenRadianceTrace& trace);

/**
 * @brief The radiance-cascade chain as the `Material::IrradianceField` seam (§5.5, §10).
 *
 * `irradiance(position, normal)` answers the contract `shadeIrradiance` and the forward pass's
 * ambient term call: the cosine-weighted mean of the merged chain over the six cube-face axes,
 * normalised by the weights (`sum(max(n . axis, 0) * L(axis)) / sum(max(n . axis, 0))`). A
 * uniform environment of radiance `L` therefore answers exactly `L` - the convention
 * `shadePbr` states ("the ambient term stands in for the integral over a uniform environment,
 * without a `1/pi`") - and a degenerate normal falls back to @ref meanRadiance.
 *
 * This is the CPU side of the wiring: a caller that takes an `IrradianceField` (a light probe
 * lookup, a material preview, a test fixture) can be handed a 3D cascade instead of a probe grid.
 * The forward shader's storage-buffer binding still reads the probe grid; a shader read-out of
 * the cascade buffer is not built - see the roadmap's §5.5 "still open" list.
 */
class MH_LOTTE_API CascadeIrradianceField final : public Lotte::Material::IrradianceField {
public:
	/** @brief Answers from @p chain; the chain must outlive the field. */
	explicit CascadeIrradianceField(const RadianceCascadeChain& chain) noexcept
		: chain_(&chain)
	{
	}
	/** @brief The cosine-weighted six-axis answer described in the class comment. */
	[[nodiscard]] glm::vec3 irradiance(const glm::vec3& position,
			const glm::vec3& normal) const override;
	/** @brief The direction-independent answer: @ref diffuseRadiance (the L0 band). */
	[[nodiscard]] glm::vec3 meanRadiance(const glm::vec3& position) const;
	/** @brief The chain this field answers from. */
	[[nodiscard]] const RadianceCascadeChain& chain() const noexcept { return *chain_; }

private:
	const RadianceCascadeChain* chain_ = nullptr;
};

/** @brief Levels a shader read-out descriptor can describe (`RadianceCascadeReadoutEntry`). */
inline constexpr std::uint32_t RadianceCascadeReadoutMaxLevels = 8;

/**
 * @brief One entry of the ladder descriptor a shader read-out binds (48 bytes).
 *
 * The HLSL twin is `CascadeLevelInfo` in `radiance_cascade.hlsl`, which the forward shader includes.
 * Entry 0 of a descriptor is a **header**: `layout.x` is the level count (`0` = no cascade bound, so
 * a zeroed fallback buffer reads as "no cascade" without a frame-uniform flag) and `layout.y` the
 * total interval count. Entries `1..count` carry one level each: `layout = (probesX, probesY,
 * probesZ, angularCount)`, `offset.x` = the level's first interval in the chain buffer, and
 * `range = (probeSpacing, rangeStart, rangeEnd, 0)`.
 */
struct RadianceCascadeReadoutEntry {
	glm::uvec4 layout { 0u };
	glm::uvec4 offset { 0u };
	glm::fvec4 range { 0.0f };
};
static_assert(sizeof(RadianceCascadeReadoutEntry) == 48,
	      "a read-out entry must stay the 48 bytes `CascadeLevelInfo` declares");

/**
 * @brief Builds the ladder descriptor a shader read-out binds from a ladder.
 * @param ladder The chain's ladder (`RadianceCascadeChain::ladder` or
 *        `RadianceCascadePass::ladder()`).
 * @return `1 + min(ladder.size(), RadianceCascadeReadoutMaxLevels)` entries: the header and one per
 *         level; an empty ladder yields a single zeroed header, which every read-out reads as "no
 *         cascade".
 *
 * The descriptor is the CPU half of the forward pass's `setCascadeBuffer`: upload the entries to a
 * storage buffer and hand both it and the chain's interval buffer to the pass.
 */
[[nodiscard]] MH_LOTTE_API std::vector<RadianceCascadeReadoutEntry> radianceCascadeReadout(
		const std::vector<RadianceCascadeLevel>& ladder);

/**
 * @brief Records the cascade passes into one storage buffer of `float4` intervals.
 *
 * Per interval the buffer holds `(radiance.rgb, transmittance)`; the chain's levels are packed in
 * ladder order, level 0 first. `radiance_cascade.comp` (flatland) and `radiance_cascade3d.comp`
 * (volume) both have two modes: `0` traces cascade 0 from the field buffer (each probe and
 * direction one raymarch), `1` derives a level from its predecessor (the shift and trilinear
 * sample of the reference) - one dispatch per level, so the whole chain is @ref cascadeCount
 * dispatches. Which module a pass records is decided by the field it was created from.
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
	 * @param factory The resource factory the buffers and pipelines come from.
	 * @param field The flatland scene the trace mode samples.
	 * @param settings The cascade counts and ladder start values.
	 * @param temporal When enabled, also creates the history buffer and the blend pipeline.
	 * @throws std::invalid_argument When the field is empty or the settings have no cascade.
	 */
	[[nodiscard]] static RadianceCascadePass create(ResourceFactory& factory,
			const FlatlandRadianceField& field, const RadianceCascadeSettings& settings,
			const RadianceCascadeTemporal& temporal = {});
	/**
	 * @brief Creates the volume pass (3D): a voxel-field buffer and the packed interval buffer.
	 * @param factory The resource factory the buffers and pipelines come from.
	 * @param field The voxel scene the trace mode samples.
	 * @param settings The cascade counts and ladder start values.
	 * @param temporal When enabled, also creates the history buffer and the blend pipeline.
	 * @throws std::invalid_argument When the volume is empty or the settings have no cascade.
	 *
	 * The ladder comes out `RadianceCascadeDomain::Volume` regardless of `settings.domain`: the
	 * field decides the domain, and the pass records `radiance_cascade3d.comp` for it.
	 */
	[[nodiscard]] static RadianceCascadePass create(ResourceFactory& factory,
			const VoxelRadianceField& field, const RadianceCascadeSettings& settings,
			const RadianceCascadeTemporal& temporal = {});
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
	/** @brief True when the pass keeps a history buffer and records the blend dispatch. */
	[[nodiscard]] bool temporal() const noexcept { return temporal_.enabled; }
	/** @brief Last frame's blended chain; `0` when @ref temporal is false. */
	[[nodiscard]] Kld::HandleId historyBuffer() const noexcept { return history_.id(); }
	/** @brief Current frame's temporal settings, including the blend weight. */
	[[nodiscard]] const RadianceCascadeTemporal& temporalSettings() const noexcept
	{
		return temporal_;
	}
	/**
	 * @brief Sets the current frame's weight in the blend.
	 * @param blend `[0, 1]`; `1` makes this frame overwrite the history (a scene cut resets it).
	 *
	 * Ignored when the pass was created without temporal reuse.
	 */
	void setTemporalBlend(float blend) noexcept;
	/**
	 * @brief Records @ref cascadeCount compute dispatches (trace level 0, then merge the rest) and,
	 *        with temporal reuse, one blend dispatch after them.
	 */
	void record(CommandBuffer& commands);
	/**
	 * @brief Records only the dispatches above level 0: the derive of `1..cascadeCount-1` (and
	 *        the temporal blend, when temporal reuse is on).
	 *
	 * A producer that traced level 0 itself (the screen-space producer, or a future scene
	 * producer) calls this instead of @ref record so the same ladder, layout and derive finish
	 * its chain. The offsets still address the slices the earlier levels occupy.
	 */
	void recordDerived(CommandBuffer& commands);

private:
	/**
	 * @brief The per-level dispatches from @p firstLevel on, then the temporal blend.
	 * @param commands The command buffer to record into.
	 * @param firstLevel `0` for @ref record, `1` for @ref recordDerived.
	 */
	void recordLevels(CommandBuffer& commands, std::uint32_t firstLevel);
	ResourceFactory* factory_ = nullptr;
	std::uint32_t totalTexels_ = 0;
	std::uint32_t fieldWidth_ = 0;
	std::uint32_t fieldHeight_ = 0;
	/// @brief Field depth in voxels; `1` for a flatland pass.
	std::uint32_t fieldDepth_ = 1;
	/// @brief World size of one field cell or voxel, as the trace mode divides by it.
	float fieldCellSize_ = 1.0f;
	/// @brief Which module this pass records: `Flatland` -> `radiance_cascade.comp`,
	///        `Volume` -> `radiance_cascade3d.comp`.
	RadianceCascadeDomain domain_ = RadianceCascadeDomain::Flatland;
	RadianceCascadeTemporal temporal_ {};
	std::vector<RadianceCascadeLevel> ladder_;
	Lotte::ComputePipeline pipeline_;
	Lotte::ComputePipeline temporalPipeline_;
	Buffer field_;
	Buffer cascade_;
	Buffer uniforms_;
	Buffer history_;
	Buffer temporalUniforms_;
};

/** @brief What the screen-space producer's march needs to know. */
struct ScreenRadianceTraceSettings {
	/** @brief Samples along level 0's interval; at least one. */
	std::uint32_t steps = 8;
	/** @brief Normalized-depth slack before a sample counts as behind the recorded surface. */
	float tolerance = 0.02f;
};

/**
 * @brief The screen-space producer: traces level 0 of a volume chain against the rendered depth and
 *        colour buffers, then derives the rest.
 *
 * The GPU twin of @ref traceScreenRadianceInterval + @ref buildScreenRadianceChain.
 * `radiance_cascade_producer.comp` runs one invocation per (probe, cube-map texel) of cascade 0:
 * the sample is projected with the canonical view-projection, compared against the depth buffer
 * and - on the first sample at or behind the recorded surface - replaced by that pixel's emission.
 * Every higher level is the existing derive (`radiance_cascade3d.comp` mode 1) over the same
 * buffer, recorded through @ref RadianceCascadePass::recordDerived - so the chain layout, the
 * ladder and every read-out are the voxel tier's.
 *
 * What it does *not* do: it reads the opaque scene the caller hands it. Whether the emission
 * buffer is the lit scene colour (double counting the direct light) or an emissive-only target is
 * the caller's choice - the pass binds whatever image it is given, as `ScreenSpaceReflectionPass`
 * does for its reflection source.
 */
class MH_LOTTE_API RadianceCascadeProducerPass {
public:
	RadianceCascadeProducerPass();
	~RadianceCascadeProducerPass();
	RadianceCascadeProducerPass(const RadianceCascadeProducerPass&) = delete;
	RadianceCascadeProducerPass& operator=(const RadianceCascadeProducerPass&) = delete;
	RadianceCascadeProducerPass(RadianceCascadeProducerPass&&) noexcept;
	RadianceCascadeProducerPass& operator=(RadianceCascadeProducerPass&&) noexcept;

	/**
	 * @brief Creates the producer and the chain it fills.
	 * @param factory The resource factory.
	 * @param extent World size the cascade covers from the origin.
	 * @param settings Cascade counts and ladder start values (`domain` is read as `Volume`).
	 * @param trace Samples per interval and the hit tolerance.
	 * @throws std::invalid_argument When @p extent is not positive or there is no cascade.
	 */
	[[nodiscard]] static RadianceCascadeProducerPass create(ResourceFactory& factory,
			const glm::vec3& extent, const RadianceCascadeSettings& settings,
			const ScreenRadianceTraceSettings& trace = {});
	/** @brief True when the chain and the producer pipeline exist. */
	[[nodiscard]] bool isValid() const noexcept { return pipeline_.id() != 0; }
	/** @brief The chain the producer fills: ladder, intervals and the derive pass. */
	[[nodiscard]] const RadianceCascadePass& cascade() const noexcept { return cascade_; }
	/** @brief The interval buffer the producer writes (also @ref cascade().cascadeBuffer). */
	[[nodiscard]] Kld::HandleId cascadeBuffer() const noexcept
	{
		return cascade_.cascadeBuffer();
	}
	/** @brief Total intervals in @ref cascadeBuffer. */
	[[nodiscard]] std::uint32_t cascadeTexels() const noexcept
	{
		return cascade_.cascadeTexels();
	}
	/**
	 * @brief Records one frame: the producer's dispatch for level 0, then the derive dispatches.
	 * @param commands The command buffer to record into.
	 * @param sceneColour Linear scene colour: `rgb` is the emission a hit collects.
	 * @param sceneDepth Sampleable scene depth, normalized `[0, 1]`.
	 * @param viewProjection Canonical (y-up, `[0, 1]`-depth) view-projection.
	 * @param inverseViewProjection Its inverse.
	 */
	void record(CommandBuffer& commands, Kld::HandleId sceneColour, Kld::HandleId sceneDepth,
			const glm::mat4& viewProjection, const glm::mat4& inverseViewProjection);

private:
	RadianceCascadePass cascade_;
	Lotte::ComputePipeline pipeline_;
	Buffer uniforms_;
	ScreenRadianceTraceSettings trace_ {};
	/// @brief Level-0 invocations: the probes x cube-map texels the producer dispatch covers.
	std::uint32_t traceItems_ = 0;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTERADIANCECASCADES_HPP
