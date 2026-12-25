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
 * The numbers the paper leaves open are pinned here (see @ref Lotte::Gfx::RadianceCascadeSettings):
 * cascade 0's probe spacing and angular count, the per-level growth (the paper's `2`, the Radiant
 * 2D implementation's `4`), the range ladder (`span_i = baseRange * 2^i`) and the merge order
 * (near-to-far).
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/Material/LteEnvironment.hpp>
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
	 * @throws std::invalid_argument When the field is empty or the settings have no cascade.
	 */
	[[nodiscard]] static RadianceCascadePass create(ResourceFactory& factory,
			const FlatlandRadianceField& field, const RadianceCascadeSettings& settings);
	/**
	 * @brief Creates the volume pass (3D): a voxel-field buffer and the packed interval buffer.
	 * @throws std::invalid_argument When the volume is empty or the settings have no cascade.
	 *
	 * The ladder comes out `RadianceCascadeDomain::Volume` regardless of `settings.domain`: the
	 * field decides the domain, and the pass records `radiance_cascade3d.comp` for it.
	 */
	[[nodiscard]] static RadianceCascadePass create(ResourceFactory& factory,
			const VoxelRadianceField& field, const RadianceCascadeSettings& settings);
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
	/// @brief Field depth in voxels; `1` for a flatland pass.
	std::uint32_t fieldDepth_ = 1;
	/// @brief World size of one field cell or voxel, as the trace mode divides by it.
	float fieldCellSize_ = 1.0f;
	/// @brief Which module this pass records: `Flatland` -> `radiance_cascade.comp`,
	///        `Volume` -> `radiance_cascade3d.comp`.
	RadianceCascadeDomain domain_ = RadianceCascadeDomain::Flatland;
	std::vector<RadianceCascadeLevel> ladder_;
	Lotte::ComputePipeline pipeline_;
	Buffer field_;
	Buffer cascade_;
	Buffer uniforms_;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTERADIANCECASCADES_HPP
