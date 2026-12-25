#ifndef LTEMATERIALSURFACE_HPP
#define LTEMATERIALSURFACE_HPP
/**
 * @file LteMaterialSurface.hpp
 * @brief The core material surface shading reference: layers, transmission, volume and anisotropy.
 *
 * The material fields live directly on `MaterialDescription`; glTF's `KHR_materials_*` names stop
 * at the importer boundary. This header is the CPU reference that defines what those core fields
 * do, and the forward shader transcribes the same formulas.
 *
 * @section lte_material_surface_model What each lobe is, and what it is not
 *
 * | Feature | The reference's term | Honest limit |
 * |---|---|---|
 * | clearcoat | a second GGX lobe with its own normal frame and roughness, layered over the base | attenuated by `clearcoat * clearcoatFresnel` |
 * | sheen | the Charlie distribution and `V_Sheen`, with the ambient rim as an IBL approximation | no prefiltered sheen environment |
 * | transmission | reflected albedo is scaled by `(1 - transmission)`; the bounded screen-space refraction pass adds the transmitted light (`RefractionMode::Cubemap` takes it from the environment cube instead, `RefractionType::Thin` from the entry pixel) | refraction itself lives in the transmission pass or the forward shader |
 * | volume | Beer-Lambert per channel: `attenuationColour ^ (thickness / attenuationDistance)`; `thickness` is a solid volume's path length and a thin shell's micro thickness (`refractionOffsetLength`/`refractionAbsorptionLength`) | the caller supplies thickness/path length |
 * | iridescence | a thin-film tint mixed into the dielectric F0 | a two-wave approximation, no Fresnel amplitude or multiple internal reflections |
 * | specular | the dielectric F0 from IOR, scaled by the specular factor and tinted by its colour | complete for the direct/IBL lobes |
 * | anisotropy | anisotropic GGX on a rotated tangent frame | a reference lobe layered beside the isotropic one |
 * | dispersion | per-channel IORs from `20 / Abbe` | consumed by the screen-space refraction march; not a spectral ray tracer |
 *
 * @section lte_material_surface_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the parameters | `MaterialDescription`, `MaterialFeature` (`LteMaterialModel.hpp`) | a second material property struct |
 * | the base BRDF | `shadePbr`, `MaterialSample`, `SurfaceInputs`, `LightSet` (`LteShading.hpp`) | a second shading entry point |
 * | the shell layers, strand mask and AO | `ShellSettings`, `shellOffset`, `shellOpacity`, `shellLayerOffset`, `shellStrandCoverage`, `shellAmbientOcclusion`, `shellShade` (`LteShell.hpp`, re-included here) | a second shell model in the surface header |
 * | the lobes' building blocks | `ggxAlpha`, `distributionGgx`, `visibilitySmithGgx`, `fresnelSchlick`, `shadingNormal` | a second GGX |
 * | the `[0, 1]` clamps | `Elv::Util::clamp01` | a private `clamp` |
 * | vectors | `glm` | a hand-rolled vector type |
 *
 * `shadeMaterial` is the single material shading entry point; `Material::shadePbr` remains the
 * base-only wrapper for tests and callers that do not need the extra layers.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Material/LteMaterialModel.hpp>
#include <Lotte/Material/LteShading.hpp>
#include <Lotte/Material/LteShell.hpp>
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>

namespace Lotte {
namespace Material {

/**
 * @brief One sample from each named material texture slot, with the shared channel contract.
 *
 * The maps are **separate textures with their own channels and samplers**, not one packed RGBA
 * texel. Each member is the component (or components) read from the named `TextureSlot`, already
 * normalised to the range documented on the member. Neutral defaults are `1` (or `(1, 1, 1)` /
 * `(0, 0, 1)`). sRGB colour maps arrive as raw encoded values; `MaterialSurfaceSample::from`
 * linearises them, matching `baseColourTexture`.
 */
