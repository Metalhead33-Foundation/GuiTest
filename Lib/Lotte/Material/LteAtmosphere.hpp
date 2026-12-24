#ifndef LTEATMOSPHERE_HPP
#define LTEATMOSPHERE_HPP
/**
 * @file LteAtmosphere.hpp
 * @brief Precomputed multi-scattering atmosphere LUT and the CPU reference behind the skybox.
 */
#include <Lotte/LotteLib.hpp>
#include <Elvavena/Util/Math/ElvInterpolation.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <vector>

namespace Lotte {
namespace Material {

/**
 * @section lte_atmosphere_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | planet/atmosphere geometry | the spherical ray tests local to `LteAtmosphere.cpp` | a second scene ray type |
 * | the zenith sky-view table | `AtmosphereLut::sample` and `SkyboxPass`'s slot-1 `Texture2D` | a second sky lookup path |
 * | the 3D azimuth sky-view table | `AtmosphereSkyViewLut::sample` via `Elv::Util::trilinearSample` and `SkyboxPass` slot 2 `Texture3D` | a private trilinear filter or LUT layout |
 * | the multi-scattering orders and ground boundary | `AtmosphereSettings::multiScatteringOrder` / `groundAlbedo` | an external atmosphere bake |
 */

/** @brief Planet/atmosphere radii, scale heights and scattering coefficients. */
struct AtmosphereSettings {
	float planetRadius = 6360000.0f;
	float atmosphereRadius = 6420000.0f;
	float rayleighScaleHeight = 8000.0f;
	float mieScaleHeight = 1200.0f;
	glm::vec3 rayleighScattering { 5.8e-6f, 13.5e-6f, 33.1e-6f };
	/** @brief Additional Rayleigh absorption; extinction is scattering + absorption. */
	glm::vec3 rayleighAbsorption { 0.0f };
	float mieScattering = 2.1e-5f;
	/** @brief Additional Mie absorption; extinction is scattering + absorption. */
	float mieAbsorption = 0.0f;
	float mieAnisotropy = 0.76f;
	float sunIntensity = 20.0f;
	/** @brief Ground albedo used by the multiple-scattering boundary term. */
	float groundAlbedo = 0.3f;
	/** @brief Multiple-scattering orders: `0` = single scattering, `2` = one extra bounce. */
	std::uint32_t multiScatteringOrder = 2;
};

/**
 * @brief CPU reference for one view/sun direction at an altitude.
 *
 * Ray-marches the view segment through the spherical atmosphere with exponential Rayleigh/Mie
 * densities, sun shadowing and transmittance, and adds the configured multiple-scattering
 * orders using an isotropic sphere average. The LUT below folds the same result into the
 * existing view/sun-zenith parameterization the skybox samples.
 */
[[nodiscard]] MH_LOTTE_API glm::vec3 atmosphereScattering(const AtmosphereSettings& settings,
		const glm::vec3& viewDirection, const glm::vec3& sunDirection, float altitude) noexcept;

/** @brief A small precomputed LUT: x is view zenith angle, y is sun zenith angle. */
struct AtmosphereLut {
	std::uint32_t width = 0;
	std::uint32_t height = 0;
	std::vector<glm::fvec3> texels;
	/// @brief Bilinear sample in the two zenith dimensions, both in `[0, 1]`.
	[[nodiscard]] glm::fvec3 sample(float viewZenith01, float sunZenith01) const noexcept;
};

/** @brief Generates the LUT by evaluating the reference on a regular angular grid. */
[[nodiscard]] MH_LOTTE_API AtmosphereLut generateAtmosphereLut(
		const AtmosphereSettings& settings, std::uint32_t width = 32,
		std::uint32_t height = 16, float altitude = 0.0f);

/** @brief A 3D sky-view LUT: x = view zenith, y = sun zenith, z = view azimuth. */
struct AtmosphereSkyViewLut {
	std::uint32_t width = 0;
	std::uint32_t height = 0;
	std::uint32_t depth = 0;
	std::vector<glm::fvec3> texels;

	/// @brief Trilinear sample; all three coordinates are normalized in `[0, 1]`.
	[[nodiscard]] glm::fvec3 sample(float viewZenith01, float sunZenith01,
			float viewAzimuth01) const noexcept;
};

/**
 * @brief Generates the full azimuth-aware sky-view LUT (the production bake).
 *
 * The sun is fixed in the xz-plane (azimuth 0); `viewAzimuth01` rotates the view direction
 * around the zenith axis, so the table captures the sunrise/sunset asymmetry the 2D zenith
 * table discards. The GPU side binds the same rows as a `Texture3D` at `SkyboxPass` slot 2.
 */
[[nodiscard]] MH_LOTTE_API AtmosphereSkyViewLut generateAtmosphereSkyViewLut(
		const AtmosphereSettings& settings, std::uint32_t width = 32,
		std::uint32_t height = 16, std::uint32_t depth = 32,
		float altitude = 0.0f);

} // namespace Material
} // namespace Lotte

#endif // LTEATMOSPHERE_HPP
