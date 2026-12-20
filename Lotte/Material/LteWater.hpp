#ifndef LTEWATER_HPP
#define LTEWATER_HPP
/**
 * @file LteWater.hpp
 * @brief The bounded water surface material: CPU twins of `water.frag.hlsl`'s formulas.
 *
 * The FFT ocean (`GFX/LteOcean.hpp`) produces the per-cascade displacement and slope fields;
 * this header owns how a sample of those fields becomes radiance: the meso normal from the
 * summed slopes, the depth blending of the normal and the foam, water's Schlick Fresnel
 * (`F0 = 0.02`, the eta = 1.33 reflectance), the subsurface scatter sum and the
 * Fresnel-weighted mix with the environment reflection. `Gfx::WaterPass`
 * (`GFX/LteWaterPass.hpp`) and `Shaders/water_common.hlsl` are the GPU half;
 * `UnitTests "[ocean][material]"` pins these formulas.
 *
 * The model follows Acerola's `FFTWater.shader` (MIT,
 * https://github.com/GarrettGunnell/Water), reduced to the bounded slice: no screen-space
 * reflection (the roadmap's SSR seam is separate) and no hardware ray tracing.
 *
 * @section lte_water_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | clamps | `Elv::Util::clamp01` (`ElvMathUtil.hpp`) | a private clamp |
 * | Fresnel / GGX building blocks | `pbr_shading.hlsl` (`fresnelSchlick`, `distributionGgx`, `visibilitySmithGgx`, `ggxAlpha`) | a second Fresnel fit |
 * | the cascade fields | `OceanCascadeMaps`/`assembleOceanMaps` (`GFX/LteOcean.hpp`) | a second field description |
 * | the frame and shadow blocks | `frame_constants.hlsl`, `shadow_visibility.hlsl`, `Gfx::FrameUniforms` | a second frame or shadow path |
 */
#include <Elvavena/Util/Math/ElvMathUtil.hpp>
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>