struct MaterialTextureSamples {
	float clearcoat = 1.0f;                 ///< `TextureSlot::Clearcoat` R intensity.
	float clearcoatRoughness = 1.0f;        ///< `TextureSlot::ClearcoatRoughness` G roughness.
	glm::vec3 clearcoatNormal { 0.0f, 0.0f, 1.0f }; ///< `TextureSlot::ClearcoatNormal` decoded RGB normal.
	glm::vec3 sheenColour { 1.0f, 1.0f, 1.0f };   ///< `TextureSlot::SheenColour` raw sRGB RGB.
	float sheenRoughness = 1.0f;            ///< `TextureSlot::SheenRoughness` A roughness.
	float transmission = 1.0f;              ///< `TextureSlot::Transmission` R fraction.
	float scatterStrength = 1.0f;           ///< `KHR_materials_scatter` strength multiplier.
	float thickness = 1.0f;                 ///< `TextureSlot::Thickness` G thickness.
	float iridescence = 1.0f;               ///< `TextureSlot::Iridescence` R factor.
	float iridescenceThickness = 0.5f;      ///< `TextureSlot::IridescenceThickness` G in `[0, 1]`.
	glm::vec2 anisotropyDirection { 1.0f, 0.0f }; ///< `TextureSlot::Anisotropy` RG direction.
	float anisotropyStrength = 1.0f;        ///< `TextureSlot::Anisotropy` B strength.
	float specular = 1.0f;                  ///< `TextureSlot::Specular` A factor.
	glm::vec3 specularColour { 1.0f, 1.0f, 1.0f }; ///< `TextureSlot::SpecularColour` raw sRGB RGB.
	glm::vec3 multiscatterColour { 1.0f, 1.0f, 1.0f }; ///< `TextureSlot::MultiscatterColour` raw sRGB RGB.
};

struct MaterialSurfaceSample {
	/// @brief Clearcoat layer weight after its texture; `0` is no layer.
	float clearcoat = 0.0f;
	/// @brief Clearcoat layer roughness after its texture.
	float clearcoatRoughness = 0.0f;
	/// @brief Sheen colour after its texture.
	glm::vec3 sheenColour { 0.0f, 0.0f, 0.0f };
	/// @brief Sheen roughness.
	float sheenRoughness = 0.0f;
	/// @brief Transmission fraction after its texture.
	float transmission = 0.0f;
	/// @brief Scattered transmission strength after its texture (`KHR_materials_scatter`).
	float scatterStrength = 0.0f;
	/// @brief Scattered transmission tint after its texture (linear RGB).
	glm::vec3 multiscatterColour { 1.0f, 1.0f, 1.0f };
	/// @brief Volume thickness in metres: the path length (@ref RefractionType::Solid) or the micro
	///        thickness (@ref RefractionType::Thin).
	float thickness = 0.0f;
	/// @brief Where transmitted radiance comes from: the screen-space march or the environment cube.
	RefractionMode refractionMode = RefractionMode::ScreenSpace;
	/// @brief What @ref thickness means: a volume's path length or a shell's micro thickness.
	RefractionType refractionType = RefractionType::Solid;
	/// @brief Per-channel transmittance at @ref attenuationDistance.
	glm::vec3 attenuationColour { 1.0f, 1.0f, 1.0f };
	/// @brief Distance at which @ref attenuationColour is reached.
	float attenuationDistance = std::numeric_limits<float>::infinity();
	/// @brief Iridescence weight after its texture.
	float iridescence = 0.0f;
	/// @brief Thin-film thickness in nanometres (the texture interpolates the description's range).
	float iridescenceThickness = 0.0f;
	/// @brief Thin-film IOR.
	float iridescenceIor = 1.3f;
	/// @brief Anisotropy strength (carried; the reference does not shade it yet).
	float anisotropy = 0.0f;
	/// @brief Anisotropy direction in radians.
	float anisotropyRotation = 0.0f;
	/// @brief Clearcoat tangent-space normal sample (decoded, `+z` out).
	glm::vec3 clearcoatNormal { 0.0f, 0.0f, 1.0f };
	/// @brief Clearcoat normal-map scale.
	float clearcoatNormalScale = 1.0f;
	/// @brief The dielectric F0 the base lobe should use.
	glm::vec3 dielectricF0 { kDielectricF0, kDielectricF0, kDielectricF0 };

