#ifndef LTEMATERIALEXTENSIONS_HPP
#define LTEMATERIALEXTENSIONS_HPP
/**
 * @file LteMaterialExtensions.hpp
 * @brief The glTF extension *lobes*: the reference shading for the data `MaterialExtensions` carries.
 *
 * `docs/graphics/RENDERING_ROADMAP.md` §5.2's rule is that an extension "must extend the
 * description, not fork it". `LteMaterialModel.hpp` holds the data (`MaterialExtensions`, a
 * `MaterialFeature` bit per family, inside the one `MaterialDescription`); this header is the other
 * half - the CPU reference that says what those numbers *do*, so the shader that eventually reads
 * them has a definition to transcribe instead of an invention to guess at.
 *
 * @section lte_material_extensions_model What each lobe is, and what it is not
 *
 * | Extension | The reference's term | Honest limit |
 * |---|---|---|
 * | clearcoat | a second GGX lobe with `F0 = 0.04` and the layer's own roughness, added on top of the base | no separate layer normal, no energy taken from the base lobe |
 * | sheen | a retroreflective rim: `sheenColour * (1 - N.L)^5`, so it vanishes head-on and grows to grazing | not the Charlie distribution; it is the cheap directional lobe, and it never adds more than `sheenColourFactor` |
 * | transmission | the reflected albedo is scaled by `(1 - transmission)`: a transmissive surface scatters less light *back* | refraction itself is a transmission target and a later pass; what lands here is the reduction of the reflected lobe |
 * | volume | Beer-Lambert per channel: `attenuationColour ^ (thickness / attenuationDistance)` | no ray-marched thickness; the caller supplies it |
 * | iridescence | a thin-film tint mixed into the **dielectric F0** - exactly what the extension says it does | a two-wave interference approximation, no Fresnel amplitude, no multiple internal reflections |
 * | specular | the dielectric F0 becomes `min(0.04 * factor, 1) * colour` | none: this one is exact |
 * | anisotropy, dispersion | carried as data and reported by `MaterialExtensions::features()` | not in the reference - a second distribution and a per-wavelength IOR are separate lobes, and inventing half of them here would be worse than naming the gap |
 *
 * @section lte_material_extensions_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the parameters | `MaterialExtensions`, `MaterialFeature` (`LteMaterialModel.hpp`) | a second extension struct |
 * | the base BRDF | `shadePbr`, `MaterialSample`, `SurfaceInputs`, `LightSet` (`LteShading.hpp`) | a second shading entry point for extended materials |
 * | the lobes' building blocks | `ggxAlpha`, `distributionGgx`, `visibilitySmithGgx`, `fresnelSchlick`, `shadingNormal` | a second GGX |
 * | the `[0, 1]` clamps | `Elv::Util::clamp01` | a private `clamp` |
 * | vectors | `glm` | a hand-rolled vector type |
 *
 * `shadeExtended` is the *only* extended entry point: a material without extensions goes through
 * `shadePbr` unchanged, and one with extensions goes through the same function plus the terms below.
 * A per-extension `shadeClearcoat`/`shadeSheen`/... set would be the forked shading model §5.2 warns
 * about.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Material/LteMaterialModel.hpp>
#include <Lotte/Material/LteShading.hpp>
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>

namespace Lotte {
namespace Material {

/**
 * @brief The per-fragment values the extension textures produce, as the reference reads them.
 *
 * The description holds *factors*; the textures multiply them. This struct is the product, which is
 * what a fragment actually has: one number per layer, already modulated by its map. Splitting the
 * two is what lets the reference take a texel-free sample (`from(extensions)`, the factors alone)
 * and a textured one (`from(extensions, texel)`) without a second code path.
 */
/**
 * @brief One sample from each named extension texture slot, with glTF's channel contract.
 *
 * The glTF extension maps are **separate textures with their own channels and samplers**, not one
 * packed RGBA texel. This struct is the resolved per-slot sampling record: each member is the
 * component (or components) read from the named `TextureSlot`, already normalised to the range
 * documented on the member. Neutral defaults are `1` (or `(1, 1, 1)` / `(0, 0, 1)`), so a caller
 * with an unbound slot passes the identity and a material with no maps gets its factors unchanged.
 * sRGB colour maps arrive as **raw encoded values**; `ExtendedSample::from` linearises them, which
 * is the same contract `baseColourTexture` follows.
 */