namespace Lotte {
namespace Material {

/** @brief The water surface's appearance parameters (the `FFTWater.shader` inputs). */
struct WaterSettings {
	float displacementScale = 1.0f;             ///< Vertex displacement multiplier.
	float displacementFadeDistance = 500.0f;    ///< Distance at which the surface is undisplaced.
	float displacementDepthAttenuation = 1.0f;  ///< Fade exponent for the displacement.
	float normalStrength = 1.0f;                ///< Slope multiplier for the meso normal.
	float normalDepthAttenuation = 1.0f;        ///< Depth exponent blending the flat normal in.
	float foamDepthAttenuation = 1.0f;          ///< Depth exponent for the foam blend.
	float foamStrength = 1.0f;                  ///< Foam field multiplier.
	float scatterStrength = 1.0f;               ///< View-facing subsurface scatter.
	float wavePeakScatterStrength = 1.0f;       ///< Wave-crest subsurface scatter.
	float scatterShadowStrength = 0.5f;         ///< Shadowed subsurface term.
	float bubbleDensity = 1.0f;                 ///< Bubble colour weight.
	float environmentStrength = 1.0f;           ///< Environment reflection multiplier.
	/// GGX roughness of the water surface; the reference scene of Acerola's `FFTWater.shader`
	/// (`Assets/Scenes/SampleScene.unity`) uses 0.075 against its sun/water balance.
	float roughness = 0.075f;
	float foamRoughness = 0.0f;                 ///< Roughness added by the foam (reference: none).
	/**
	 * @brief Subsurface scatter tint, calibrated to the sun irradiance of the scene.
	 *
	 * These are the reference scene's values (`SampleScene.unity`: `scatter` 0.016/0.0736/0.16,
	 * `bubble` 0/0.02/0.016) rather than an arbitrary bright cyan: the scatter is a dark teal at
	 * a few percent of the sky, which is what leaves the Fresnel-weighted sky reflection visible
	 * at grazing angles instead of drowning it. A caller with a brighter sun irradiance than the
	 * reference's (1, 0.694, 0.32) scales these down to match.
	 */
	glm::fvec3 scatterColour { 0.016f, 0.0736f, 0.16f };
	glm::fvec3 bubbleColour { 0.0f, 0.02f, 0.016f };   ///< Bubble tint.
	glm::fvec3 foamColour { 0.6f, 0.5568f, 0.492f };   ///< Foam tint (reference `foam`).
};

/// @brief Water's normal-incidence Fresnel reflectance, `((eta - 1) / (eta + 1))^2` for eta 1.33.
constexpr float kWaterF0 = 0.02f;

/** @brief The depth blend weight `pow(clamp01(depth), attenuation)`. */
[[nodiscard]] inline float waterDepthWeight(float depth, float attenuation) noexcept
{
	return std::pow(Elv::Util::clamp01(depth), std::max(attenuation, 0.0f));
}

/** @brief The vertex displacement fade `pow(clamp01(1 - distance / fadeDistance), attenuation)`. */
[[nodiscard]] inline float waterDisplacementFade(float distance,
		const WaterSettings& settings) noexcept
{
	const float fadeDistance = std::max(settings.displacementFadeDistance, 1.0e-3f);
	return waterDepthWeight(1.0f - distance / fadeDistance, settings.displacementDepthAttenuation);
}

/** @brief The meso normal from summed slopes, blended with the flat `(0, 1, 0)` by @p depthWeight. */
[[nodiscard]] inline glm::fvec3 waterNormalFromSlopes(const glm::fvec2& slopes, float depthWeight,
		float normalStrength = 1.0f) noexcept
{
	const glm::fvec3 meso = glm::normalize(
		glm::fvec3(-slopes.x * normalStrength, 1.0f, -slopes.y * normalStrength));
	return glm::normalize(
		glm::mix(glm::fvec3(0.0f, 1.0f, 0.0f), meso, Elv::Util::clamp01(depthWeight)));
}

/** @brief Schlick Fresnel for water (`F0 = 0.02`). */
[[nodiscard]] inline float waterFresnel(float nDotV) noexcept
{
	const float base = 1.0f - Elv::Util::clamp01(nDotV);
	const float fifth = base * base * base * base * base;
	return kWaterF0 + (1.0f - kWaterF0) * fifth;
}

/** @brief The foam of one sample: the field's foam scaled by strength and depth. */
[[nodiscard]] inline float waterFoam(float foamField, float depth,
		const WaterSettings& settings) noexcept
{
	return Elv::Util::clamp01(foamField * settings.foamStrength)
		* waterDepthWeight(depth, settings.foamDepthAttenuation);
}

/// @brief Combines two cascades' foam coverages into one field (`1 - (1 - a)(1 - b)`).
///
/// The twin of `waterFoamCombine` in `water_common.hlsl`. Foam is a coverage per cascade, so the
/// cascades combine as a union, not a sum: summing four fields that each saturate turns the
/// surface into solid foam colour.
[[nodiscard]] inline float waterFoamCombine(float accumulated, float sample) noexcept
{
	return Elv::Util::clamp01(accumulated + sample * (1.0f - accumulated));
}

/** @brief The subsurface scatter radiance: wave-peak, view, shadowed and bubble terms. */
[[nodiscard]] inline glm::fvec3 waterSubsurface(const glm::fvec3& normal, const glm::fvec3& lightDir,
		const glm::fvec3& viewDir, float height, const glm::fvec3& sunIrradiance,
		const WaterSettings& settings) noexcept
{
	const float nDotL = std::max(glm::dot(normal, lightDir), 0.0f);
	const float vDotN = std::max(glm::dot(normal, viewDir), 0.0f);
	const float facing = std::max(glm::dot(lightDir, -viewDir), 0.0f);
	const float facing4 = facing * facing * facing * facing;
	const float back = std::max(0.5f - 0.5f * glm::dot(lightDir, normal), 0.0f);
	const float k1 = settings.wavePeakScatterStrength * std::max(height, 0.0f) * facing4
		* back * back * back;
	const float k2 = settings.scatterStrength * vDotN * vDotN;
	const float k3 = settings.scatterShadowStrength * nDotL;
	return sunIrradiance
		* (settings.scatterColour * (k1 + k2 + k3) + settings.bubbleColour * settings.bubbleDensity);
}

/** @brief The Fresnel-weighted mix: `(1 - F) scatter + specular + F environment`, then foam. */
[[nodiscard]] inline glm::fvec3 waterRadiance(float fresnel, const glm::fvec3& environment,
		const glm::fvec3& subsurface, const glm::fvec3& specular, float foam,
		const WaterSettings& settings) noexcept
{
	const glm::fvec3 radiance = (1.0f - fresnel) * subsurface + specular + fresnel * environment;
	return glm::mix(glm::max(radiance, glm::fvec3(0.0f)), settings.foamColour,
		Elv::Util::clamp01(foam));
}

/**
 * @brief The Fresnel-weighted mix with a screen-space reflection added to the environment.
 * @param fresnel Fresnel reflectance for the view angle (`waterFresnel`).
 * @param environment Environment reflection radiance.
 * @param reflection Screen-space reflection radiance, already scaled by the reflection strength;
 *        added to @p environment before the Fresnel weight.
 * @param subsurface Subsurface scatter plus sun specular (`waterSubsurface`).
 * @param specular GGX sun specular term.
 * @param foam Foam coverage in `[0, 1]`; `1` returns the foam colour.
 * @param settings Foam colour.
 * @return `(1 - F) subsurface + specular + F (environment + reflection)`, floored at zero and
 *         mixed with the foam colour.
 */
[[nodiscard]] inline glm::fvec3 waterRadiance(float fresnel, const glm::fvec3& environment,
		const glm::fvec3& reflection, const glm::fvec3& subsurface, const glm::fvec3& specular,
		float foam, const WaterSettings& settings) noexcept
{
	return waterRadiance(fresnel, environment + reflection, subsurface, specular, foam, settings);
}

} // namespace Material
} // namespace Lotte

#endif // LTEWATER_HPP