	/**
	 * @brief Builds the sample from the material's fields, with no texture modulation.
	 * @param material The material description.
	 * @return A sample whose thin-film thickness is the middle of the material's range.
	 */
	[[nodiscard]] static MaterialSurfaceSample from(const MaterialDescription& material) noexcept
	{
		MaterialSurfaceSample sample;
		sample.clearcoat = material.clearcoatFactor;
		sample.clearcoatRoughness = material.clearcoatRoughness;
		sample.sheenColour = material.sheenColourFactor;
		sample.sheenRoughness = material.sheenRoughness;
		sample.transmission = material.transmissionFactor;
		sample.scatterStrength = material.scatterStrength;
		sample.multiscatterColour = material.multiscatterColourFactor;
		sample.thickness = material.thicknessFactor;
		sample.refractionMode = material.refractionMode;
		sample.refractionType = material.refractionType;
		sample.attenuationColour = material.attenuationColour;
		sample.attenuationDistance = material.attenuationDistance;
		sample.iridescence = material.iridescenceFactor;
		sample.iridescenceThickness =
			0.5f * (material.iridescenceThicknessMinimum + material.iridescenceThicknessMaximum);
		sample.iridescenceIor = material.iridescenceIor;
		sample.anisotropy = material.anisotropyStrength;
		sample.anisotropyRotation = material.anisotropyRotation;
		sample.clearcoatNormal = glm::vec3(0.0f, 0.0f, 1.0f);
		sample.clearcoatNormalScale = material.clearcoatNormalScale;
		sample.dielectricF0 = material.dielectricF0();
		return sample;
	}

	/**
	 * @brief Builds the sample from the fields and one sample per named material texture slot.
	 * @param material The material description.
	 * @param samples The per-slot samples, in @ref MaterialTextureSamples' channel contract.
	 * @return The modulated sample.
	 */
	[[nodiscard]] static MaterialSurfaceSample from(
		const MaterialDescription& material, const MaterialTextureSamples& samples) noexcept
	{
		MaterialSurfaceSample sample = from(material);
		sample.clearcoat *= Elv::Util::clamp01(samples.clearcoat);
		sample.clearcoatRoughness *= Elv::Util::clamp01(samples.clearcoatRoughness);
		sample.clearcoatNormal = samples.clearcoatNormal;
		sample.sheenColour *= srgbToLinear(glm::max(samples.sheenColour, glm::vec3(0.0f)));
		sample.sheenRoughness *= Elv::Util::clamp01(samples.sheenRoughness);
		sample.transmission *= Elv::Util::clamp01(samples.transmission);
		sample.scatterStrength *= Elv::Util::clamp01(samples.scatterStrength);
		sample.multiscatterColour *= srgbToLinear(glm::max(samples.multiscatterColour,
			glm::vec3(0.0f)));
		sample.thickness *= std::max(samples.thickness, 0.0f);
		sample.iridescence *= Elv::Util::clamp01(samples.iridescence);
		sample.iridescenceThickness =
			glm::mix(material.iridescenceThicknessMinimum,
					 material.iridescenceThicknessMaximum,
					 Elv::Util::clamp01(samples.iridescenceThickness));
		sample.anisotropy *= Elv::Util::clamp01(samples.anisotropyStrength);
		if (glm::dot(samples.anisotropyDirection, samples.anisotropyDirection) > 1e-8f) {
			sample.anisotropyRotation +=
				std::atan2(samples.anisotropyDirection.y, samples.anisotropyDirection.x);
		}
		const float specularFactor = Elv::Util::clamp01(samples.specular);
		const glm::vec3 specularColour =
			glm::max(srgbToLinear(glm::max(samples.specularColour, glm::vec3(0.0f))),
					 glm::vec3(0.0f));
		sample.dielectricF0 = glm::min(
			material.dielectricF0() * specularFactor * specularColour, glm::vec3(1.0f));
		return sample;
	}
};


/**
 * @brief A two-wave thin-film interference tint.
 * @param thicknessNanometres Film thickness; `0` returns white.
 * @param ior Film index of refraction.
 * @return Per-channel tint in `[0, 1]`, 1 at zero thickness.
 *
 * The cheap approximation the reference uses: `0.5 + 0.5 cos(4 pi n d / lambda)` per channel with
 * lambda at 650/550/450 nm. It gets the *order* of the bands and their dependence on thickness
 * right, which is what makes an iridescent material read as iridescent; it ignores the Fresnel
 * amplitude and internal reflections, and the header says so rather than claiming the full Airy
 * sum.
 */
