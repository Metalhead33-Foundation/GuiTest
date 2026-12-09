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
		sample.dielectricF0 = extensions.dielectricF0();
		return sample;
	}

	/**
	 * @brief Builds the sample from the factors and one packed extension texel.
	 * @param extensions The material's extension block.
	 * @param texel `r` clearcoat, `g` clearcoat roughness, `b` transmission, `a` thickness.
	 * @return The modulated sample.
	 *
	 * The packing is this tree's convention, stated here because it is the one thing a texture
	 * cannot describe about itself: the four factors that have a map ride in one RGBA texel, the way
	 * glTF's own extension textures are laid out.
	 */
	[[nodiscard]] static ExtendedSample from(const MaterialExtensions& extensions,
											 const glm::fvec4& texel) noexcept
	{
		ExtendedSample sample = from(extensions);
		sample.clearcoat *= Elv::Util::clamp01(texel.r);
		sample.clearcoatRoughness *= Elv::Util::clamp01(texel.g);
		sample.transmission *= Elv::Util::clamp01(texel.b);
		sample.thickness *= std::max(texel.a, 0.0f);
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

	// 3 and 4 need a lit fragment; a back-facing light contributes nothing to either lobe.
	const glm::fvec3 n = shadingNormal(surface);
	const glm::fvec3 l = glm::normalize(lights.directional.direction);
	const float nDotL = Elv::Util::clamp01(glm::dot(n, l));
	if (nDotL > 0.0f && extended.clearcoat > 0.0f) {
		const glm::fvec3 v = glm::normalize(surface.viewDirection);
		const glm::fvec3 h = glm::normalize(v + l);
		const float nDotH = Elv::Util::clamp01(glm::dot(n, h));
		const float nDotV = Elv::Util::clamp01(glm::dot(n, v));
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
	return radiance * volumeTransmittance(extended);
}

} // namespace Material
} // namespace Lotte

#endif // LTEMATERIALEXTENSIONS_HPP