struct ExtensionTextureSamples {
	float clearcoat = 1.0f;                 ///< `TextureSlot::Clearcoat` R intensity.
	float clearcoatRoughness = 1.0f;        ///< `TextureSlot::ClearcoatRoughness` G roughness.
	glm::vec3 clearcoatNormal { 0.0f, 0.0f, 1.0f }; ///< `TextureSlot::ClearcoatNormal` decoded RGB normal.
	glm::vec3 sheenColour { 1.0f, 1.0f, 1.0f };   ///< `TextureSlot::SheenColour` raw sRGB RGB.
	float sheenRoughness = 1.0f;            ///< `TextureSlot::SheenRoughness` A roughness.
	float transmission = 1.0f;              ///< `TextureSlot::Transmission` R fraction.
	float thickness = 1.0f;                 ///< `TextureSlot::Thickness` G thickness.
	float iridescence = 1.0f;               ///< `TextureSlot::Iridescence` R factor.
	float iridescenceThickness = 0.5f;      ///< `TextureSlot::IridescenceThickness` G in `[0, 1]`.
	glm::vec2 anisotropyDirection { 1.0f, 0.0f }; ///< `TextureSlot::Anisotropy` RG direction.
	float anisotropyStrength = 1.0f;        ///< `TextureSlot::Anisotropy` B strength.
	float specular = 1.0f;                  ///< `TextureSlot::Specular` A factor.
	glm::vec3 specularColour { 1.0f, 1.0f, 1.0f }; ///< `TextureSlot::SpecularColour` raw sRGB RGB.
};

struct ExtendedSample {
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
	/// @brief Volume thickness in metres.
	float thickness = 0.0f;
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
	/// @brief Clearcoat normal-map scale from `KHR_materials_clearcoat`.
	float clearcoatNormalScale = 1.0f;
	/// @brief The dielectric F0 the base lobe should use.
	glm::vec3 dielectricF0 { kDielectricF0, kDielectricF0, kDielectricF0 };

	/**
	 * @brief Builds the sample from the description's factors, with no texture modulation.
	 * @param extensions The material's extension block.
	 * @return A sample whose thin-film thickness is the middle of the description's range.
	 */
	[[nodiscard]] static ExtendedSample from(const MaterialExtensions& extensions) noexcept
	{
		ExtendedSample sample;
		sample.clearcoat = extensions.clearcoatFactor;
		sample.clearcoatRoughness = extensions.clearcoatRoughness;
		sample.sheenColour = extensions.sheenColourFactor;
		sample.sheenRoughness = extensions.sheenRoughness;
		sample.transmission = extensions.transmissionFactor;
		sample.thickness = extensions.thicknessFactor;
		sample.attenuationColour = extensions.attenuationColour;
		sample.attenuationDistance = extensions.attenuationDistance;
		sample.iridescence = extensions.iridescenceFactor;
		sample.iridescenceThickness =
			0.5f * (extensions.iridescenceThicknessMinimum + extensions.iridescenceThicknessMaximum);
		sample.iridescenceIor = extensions.iridescenceIor;
		sample.anisotropy = extensions.anisotropyStrength;
		sample.anisotropyRotation = extensions.anisotropyRotation;
		sample.clearcoatNormal = glm::vec3(0.0f, 0.0f, 1.0f);
		sample.clearcoatNormalScale = extensions.clearcoatNormalScale;
		sample.dielectricF0 = extensions.dielectricF0();
		return sample;
	}