[[nodiscard]] inline glm::vec3 thinFilmTint(float thicknessNanometres, float ior) noexcept
{
	const float thickness = std::max(thicknessNanometres, 0.0f);
	const float index = std::max(ior, 1.0f);
	glm::vec3 tint(1.0f);
	if (thickness <= 0.0f) {
		return tint;
	}
	constexpr float wavelengths[3] { 650.0f, 550.0f, 450.0f };
	for (int channel = 0; channel < 3; ++channel) {
		const float phase = 4.0f * kPi * index * thickness / wavelengths[channel];
		tint[channel] = 0.5f + 0.5f * std::cos(phase);
	}
	return tint;
}

/**
 * @brief Beer-Lambert transmittance of a volume.
 * @param sample The volume's parameters (thickness, attenuation colour and distance).
 * @param thickness Distance the light travelled; a negative value uses the sample's own thickness.
 * @return Per-channel transmittance in `(0, 1]`; white when the volume is off.
 *
 * `attenuationColour ^ (thickness / attenuationDistance)`, which is the extension's definition of a
 * coloured volume: at zero thickness nothing is absorbed, and at `attenuationDistance` the
 * transmittance is exactly the authored colour.
 */
[[nodiscard]] inline glm::vec3 volumeTransmittance(const MaterialSurfaceSample& sample,
												   float thickness = -1.0f) noexcept
{
	const float distance = thickness >= 0.0f ? thickness : sample.thickness;
	if (distance <= 0.0f || !(sample.attenuationDistance > 0.0f) ||
		!std::isfinite(sample.attenuationDistance)) {
		return glm::vec3(1.0f);
	}
	const glm::vec3 colour = glm::clamp(sample.attenuationColour, glm::vec3(0.0f), glm::vec3(1.0f));
	return glm::pow(colour, glm::vec3(distance / sample.attenuationDistance));
}

/**
 * @brief How far the refracted ray is offset across the screen: what `thickness` means for the
 *        refraction direction (§5.6).
 * @param sample The material surface sample (its @ref RefractionType and thickness).
 * @return `thickness` for a @ref RefractionType::Solid volume, `0` for a @ref RefractionType::Thin
 *         shell - a shell has no volume to travel through, so the transmitted radiance is the
 *         background at the entry pixel - and `0` for a solid volume of zero thickness (glTF's
 *         thin-walled default).
 *
 * The GPU twins are the record `lambert.frag` writes for the transmission pass: `transmissionData.b`
 * is this length (`0` for a shell) and `volumeData.a` is negative when the material is a shell, so
 * the pass can tell the two apart while still absorbing over the micro thickness.
 */
[[nodiscard]] inline float refractionOffsetLength(const MaterialSurfaceSample& sample) noexcept
{
	if (sample.refractionType == RefractionType::Thin) {
		return 0.0f;
	}
	return std::max(sample.thickness, 0.0f);
}

/**
 * @brief The Beer-Lambert path length the volume absorption runs over (§5.6).
 * @param sample The material surface sample.
 * @return `thickness` for both @ref RefractionType values: a solid volume's path, and the micro
 *         thickness of a thin shell.
 *
 * `volumeTransmittance(sample, refractionAbsorptionLength(sample))` is the transmittance of the
 * material, and it is the one place where a shell's `thickness` still has an effect.
 */
[[nodiscard]] inline float refractionAbsorptionLength(const MaterialSurfaceSample& sample) noexcept
{
	return std::max(sample.thickness, 0.0f);
}

/**
 * @brief Offsets a texture coordinate by a height sample: the parallax-mapping seam.
 * @param uv Base texture coordinate, in `[0, 1]`; returned unchanged when the surface is flat.
 * @param tangentView View direction in tangent space (`x` tangent, `y` bitangent, `z` normal).
 * @param height Height sample in `[0, 1]`.
 * @param scale @ref MaterialDescription::heightScale, in tangent-space metres.
 * @return The shifted coordinate.
 *
 * `uv + (view.xy / max(view.z, 0.1)) * height * scale`, the standard single-step offset. Clamping
 * `view.z` is what keeps a grazing fragment from producing an enormous displacement; the `0.1` is
 * the documented floor, and it is why steep-parallax marches exist as the next rung. A flat surface
 * (`scale == 0`) returns @p uv bit for bit, so a material without a height map needs no branch.
 */
