#ifndef LTEWORLDDATA_HPP
#define LTEWORLDDATA_HPP
/**
 * @file LteWorldData.hpp
 * @brief Static world-data model: baked lightgrid, fog-volume scene and sky shells.
 *
 * Three pieces of level data that used to live only in fixed-function renderers, expressed as
 * plain CPU structs with one sampling/baking formula each and no binary format yet:
 *
 * - `LightgridField`: baked irradiance probes on a world-aligned grid. Sampling reuses
 *   `Lotte::Material::sampleTrilinearGrid` (the same formula `IrradianceProbeGrid` uses) and can
 *   convert into that live grid with `LightgridField::toProbeGrid`.
 * - `FogVolumeScene`: an ambient density plus world-space boxes with smooth falloff; sampling
 *   feeds `FogVolumeScene::densityAt` / `FogVolumeScene::scatteringAt` and `bakeFogVolume` writes a
 *   CPU `FroxelVolume` over a world box.
 * - `SkyShell` + `sampleSkyShell`: the outer/inner sky cube shells and a yaw-scrolling cloud
 *   layer, sampled through the existing `Material::sampleCubemap`.
 *
 * Out of scope for this step (tracked in `docs/graphics/RENDERING_ROADMAP.md`): binary asset
 * formats, per-zone baked lighting, cloud animation textures and GPU uploads.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/GFX/LteFroxelFog.hpp>
#include <Lotte/Material/LteEnvironment.hpp>
#include <Lotte/Material/LteProbeGrid.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <vector>

namespace Lotte {
namespace Gfx {

/** @brief A baked static lightgrid: trilinear irradiance probes over a world box. */
struct LightgridField {
	/** @brief World-space minimum corner. */
	glm::vec3 minimum { 0.0f };
	/** @brief World-space maximum corner. */
	glm::vec3 maximum { 0.0f };
	/** @brief Probe counts along x/y/z. */
	glm::uvec3 counts { 0u };
	/** @brief Probe values, flat row-major (`x + y*counts.x + z*counts.x*counts.y`). */
	std::vector<glm::vec3> irradiance;

	/** @brief True when counts are non-zero, the values match, and the bounds are valid. */
	[[nodiscard]] bool isValid() const noexcept;
	/** @brief Trilinearly sampled irradiance at @p position, clamped to the bounds. */
	[[nodiscard]] glm::vec3 sample(const glm::vec3& position) const noexcept;
	/**
	 * @brief Converts the field into the live @ref Lotte::Material::IrradianceProbeGrid.
	 * @param fallback Value for probes the field does not fill; an invalid field yields an empty
	 *        grid holding the fallback.
	 */
	[[nodiscard]] Lotte::Material::IrradianceProbeGrid toProbeGrid(
			const glm::vec3& fallback = glm::vec3(0.0f)) const;
};

/** @brief One world-space fog box. */
struct FogVolume {
	/** @brief World-space centre. */
	glm::vec3 centre { 0.0f };
	/** @brief Half extents along the world axes; each axis is clamped to at least `1e-6`. */
	glm::vec3 halfExtent { 0.5f };
	/** @brief Added extinction per world unit at full strength; zero or less means absent. */
	float density = 0.0f;
	/** @brief Fraction of the half-extent over which density ramps (0 or less = hard box). */
	float falloff = 0.25f;
	/** @brief Scattering colour of the box. */
	glm::vec3 scattering { 0.7f, 0.8f, 0.9f };
};

/** @brief Scene fog: an ambient term plus any number of world-space boxes. */
struct FogVolumeScene {
	/** @brief Homogeneous ambient extinction per world unit. */
	float ambientDensity = 0.0f;
	/** @brief Ambient scattering colour. */
	glm::vec3 ambientScattering { 0.7f, 0.8f, 0.9f };
	/** @brief Box volumes, summed in list order. */
	std::vector<FogVolume> volumes;

	/** @brief Total extinction at @p world (ambient plus every box); never negative. */
	[[nodiscard]] float densityAt(const glm::vec3& world) const noexcept;
	/**
	 * @brief Density-weighted scattering colour at @p world.
	 * @return `glm::vec3(0)` when every contribution is zero; otherwise the weighted average.
	 */
	[[nodiscard]] glm::vec3 scatteringAt(const glm::vec3& world) const noexcept;
};

/**
 * @brief Bakes a fog-volume scene into a CPU froxel volume over a world box.
 * @param scene Fog scene to sample.
 * @param minimum World-space minimum corner of the box.
 * @param maximum World-space maximum corner of the box.
 * @param counts Cell counts along x/y/z; zero on any axis yields an empty volume.
 * @return Per-cell transmittance `exp(-density * cellThickness)` with the cell thickness along
 *         y (clamped to at least `1e-4`) and in-scatter `scattering * (1 - transmittance)`,
 *         sampled at each cell centre.
 */
[[nodiscard]] MH_LOTTE_API FroxelVolume bakeFogVolume(const FogVolumeScene& scene,
		const glm::vec3& minimum, const glm::vec3& maximum, glm::uvec3 counts);

/** @brief Sky cubemap shells and the scrolling cloud layer. */
struct SkyShell {
	/** @brief Outer sky shell radius. */
	float outer = 1.0f;
	/** @brief Cloud layer height; clouds draw only when `inner < cloudHeight < outer`. */
	float cloudHeight = 0.0f;
	/** @brief Inner sky shell radius; must be less than @ref outer. */
	float inner = 0.0f;
	/** @brief Cloud scroll per second: `x` is yaw in radians. */
	glm::vec2 cloudScroll { 0.01f, 0.0f };
	/** @brief Cloud blend opacity in `[0, 1]`. */
	float cloudOpacity = 0.6f;
};

/**
 * @brief Samples the sky shells: the sky cube, blended with the scrolling cloud cube.
 * @param sky Outer sky cubemap (linear radiance).
 * @param clouds Cloud cubemap; invalid or disabled means no cloud term.
 * @param shell Shell radii, cloud height, scroll and opacity.
 * @param direction View direction (normalised internally; zero returns `glm::vec3(0)`).
 * @param time Seconds, used for the yaw scroll.
 * @return The sky sample, or `mix(sky, cloud, clamp(cloudOpacity))` when the clouds apply. A
 *         degenerate shell (`outer <= inner`, negative heights) returns the plain sky sample.
 */
[[nodiscard]] MH_LOTTE_API glm::vec3 sampleSkyShell(const Lotte::Material::CubemapImage& sky,
		const Lotte::Material::CubemapImage& clouds, const SkyShell& shell,
		const glm::vec3& direction, float time) noexcept;

} // namespace Gfx
} // namespace Lotte

#endif // LTEWORLDDATA_HPP

