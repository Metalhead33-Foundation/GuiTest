#ifndef LTEATMOSPHERE_HPP
#define LTEATMOSPHERE_HPP
/**
 * @file LteAtmosphere.hpp
 * @brief Precomputed single-scattering atmosphere LUT and the CPU reference behind the skybox.
 */
#include <Lotte/LotteLib.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <vector>

namespace Lotte {
namespace Material {

/** @brief Planet/atmosphere radii, scale heights and scattering coefficients. */
struct AtmosphereSettings {
	float planetRadius = 6360000.0f;
	float atmosphereRadius = 6420000.0f;
	float rayleighScaleHeight = 8000.0f;
	float mieScaleHeight = 1200.0f;
	glm::vec3 rayleighScattering { 5.8e-6f, 13.5e-6f, 33.1e-6f };
	float mieScattering = 2.1e-5f;
	float mieAnisotropy = 0.76f;
	float sunIntensity = 20.0f;
};

/** @brief CPU single-scattering reference for one view/sun direction at an altitude. */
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

} // namespace Material
} // namespace Lotte

#endif // LTEATMOSPHERE_HPP