[[nodiscard]] inline glm::fvec2 parallaxOffset(const glm::fvec2& uv, const glm::fvec3& tangentView,
											   float height, float scale) noexcept
{
	if (scale <= 0.0f || height <= 0.0f) {
		return uv;
	}
	const float depth = std::max(tangentView.z, 0.1f);
	return uv + glm::fvec2(tangentView.x, tangentView.y) / depth * (height * scale);
}


/**
 * @brief Settings for the bounded steep parallax / SPOM march.
 *
 * The four SPOM extras are opt-in: @ref silhouetteClip carves the outline, @ref curvedHorizon
 * bends the height field by @ref curvature and clips rays that pass the horizon,
 * @ref selfShadowStrength runs the short light-side horizon march, and every result carries the
 * marched hit's tangent-space depth in `ParallaxResult::depth`.
 */
struct ParallaxSettings {
	std::uint32_t steps = 16;      ///< March iterations, clamped to `[1, 64]`.
	float heightScale = 0.05f;     ///< Height displacement in tangent-space metres.
	bool silhouetteClip = false;   ///< Clip fragments whose shifted UV leaves `[0, 1]^2`.
	float selfShadowStrength = 0.0f; ///< Light-side horizon self-shadow strength.
	float tolerance = 1e-4f;       ///< Convergence tolerance.
	/// @brief Enable curved-surface horizon clipping (per-material switch).
	bool curvedHorizon = false;
	/**
	 * @brief Per-axis height-field curvature (`1/metres` or normalized UV units).
	 *
	 * A positive component bends the field below the tangent plane by
	 * `0.5 * curvature * delta^2`; it is exact for a cylinder when one axis is zero. A ray
	 * whose bent height drops below zero has passed the horizon and clips when
	 * @ref curvedHorizon is set.
	 */
	glm::fvec2 curvature { 0.0f, 0.0f };
};

/** @brief Result of one bounded parallax march. */
struct ParallaxResult {
	glm::fvec2 uv { 0.0f };  ///< Shifted UV, clamped unless @ref clipped is set.
	float height = 0.0f;     ///< Height sampled at the shifted coordinate.
	float depth = 0.0f;      ///< Marched hit depth along the normal, in tangent-space metres.
	float occlusion = 1.0f;  ///< Occlusion/self-shadow factor in `[0, 1]`.
	bool clipped = false;    ///< True when silhouette or curved-horizon clipping discards.
};

/**
 * @brief Bounded parallax-occlusion march over a height callback.
 * @tparam HeightAt Callable `(glm::fvec2 uv) -> float` returning a height in `[0, 1]`.
 * @param uv Base texture coordinate.
 * @param tangentView View direction in tangent space (`+z` out of the surface).
 * @param heightAt Height sampler; called at most `settings.steps + 2` times.
 * @param settings Step bound, displacement, clipping and curvature options.
 * @param tangentLight Light direction in tangent space for self-shadowing; top-down by default.
 * @return Shifted UV, sampled height, tangent-space hit depth, occlusion and clip flag.
 *
 * A zero height returns the base coordinate unchanged, matching @ref parallaxOffset. Otherwise
 * the coordinate is iterated to `uv' = uv + (view.xy / max(view.z, 0.1)) * h(uv') * heightScale`,
 * bounded by @ref ParallaxSettings::steps; a short light-side horizon check gives the
 * self-shadow factor when @ref ParallaxSettings::selfShadowStrength is positive. When
 * @ref ParallaxSettings::curvedHorizon is set, the sampled height is bent down by
 * `0.5 * (curvature.x * dx^2 + curvature.y * dy^2)` and a ray that passes the horizon clips.
 */