	/**
	 * @brief Builds the sample from the factors and one sample per named extension texture slot.
	 * @param extensions The material's extension block.
	 * @param samples The per-slot samples, in @ref ExtensionTextureSamples' channel contract.
	 * @return The modulated sample.
	 */
	[[nodiscard]] static ExtendedSample from(const MaterialExtensions& extensions,
											 const ExtensionTextureSamples& samples) noexcept
	{
		ExtendedSample sample = from(extensions);
		sample.clearcoat *= Elv::Util::clamp01(samples.clearcoat);
		sample.clearcoatRoughness *= Elv::Util::clamp01(samples.clearcoatRoughness);
		sample.clearcoatNormal = samples.clearcoatNormal;
		sample.sheenColour *= srgbToLinear(glm::max(samples.sheenColour, glm::vec3(0.0f)));
		sample.sheenRoughness *= Elv::Util::clamp01(samples.sheenRoughness);
		sample.transmission *= Elv::Util::clamp01(samples.transmission);
		sample.thickness *= std::max(samples.thickness, 0.0f);
		sample.iridescence *= Elv::Util::clamp01(samples.iridescence);
		sample.iridescenceThickness =
			glm::mix(extensions.iridescenceThicknessMinimum,
					 extensions.iridescenceThicknessMaximum,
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
			extensions.dielectricF0() * specularFactor * specularColour, glm::vec3(1.0f));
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
[[nodiscard]] inline glm::vec3 volumeTransmittance(const ExtendedSample& sample,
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


/** @brief Per-channel IORs produced by `KHR_materials_dispersion`. */
struct DispersionSample {
	float red = 1.5f;   ///< Long wavelength (red) IOR.
	float green = 1.5f; ///< Reference wavelength (green) IOR.
	float blue = 1.5f;  ///< Short wavelength (blue) IOR.
};

/**
 * @brief The per-wavelength IOR split a dispersion value asks for.
 * @param ior The material's base IOR.
 * @param dispersion `KHR_materials_dispersion` value (`20 / Abbe number`).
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
 * @brief Anisotropic GGX distribution, the stretched-highlight lobe.
 * @param nDotH Cosine between the shading normal and the half-vector.
 * @param hDotT Half-vector component along the anisotropic tangent.
 * @param hDotB Half-vector component along the anisotropic bitangent.
 * @param alphaT Tangent-direction roughness (GGX alpha).
 * @param alphaB Bitangent-direction roughness (GGX alpha).
 * @return The distribution value.
 */
[[nodiscard]] inline float distributionGgxAnisotropic(float nDotH, float hDotT, float hDotB,
													   float alphaT, float alphaB) noexcept
{
	const float at = std::max(alphaT, 1e-4f);
	const float ab = std::max(alphaB, 1e-4f);
	const float denominator = (hDotT * hDotT) / (at * at) + (hDotB * hDotB) / (ab * ab) +
							  nDotH * nDotH;
	return 1.0f / (kPi * at * ab * denominator * denominator);
}

/**
 * @brief The extended surface function: `shadePbr` plus the extension lobes.
 * @param surface The fragment's inputs (albedo already includes the base-colour product).
 * @param lights The directional light and ambient term.
 * @param material The base metallic-roughness pair.
 * @param extended The extension values for this fragment (`ExtendedSample::from`).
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
[[nodiscard]] inline glm::vec3 shadeExtended(const SurfaceInputs& surface, const LightSet& lights,
											 const MaterialSample& material,
											 const ExtendedSample& extended) noexcept
{
	if (surface.unlit) {
		return surface.albedo;
	}

	// 1. What leaves through the surface is not reflected by it.
	const float transmission = Elv::Util::clamp01(extended.transmission);
	SurfaceInputs base = surface;
	base.albedo = glm::max(surface.albedo * (1.0f - transmission), glm::vec3(0.0f));

	// 2. The dielectric F0 the extensions ask for: the specular factor and the thin-film tint.
	MaterialSample sample = material;
	const glm::vec3 film =
		glm::mix(glm::vec3(1.0f), thinFilmTint(extended.iridescenceThickness, extended.iridescenceIor),
				 Elv::Util::clamp01(extended.iridescence));
	sample.dielectricF0 =
		glm::clamp(extended.dielectricF0 * film, glm::vec3(0.0f), glm::vec3(1.0f));

	glm::vec3 radiance = shadePbr(base, lights, sample);

	// 3, 4 and 5 need a lit fragment; a back-facing light contributes nothing to a lobe.
	const glm::fvec3 n = shadingNormal(surface);
	const glm::fvec3 l = glm::normalize(lights.directional.direction);
	const float nDotL = Elv::Util::clamp01(glm::dot(n, l));
	if (nDotL > 0.0f && extended.clearcoat > 0.0f) {
		SurfaceInputs coatSurface = surface;
		coatSurface.normalSample = extended.clearcoatNormal;
		coatSurface.normalScale = surface.normalScale * extended.clearcoatNormalScale;
		const glm::fvec3 coatN = shadingNormal(coatSurface);
		const glm::fvec3 v = glm::normalize(surface.viewDirection);
		const glm::fvec3 h = glm::normalize(v + l);
		const float nDotH = Elv::Util::clamp01(glm::dot(coatN, h));
		const float nDotV = Elv::Util::clamp01(glm::dot(coatN, v));
		const float vDotH = Elv::Util::clamp01(glm::dot(v, h));
		const float alpha = ggxAlpha(extended.clearcoatRoughness);
		const float d = distributionGgx(nDotH, alpha);
		const float vis = visibilitySmithGgx(nDotV, nDotL, alpha);
		const float f = fresnelSchlick(vDotH, kDielectricF0);
		const float shadow = Elv::Util::clamp01(surface.shadow);
		radiance += glm::vec3(extended.clearcoat * d * vis * f * nDotL * shadow)
					* lights.directional.colour;
	}
	if (nDotL > 0.0f && extended.sheenColour != glm::vec3(0.0f)) {
		// Retroreflection: no sheen head-on, all of it at grazing.
		const float rim = std::pow(1.0f - nDotL, 5.0f);
		const float shadow = Elv::Util::clamp01(surface.shadow);
		radiance += extended.sheenColour * (rim * nDotL * shadow) * lights.directional.colour;
	}
	const float anisotropyStrength = Elv::Util::clamp01(extended.anisotropy);
	if (nDotL > 0.0f && anisotropyStrength > 0.0f) {
		// The stretched-highlight lobe: anisotropic GGX on a rotated tangent frame. It is added
		// beside the isotropic base lobe in the reference so the two stay independently testable.
		glm::fvec3 tangent = surface.tangent - n * glm::dot(n, surface.tangent);
		if (glm::dot(tangent, tangent) < 1e-8f) {
			const glm::fvec3 helper = std::abs(n.y) < 0.999f
				? glm::fvec3(0.0f, 1.0f, 0.0f) : glm::fvec3(1.0f, 0.0f, 0.0f);
			tangent = glm::cross(helper, n);
		}
		tangent = glm::normalize(tangent);
		const glm::fvec3 bitangent = glm::normalize(glm::cross(n, tangent));
		const float rotation = extended.anisotropyRotation;
		const float c = std::cos(rotation);
		const float s = std::sin(rotation);
		const glm::fvec3 t = tangent * c + bitangent * s;
		const glm::fvec3 b = -tangent * s + bitangent * c;
		const glm::fvec3 v = glm::normalize(surface.viewDirection);
		const glm::fvec3 h = glm::normalize(v + l);
		const float nDotH = Elv::Util::clamp01(glm::dot(n, h));
		const float nDotV = Elv::Util::clamp01(glm::dot(n, v));
		const float vDotH = Elv::Util::clamp01(glm::dot(v, h));
		const float alpha = ggxAlpha(material.roughness);
		const float alphaT = std::max(alpha * (1.0f - 0.75f * anisotropyStrength), 1e-3f);
		const float alphaB = std::max(alpha * (1.0f + 0.75f * anisotropyStrength), 1e-3f);
		const float d = distributionGgxAnisotropic(nDotH, glm::dot(h, t), glm::dot(h, b),
													alphaT, alphaB);
		const float vis = visibilitySmithGgx(nDotV, nDotL, std::max(alphaT, alphaB));
		const float fresnelPower = std::pow(1.0f - vDotH, 5.0f);
		const glm::fvec3 f =
			sample.dielectricF0 + (glm::fvec3(1.0f) - sample.dielectricF0) * fresnelPower;
		const float shadow = Elv::Util::clamp01(surface.shadow);
		radiance += anisotropyStrength * d * vis * f * (nDotL * shadow)
					* lights.directional.colour;
	}
	return radiance * volumeTransmittance(extended);
}

} // namespace Material
} // namespace Lotte

#endif // LTEMATERIALEXTENSIONS_HPP