template <typename HeightAt>
[[nodiscard]] ParallaxResult parallaxOcclusion(const glm::fvec2& uv,
						const glm::fvec3& tangentView,
						HeightAt&& heightAt,
						const ParallaxSettings& settings = {},
						const glm::fvec3& tangentLight = glm::fvec3(0.0f, 0.0f, 1.0f))
{
	ParallaxResult result;
	result.uv = uv;
	const float scale = std::max(settings.heightScale, 0.0f);
	if (!(scale > 0.0f)) {
		result.height = Elv::Util::clamp01(heightAt(uv));
		return result;
	}
	const float depth = std::max(tangentView.z, 0.1f);
	const glm::fvec2 slope(tangentView.x / depth, tangentView.y / depth);
	const std::uint32_t steps = std::clamp<std::uint32_t>(settings.steps, 1u, 64u);
	const auto bentHeight = [&](const glm::fvec2& coordinate, bool& horizonClip) {
		float sample = Elv::Util::clamp01(heightAt(coordinate));
		if (settings.curvedHorizon) {
			const glm::fvec2 delta = coordinate - uv;
			sample -= 0.5f * (settings.curvature.x * delta.x * delta.x
					  + settings.curvature.y * delta.y * delta.y);
			if (sample < 0.0f) {
				horizonClip = true;
				sample = 0.0f;
			}
		}
		return Elv::Util::clamp01(sample);
	};
	float height = Elv::Util::clamp01(heightAt(uv));
	if (height <= 0.0f) {
		result.height = 0.0f;
		return result;
	}
	glm::fvec2 shifted = uv + slope * (height * scale);
	for (std::uint32_t step = 0; step < steps; ++step) {
		bool horizonClip = false;
		const float sampled = bentHeight(shifted, horizonClip);
		if (horizonClip) {
			result.clipped = true;
			result.occlusion = 0.0f;
			return result;
		}
		const float next = height + 0.5f * (sampled - height);
		const glm::fvec2 nextUv = uv + slope * (next * scale);
		const bool converged = std::abs(next - height) <= settings.tolerance
			&& glm::length(nextUv - shifted) <= settings.tolerance;
		height = next;
		shifted = nextUv;
		if (converged) break;
	}
	result.height = height;
	result.depth = height * scale;
	result.uv = shifted;
	const bool outside = shifted.x < 0.0f || shifted.x > 1.0f || shifted.y < 0.0f
		|| shifted.y > 1.0f;
	if (outside) {
		result.uv = glm::clamp(shifted, glm::fvec2(0.0f), glm::fvec2(1.0f));
		if (settings.silhouetteClip) {
			result.clipped = true;
			result.occlusion = 0.0f;
			result.depth = 0.0f;
			return result;
		}
	}
	result.occlusion = 1.0f;
	if (settings.selfShadowStrength > 0.0f) {
		glm::fvec3 light = tangentLight;
		if (glm::length(light) <= 1e-6f)
			light = glm::fvec3(0.0f, 0.0f, 1.0f);
		light = glm::normalize(light);
		const glm::fvec2 lightSlope(light.x / std::max(light.z, 0.1f),
					    light.y / std::max(light.z, 0.1f));
		const std::uint32_t shadowSteps = std::min(steps, 8u);
		float occluded = 0.0f;
		for (std::uint32_t step = 1; step <= shadowSteps; ++step) {
			const float t = float(step) / float(shadowSteps);
			const glm::fvec2 sampleUv = glm::clamp(result.uv + lightSlope * (t * scale),
							      glm::fvec2(0.0f), glm::fvec2(1.0f));
			bool horizonClip = false;
			const float sampleHeight = bentHeight(sampleUv, horizonClip);
			if (!horizonClip && sampleHeight > result.height + t * 0.25f)
				occluded = std::max(occluded, t);
		}
		result.occlusion = Elv::Util::clamp01(1.0f - occluded * settings.selfShadowStrength);
	}
	return result;
}

/** @brief Per-channel IORs produced by the dispersion parameter. */
struct DispersionSample {
	float red = 1.5f;   ///< Long wavelength (red) IOR.
	float green = 1.5f; ///< Reference wavelength (green) IOR.
	float blue = 1.5f;  ///< Short wavelength (blue) IOR.
};

/**
 * @brief The per-wavelength IOR split a dispersion value asks for.
 * @param ior The material's base IOR.
 * @param dispersion Dispersion value (`20 / Abbe number`).
 * @return Red/green/blue IORs around @p ior.
 *
 * The reference uses the Abbe definition `(n_D - 1) / V_d` as the F-to-C spread and distributes
 * it symmetrically around the reference IOR: red below, blue above. That is the local
 * approximation the screen-space refraction march offsets by; it is not a spectral path tracer.
 */
[[nodiscard]] inline DispersionSample dispersionIor(float ior, float dispersion) noexcept
{
	const float safeIor = std::max(ior, 1.0f);
	const float safeDispersion = std::max(dispersion, 0.0f);
	if (safeDispersion <= 0.0f) {
		return DispersionSample { safeIor, safeIor, safeIor };
	}
	const float abbe = 20.0f / safeDispersion;
	const float spread = (safeIor - 1.0f) / std::max(abbe, 1.0f);
	return DispersionSample { safeIor - 0.5f * spread, safeIor, safeIor + 0.5f * spread };
}

/**
 * @brief The Charlie sheen distribution from `KHR_materials_sheen`.
 * @param roughness Sheen roughness in `[0, 1]`.
 * @param nDotH `N·H`, clamped to `[0, 1]`.
 */
[[nodiscard]] inline float charlieSheen(float roughness, float nDotH) noexcept
{
	const float alpha = std::max(roughness * roughness, 1e-6f);
	const float inverse = 1.0f / alpha;
	const float cos2 = Elv::Util::clamp01(nDotH * nDotH);
	const float sin2 = std::max(1.0f - cos2, 0.0078125f);
	return (2.0f + inverse) * std::pow(sin2, inverse * 0.5f) / (2.0f * kPi);
}

/**
 * @brief The Charlie sheen visibility term.
 * @param nDotL `N·L`, @param nDotV `N·V`.
 */
[[nodiscard]] inline float sheenVisibility(float nDotL, float nDotV) noexcept
{
	return 1.0f / std::max(4.0f * (nDotL + nDotV - nDotL * nDotV), 0.001f);
}

/**
 * @brief The core surface function: `shadePbr` plus the material surface lobes.
 * @param surface The fragment's inputs (albedo already includes the base-colour product).
 * @param lights The directional light and ambient term.
 * @param material The base metallic-roughness pair.
 * @param materialSurface The material surface values for this fragment (`MaterialSurfaceSample::from`).
 * @return Linear outgoing radiance, ready for the tonemap and the output transform.
 *
 * The order is the one the parameters imply, and each step is stated rather than implied:
 *
 * 1. **Transmission and the volume tint the reflected lobe.** `albedo *= (1 - transmission)` (what
 *    passes through is not scattered back), and the volume's Beer-Lambert tint multiplies the
 *    result.
 * 2. **Iridescence moves the dielectric F0** - the extension's own definition - and `shadePbr`
 *    reads it from `MaterialSample::dielectricF0`, so the base lobe needs no second code path.
 * 3. **The clearcoat lobe** is added last, outside the base, as a second specular reflection.
 * 4. **The sheen lobe** is added on top of that, and vanishes at normal incidence by construction.
 *
 * An `unlit` surface returns its albedo and *nothing else*, exactly like `shadePbr`: a decal is not
 * iridescent because its material carries extension parameters.
 */
[[nodiscard]] inline glm::vec3 shadeMaterial(const SurfaceInputs& surface, const LightSet& lights,
											 const MaterialSample& material,
											 const MaterialSurfaceSample& materialSurface) noexcept
{
	if (surface.unlit) {
		return surface.albedo;
	}

	// 1. What leaves through the surface is not reflected by it.
	const float transmission = Elv::Util::clamp01(materialSurface.transmission);
	SurfaceInputs base = surface;
	base.albedo = glm::max(surface.albedo * (1.0f - transmission), glm::vec3(0.0f));

	// 2. The final F0 the surface features ask for: specular/IOR, then the thin-film tint applied
	// to the combined F0 (including metals), with a dielectric floor so a black metal keeps colour.
	MaterialSample sample = material;
	const float iridescence = Elv::Util::clamp01(materialSurface.iridescence);
	const glm::vec3 film = glm::mix(glm::vec3(1.0f),
		thinFilmTint(materialSurface.iridescenceThickness, materialSurface.iridescenceIor),
		iridescence);
	const glm::vec3 baseF0 = glm::mix(
		glm::clamp(materialSurface.dielectricF0, glm::vec3(0.0f), glm::vec3(1.0f)),
		base.albedo, Elv::Util::clamp01(material.metallic));
	const float metallic = Elv::Util::clamp01(material.metallic);
	const glm::vec3 filmFloor = glm::mix(glm::vec3(kDielectricF0), glm::vec3(0.35f), metallic);
	const glm::vec3 iridescentF0 = glm::min(
		glm::max(baseF0, filmFloor) * film, glm::vec3(1.0f));
	sample.surfaceF0 = glm::mix(baseF0, iridescentF0, iridescence);
	sample.dielectricF0 = glm::clamp(materialSurface.dielectricF0 * film,
		glm::vec3(0.0f), glm::vec3(1.0f));
	sample.anisotropyStrength = Elv::Util::clamp01(materialSurface.anisotropy);
	sample.anisotropyRotation = materialSurface.anisotropyRotation;

	glm::vec3 radiance = shadePbr(base, lights, sample);

	// 3, 4 and 5 need a lit fragment; a back-facing light contributes nothing to a lobe.
	const glm::fvec3 n = shadingNormal(surface);
	const glm::fvec3 l = glm::normalize(lights.directional.direction);
	const glm::fvec3 view = glm::normalize(surface.viewDirection);
	const float nDotL = Elv::Util::clamp01(glm::dot(n, l));
	const float nDotV = Elv::Util::clamp01(glm::dot(n, view));
	const float shadow = Elv::Util::clamp01(surface.shadow);
	// Sheen sits under clearcoat: add its direct Charlie lobe and the ambient rim before the coat.
	const float sheenRim = std::pow(1.0f - nDotV, 5.0f) * (0.5f + 0.5f * materialSurface.sheenRoughness);
	if (materialSurface.sheenColour != glm::vec3(0.0f)) {
		if (nDotL > 0.0f) {
			const glm::fvec3 h = glm::normalize(view + l);
			const float nDotH = Elv::Util::clamp01(glm::dot(n, h));
			const float d = charlieSheen(materialSurface.sheenRoughness, nDotH);
			const float vis = sheenVisibility(nDotL, nDotV);
			radiance += materialSurface.sheenColour * (d * vis * nDotL * shadow)
				* lights.directional.colour;
		}
		radiance += materialSurface.sheenColour * sheenRim
			* glm::max(lights.ambient, glm::vec3(0.25f)) * 0.35f;
	}
	// Clearcoat layers over the base and sheen using the dielectric Fresnel at N·V.
	if (materialSurface.clearcoat > 0.0f) {
		SurfaceInputs coatSurface = surface;
		coatSurface.normalSample = materialSurface.clearcoatNormal;
		coatSurface.normalScale = surface.normalScale * materialSurface.clearcoatNormalScale;
		const glm::fvec3 coatN = shadingNormal(coatSurface);
		const glm::fvec3 h = glm::normalize(view + l);
		const float coatNdotL = Elv::Util::clamp01(glm::dot(coatN, l));
		const float coatNdotH = Elv::Util::clamp01(glm::dot(coatN, h));
		const float coatNdotV = Elv::Util::clamp01(glm::dot(coatN, view));
		const float coatFresnel = kDielectricF0
			+ (1.0f - kDielectricF0) * std::pow(1.0f - coatNdotV, 5.0f);
		const float coatWeight = Elv::Util::clamp01(materialSurface.clearcoat * coatFresnel);
		radiance *= (1.0f - coatWeight);
		if (nDotL > 0.0f && coatNdotL > 0.0f) {
			const float alpha = ggxAlpha(materialSurface.clearcoatRoughness);
			const float d = distributionGgx(coatNdotH, alpha);
			const float vis = visibilitySmithGgx(coatNdotV, coatNdotL, alpha);
			radiance += glm::vec3(coatWeight * d * vis * coatNdotL * shadow)
						* lights.directional.colour;
		}
	}
	radiance *= volumeTransmittance(materialSurface);
	if (materialSurface.scatterStrength > 0.0f && transmission > 0.0f) {
		// Thin-surface scattered transmission: lit by the directional and ambient terms through
		// the multiscatter tint, independent of the volume absorption applied to the base lobe.
		const glm::vec3 scatterTint = materialSurface.multiscatterColour
			* (materialSurface.scatterStrength * transmission);
		radiance += scatterTint * (lights.directional.colour * (nDotL * shadow)
			+ lights.ambient);
	}
	return radiance;
}

} // namespace Material
} // namespace Lotte

#endif // LTEMATERIALSURFACE_HPP

