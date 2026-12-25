#ifndef LTESHADING_HPP
#define LTESHADING_HPP
/**
 * @file LteShading.hpp
 * @brief The surface function: the one place a material sample becomes outgoing radiance.
 *
 * This is seam §3.3 of `docs/graphics/RENDERING_ROADMAP.md`, and it is the third and last of
 * them. `MaterialDescription` is *data* - glTF's metallic-roughness inputs plus the resolved
 * render state - and what the tree did not have was the function those inputs feed:
 *
 * ```text
 * shade(SurfaceInputs, LightSet) -> vec3
 * ```
 *
 * Everything from Lambert to Cook-Torrance is a variant of that one function, and this header
 * starts the ladder at its first rung: **Lambert**, in linear space, with one directional light
 * and an ambient term. §5.2 of the roadmap calls that tier 0, and it is what makes the first
 * forward pass show something with a physically meaningful number in it - a white surface
 * facing a white light returns `1 / pi`, not `1`.
 *
 * @section lte_shading_reference The CPU reference
 *
 * @ref Lotte::Material::shade is the definition, not an approximation of one: the fragment shader in
 * `Lotte/Shaders/lambert.frag.hlsl` is its transcription, and `UnitTests '[shading]'` pins the
 * arithmetic on both sides (frozen rows here, the cross-compiled GLSL's constants there). §1 of
 * the roadmap refuses a technique whose CPU half cannot be tested without a GPU; this header is
 * that half - header-only, device-free, and buildable in a suite that has no backend at all.
 *
 * @section lte_shading_conventions What the vectors mean
 *
 * - `direction` points **from the surface towards the light** and need not be unit length; the
 *   shader normalizes it per fragment, and so does the reference.
 * - `SurfaceInputs::geometricNormal` is the *geometric* normal, in world space. Step 3 of §7 adds
 *   the shading normal (normal mapping); until then the two are the same vector, and keeping the
 *   name honest now means the TBN work has a field to fill rather than a struct to change.
 * - Colour is **linear radiance**. Nothing in this header applies gamma or a tonemap: those are
 *   output transforms and they belong to the composite pass (`Gfx::ColorGradingPass`), which is
 *   the ordering §5.7 asks for.
 *
 * @section lte_shading_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the surface description a caller fills this from | `Lotte::Material::MaterialDescription` (`baseColourFactor`, `unlit`), whose field-to-input mapping is §3.3's table | a second material model |
 * | the `[0, 1]` clamp on `N·L` | `Elv::Util::clamp01` (`Elvavena/Util/Math/ElvMathUtil.hpp`) | a private `clamp` |
 * | vectors, the dot product, normalization | `glm` | a hand-written vector type |
 * | the surface function's variant | this header, extended in place (GGX in step 3) | a second shading entry point per model |
 *
 * `SurfaceConstants` is the shader's `b1` uniform rather than a new material: it holds the subset
 * of a `MaterialDescription` the Lambert shader reads, laid out as std140 expects.
 */
#include <Lotte/LotteLib.hpp>
#include <Elvavena/Util/Math/ElvMathUtil.hpp>
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string_view>

namespace Lotte {
namespace Material {

/**
 * @brief Lambert's cosine law's normalization: `1 / pi`.
 *
 * A Lambertian surface with albedo `a` under radiance `L` reflects `a * L / pi`, because its BRDF
 * is `a / pi` - that is what makes a white surface under a uniform white environment return
 * exactly the environment's radiance instead of `pi` times it (§7 item 3's white-furnace check).
 * The shader writes the same number, and `[shading]` compares the two.
 */
inline constexpr float kPi = 3.141592653589793f;
/** @brief `1 / pi`, the factor a Lambertian BRDF carries. */
inline constexpr float kPiInverse = 0.3183098861837907f;

/**
 * @brief The exponent applied to the clamped cosine.
 *
 * `1` is Lambert. The constant exists now rather than at step 3 because the exponent is the one
 * number that separates Lambert from Phong's falloff, and the test that compares the shader's
 * constants with these cannot compare a constant that does not exist yet. Changing it is a change
 * to *both* sides, which is exactly the point.
 */
inline constexpr float kLambertExponent = 1.0f;

/**
 * @brief One point on a surface, as the surface function sees it.
 *
 * `albedo` is the *result* of §3.3's product (`baseColourFactor` x base-colour texture x vertex
 * colour): the reference is handed the product because that is what a fragment is handed after
 * interpolation. A caller holding a @ref SurfaceConstants block builds it with
 * @ref SurfaceConstants::inputs instead of multiplying by hand.
 */
struct SurfaceInputs {
	/// @brief World-space position of the fragment; unused by Lambert, needed by every later term.
	glm::fvec3 worldPosition { 0.0f };
	/// @brief World-space geometric normal; normalized by @ref shade, so scale does not matter.
	glm::fvec3 geometricNormal { 0.0f, 1.0f, 0.0f };
	/// @brief Linear albedo, `baseColourFactor` x texture x vertex colour.
	glm::fvec3 albedo { 1.0f, 1.0f, 1.0f };
	/// @brief Unit vector **from** the fragment **towards** the camera, world space.
	///
	/// Lambert ignores it; every specular term needs it. It is part of the inputs rather than an
	/// argument because the shader gets it from the frame block, and because a caller that shades a
	/// surface from a known eye point should not have to remember which argument order it takes.
	glm::fvec3 viewDirection { 0.0f, 0.0f, 1.0f };
	/// @brief Surface tangent in world space; projected onto the normal's plane by
	///        @ref shadingNormal, so it does not have to be perpendicular or unit length.
	glm::fvec3 tangent { 1.0f, 0.0f, 0.0f };
	/// @brief Tangent-space normal sample, `+z` out of the surface, each component in `[-1, 1]`.
	///
	/// The default is the flat normal, and @ref shadingNormal maps it back to `geometricNormal`
	/// exactly - so a surface without a normal map needs no branch.
	glm::fvec3 normalSample { 0.0f, 0.0f, 1.0f };
	/// @brief `MaterialDescription::normalScale`: how far the sample may tilt the normal.
	float normalScale = 1.0f;
	/// @brief When set, the surface function returns @ref albedo unchanged (glTF's unlit flag).
	bool unlit = false;
	/// @brief Visibility of the **direct** light, `1` lit to `0` fully shadowed.
	///
	/// This is the number a shadow lookup produces (`DirectionalShadowMap::visibility`,
	/// `ShadowPass`/`lambert.frag.hlsl` for the GPU half), and it scales the directional term only:
	/// the ambient term stands in for the environment the shadow map does not see, so occluding it
	/// here would double-count what screen-space occlusion (§5.4) multiplies later. Default `1` is
	/// "no map", which keeps every Lambert/GGX row from before shadows unchanged.
	float shadow = 1.0f;
};

/** @brief A directional light: a direction and the radiance arriving from it. */
struct DirectionalLight {
	/// @brief Direction **towards** the light, in world space; need not be unit length.
	glm::fvec3 direction { 0.0f, 1.0f, 0.0f };
	/// @brief Linear radiance arriving along @ref direction.
	glm::fvec3 colour { 1.0f, 1.0f, 1.0f };
};

/**
 * @brief Everything that lights a surface: one directional light and an ambient term.
 *
 * §5.2 of the roadmap records why this is a *set* and not a light list: `LteLightClusters` assigns
 * light **bounds** to cells and carries no colour, intensity or type, so the record that turns the
 * grid into lighting is a later, separate piece. Step 2 needs exactly one directional light - the
 * sun every scene starts with - plus the ambient term that keeps the unlit side from being black.
 */
struct LightSet {
	/// @brief The scene's directional light.
	DirectionalLight directional;
	/// @brief Radiance added to every surface regardless of orientation (the ambient term).
	glm::fvec3 ambient { 0.0f };
};

/**
 * @brief Ratio of the specular reflectance of a dielectric at normal incidence: glTF's 4%.
 *
 * `F0` for a non-metal, and the value `metallic` mixes towards `albedo`. It is 0.04 rather than
 * the textbook 1.5 as well: everyone quotes the same number because it is what water and glass do,
 * and a renderer that used 0.02 would look subtly wrong next to every reference image. It is
 * declared above `MaterialSample` because that sample's default is this value, and
 * `LteMaterialModel.hpp` mirrors it as `kDefaultDielectricF0` for the description side.
 */
inline constexpr float kDielectricF0 = 0.04f;

/**
 * @brief The metallic-roughness pair of one fragment.
 *
 * The subset of `MaterialDescription` that the GGX path reads. `metallic` is glTF's metallic
 * factor, `roughness` its perceptual (not squared) roughness.
 */
struct MaterialSample {
	/// @brief 0 for a dielectric, 1 for a metal; values between are not physical but are allowed.
	float metallic = 0.0f;
	/// @brief Perceptual roughness in `[0, 1]`; `ggxAlpha` squares it.
	float roughness = 0.5f;
	/**
	 * @brief Dielectric reflectance at normal incidence, per channel, in `[0, 1]`.
	 *
	 * `kDielectricF0` is the default, and every row frozen before step 3 measures 4 %. The field
	 * exists because `KHR_materials_specular` and `KHR_materials_iridescence` make F0 a material
	 * parameter (`MaterialDescription::dielectricF0`), and it is per channel because the surface features
	 * tint it - a scalar would force a lossy collapse at the one place that has the information.
	 */
	glm::fvec3 dielectricF0 { kDielectricF0, kDielectricF0, kDielectricF0 };
	/// @brief Final base F0 when a surface feature (iridescence) has already combined it; `< 0` uses
	/// the default `mix(dielectricF0, albedo, metallic)`.
	glm::fvec3 surfaceF0 { -1.0f, -1.0f, -1.0f };
	/// @brief Anisotropic GGX strength, `[0, 1]`; `0` leaves the isotropic lobe unchanged.
	float anisotropyStrength = 0.0f;
	/// @brief Rotation of the anisotropic tangent frame in radians.
	float anisotropyRotation = 0.0f;
};

/**
 * @brief The surface function's per-draw constants, in the layout the shader's `b1` block expects.
 *
 * The fragment shader declares these as `cbuffer Surface : register(b1) { float4 baseColour;
 * uint4 flags; float4 surfaceParameters; float4 emissive; }` - 64 bytes, std140-aligned, which is
 * what `Kld::UniformBufferBindingLayout` names and what @ref Lotte::Gfx::ForwardPass uploads.
 * `flags.w` is reserved for the target's output contract: `0` writes display-referred sRGB (the
 * legacy RGBA8 surface), `1` writes linear HDR radiance for the post chain.
 */
struct SurfaceConstants {
	/// @brief Linear base-colour factor; `rgb` is the albedo multiplier, `a` the opacity.
	glm::fvec4 baseColour { 1.0f, 1.0f, 1.0f, 1.0f };
	/// @brief Bit flags; `x` is 1 for an unlit surface. A uniform block has no `bool`, and one
	///        `uint4` is the std140-friendly form of a flag word.
	glm::uvec4 flags { 0u, 0u, 0u, 0u };
	/// @brief Surface parameters: `x` metallic, `y` perceptual roughness, `z` normal scale, `w` unused.
	///
	/// Added with the GGX step: the metallic-roughness pair and `normalScale` are three floats that
	/// every fragment needs, and a fourth alignment slot costs nothing next to a second block.
	glm::fvec4 surfaceParameters { 0.0f, 0.5f, 1.0f, 0.0f };
	/// @brief Emissive radiance: `rgb` is the factor, `a` is `emissiveStrength`.
	///
	/// The emissive texture, when present, multiplies this factor; the shader adds the result after
	/// the lit terms and before tonemapping. The product is in `Material::EmissiveReferenceNits`
	/// (100 nits a reference white): `lambert.frag.hlsl` and `wboit_common.hlsl` multiply the
	/// authored `rgb * a` by that constant, so an authored white `1.0` is a 100-nit emitter, and
	/// the CPU twins are `Material::emissiveRadiance` / `Material::isEmitter`.
	glm::fvec4 emissive { 0.0f, 0.0f, 0.0f, 0.0f };

	/// @brief Bit of @ref flags that mirrors `MaterialDescription::unlit`.
	static constexpr std::uint32_t UnlitFlag = 1u;
	/// @brief Bit of @ref flags that enables the alpha cut-out test.
	static constexpr std::uint32_t AlphaTestFlag = 2u;
	/// @brief Value of `flags.w` that asks the shader to write linear HDR radiance instead of sRGB.
	static constexpr std::uint32_t HdrOutputFlag = 1u;

	/**
	 * @brief The alpha reference from @ref surfaceParameters (`w`).
	 * @return The cutoff in `[0, 1]`.
	 */
	[[nodiscard]] float alphaReference() const noexcept { return surfaceParameters.w; }

	/**
	 * @brief Applies the alpha cut-out contract the fragment shader implements.
	 * @param alpha Interpolated opacity, `baseColour.a * vertexColour.a`.
	 * @return True when the fragment survives; true unconditionally when the flag is clear.
	 */
	[[nodiscard]] bool passesAlphaTest(float alpha) const noexcept
	{
		return (flags.y & AlphaTestFlag) == 0u || alpha >= alphaReference();
	}

	/**
	 * @brief Builds the reference inputs from the same constants the shader reads.
	 * @param worldPosition World-space fragment position.
	 * @param normal World-space geometric normal.
	 * @param vertexColour Interpolated vertex colour; white when the layout has none.
	 * @param visibility Direct-light shadow factor from a map lookup; `1` when there is no map.
	 * @return The inputs @ref shade takes, with `albedo` computed exactly as the shader does it.
	 */
	[[nodiscard]] SurfaceInputs inputs(glm::fvec3 worldPosition, glm::fvec3 normal,
									   glm::fvec3 vertexColour = glm::fvec3(1.0f),
									   float visibility = 1.0f) const noexcept
	{
		SurfaceInputs surface;
		surface.worldPosition = worldPosition;
		surface.geometricNormal = normal;
		surface.albedo = glm::fvec3(baseColour) * vertexColour;
		surface.normalScale = surfaceParameters.z;
		surface.unlit = (flags.x & UnlitFlag) != 0u;
		surface.shadow = visibility;
		return surface;
	}

	/**
	 * @brief The metallic-roughness pair the GGX path reads from @ref surfaceParameters.
	 * @return `metallic` and perceptual `roughness`, as uploaded.
	 */
	[[nodiscard]] MaterialSample material() const noexcept
	{
		MaterialSample sample;
		sample.metallic = surfaceParameters.x;
		sample.roughness = surfaceParameters.y;
		return sample;
	}
};

/// @brief The block must stay one 64-byte uniform block, as the shader declares it.
static_assert(sizeof(SurfaceConstants) == 64,
			  "SurfaceConstants must stay one 64-byte std140 uniform block");

/**
 * @brief The roughness the GGX path refuses to go below.
 *
 * `alpha = roughness²` in the GGX denominator, so a zero roughness is a perfect mirror with an
 * infinite peak - no sampler can hit it and a naive renderer produces fireflies. glTF 2.0 says an
 * implementation "MAY clamp" the value; this is that clamp, shared by the reference and the shader.
 */
inline constexpr float kMinRoughness = 0.045f;

/**
 * @brief The directional-albedo floor the multiple-scattering compensation divides by.
 *
 * `r` is the single-scatter lobe's directional albedo, read from the BRDF fit or the BRDF LUT.
 * The fit's minimum over the unit square is about 0.45, so the clamp never moves a sane value:
 * it only keeps `1 / r` finite for a degenerate input.
 */
inline constexpr float kMinSpecularEnergy = 0.05f;

/**
 * @brief The split-sum BRDF integral, as Karis' analytic fit.
 * @param nDotV `clamp(N·V, 0, 1)`.
 * @param roughness Perceptual roughness.
 * @return `(scale, bias)` such that `prefiltered * (F0 * scale + bias)` is the specular term.
 *
 * The split-sum approximation factors the environment integral into a prefiltered radiance lookup
 * and this two-number function of `N·V` and roughness. The full version is an offline LUT (the
 * GPU twin is `ibl_brdf.comp.hlsl`, written into the BRDF LUT texture); the fit below is the
 * on-the-fly replacement and the CPU reference for the LUT.
 *
 * The fit follows the single-scatter GGX lobe, which loses energy to multiple scattering at high
 * roughness: for `F0 = 1` the sum falls to about 0.45 at roughness 1, and `scale + bias` is that
 * lost fraction's complement - the directional albedo `r` the compensation of
 * @ref specularMultiscatterScale divides by. `[ibl]` pins both halves.
 */
[[nodiscard]] inline glm::fvec2 integrateBrdf(float nDotV, float roughness) noexcept
{
	const float clampedV = Elv::Util::clamp01(nDotV);
	const float clampedRoughness = Elv::Util::clamp01(roughness);
	// The two fit vectors, from "Real Shading in Unreal Engine 4" §4.
	const glm::fvec4 c0 { -1.0f, -0.0275f, -0.572f, 0.022f };
	const glm::fvec4 c1 { 1.0f, 0.0425f, 1.04f, -0.04f };
	const glm::fvec4 r = clampedRoughness * c0 + c1;
	const float a004 = std::min(r.x * r.x, std::exp2(-9.28f * clampedV)) * r.x + r.y;
	return glm::fvec2(-1.04f, 1.04f) * a004 + glm::fvec2(r.z, r.w);
}

/**
 * @brief The single-scatter GGX lobe's directional albedo `r(N·V, roughness)` at `F0 = 1`.
 * @param nDotV `clamp(N·V, 0, 1)`.
 * @param roughness Perceptual roughness.
 * @return `r`, clamped to at least @ref kMinSpecularEnergy.
 *
 * `r` is the split-sum pair's sum: with `F0 = 1` the pair's `scale + bias` is exactly the energy
 * the lobe reflects, so the BRDF LUT (whose `x + y` are the same numbers) already carries it - the
 * shader reads `brdf.x + brdf.y` from the LUT or from the fit and needs no extra channel.
 */
[[nodiscard]] inline float specularDirectionalAlbedo(float nDotV, float roughness) noexcept
{
	const glm::fvec2 brdf = integrateBrdf(nDotV, roughness);
	return std::max(brdf.x + brdf.y, kMinSpecularEnergy);
}

/**
 * @brief The multiple-scattering energy compensation: the factor the specular lobe is scaled by.
 * @param f0 Reflectance at normal incidence.
 * @param directionalAlbedo `r`, from @ref specularDirectionalAlbedo or the BRDF LUT.
 * @return `1 + f0 (1/r - 1)`, per channel.
 *
 * A single-scatter microfacet lobe loses the energy that should have been scattered a second time;
 * scaling the lobe by `1 + f0 (1/r - 1)` puts the missing energy back as extra single-scattered
 * energy. With `f0 = 1` the lobe's `r` comes back as exactly 1 at every roughness (the white
 * furnace of §5.2), and a small `f0` is boosted proportionally less. `f0` is clamped into `[0, 1]`
 * for the same reason Fresnel is: a reflectance outside that range is not a surface.
 */
[[nodiscard]] inline glm::fvec3 specularMultiscatterScale(const glm::fvec3& f0,
		float directionalAlbedo) noexcept
{
	const float energy = std::max(directionalAlbedo, kMinSpecularEnergy);
	const float boost = 1.0f / energy - 1.0f;
	return glm::fvec3(1.0f) + glm::clamp(f0, glm::fvec3(0.0f), glm::fvec3(1.0f)) * boost;
}


/**
 * @brief GGX's `alpha`, from perceptual roughness: `roughness²`, clamped.
 * @param roughness Perceptual roughness; clamped to `[kMinRoughness, 1]`.
 * @return The `alpha` every GGX term takes.
 */
[[nodiscard]] inline float ggxAlpha(float roughness) noexcept
{
	const float clamped = std::clamp(roughness, kMinRoughness, 1.0f);
	return clamped * clamped;
}

/**
 * @brief The GGX normal distribution function: how much of the microsurface faces `h`.
 * @param nDotH `clamp(N·H, 0, 1)`.
 * @param alpha Broadness, from @ref ggxAlpha.
 * @return `alpha² / (pi * ((N·H)² (alpha² - 1) + 1)²)`, which integrates to 1 against `N·H`.
 */
[[nodiscard]] inline float distributionGgx(float nDotH, float alpha) noexcept
{
	const float a2 = alpha * alpha;
	const float d = nDotH * nDotH * (a2 - 1.0f) + 1.0f;
	return a2 / (kPi * d * d);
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
	const float denominator = (hDotT * hDotT) / (at * at) + (hDotB * hDotB) / (ab * ab)
		+ nDotH * nDotH;
	return 1.0f / (kPi * at * ab * denominator * denominator);
}

/**
 * @brief The height-correlated Smith visibility for GGX: `G / (4 N·L N·V)`.
 * @param nDotV `clamp(N·V, 0, 1)`.
 * @param nDotL `clamp(N·L, 0, 1)`.
 * @param alpha Broadness, from @ref ggxAlpha.
 * @return The visibility term, already divided by the `4 N·L N·V` that the BRDF needs.
 *
 * Using the height-correlated form rather than two independent `G1`s keeps the term from
 * darkening grazing angles, and folding the denominator in means the caller writes
 * `D * V * F` - which is how the shader reads too.
 */
[[nodiscard]] inline float visibilitySmithGgx(float nDotV, float nDotL, float alpha) noexcept
{
	const float oneMinusA2 = 1.0f - alpha * alpha;
	const float vSquare = nDotV * nDotV * oneMinusA2 + alpha * alpha;
	const float lSquare = nDotL * nDotL * oneMinusA2 + alpha * alpha;
	return 0.5f / (nDotL * std::sqrt(vSquare) + nDotV * std::sqrt(lSquare));
}

/**
 * @brief Anisotropic GGX visibility, matching the KHR_materials_anisotropy sample implementation.
 * @param nDotV `N·V`, @param nDotL `N·L`.
 * @param tDotV `T·V`, @param bDotV `B·V`, @param tDotL `T·L`, @param bDotL `B·L`.
 * @param alphaT,alphaB Linear roughness along the tangent and bitangent directions.
 * @return `clamp(0.5 / (GGX(V) + GGX(L)), 0, 1)`.
 */
[[nodiscard]] inline float visibilitySmithGgxAnisotropic(float nDotV, float nDotL,
		float tDotV, float bDotV, float tDotL, float bDotL, float alphaT, float alphaB) noexcept
{
	const float ggxV = nDotL * std::sqrt((alphaT * tDotV) * (alphaT * tDotV)
		+ (alphaB * bDotV) * (alphaB * bDotV) + nDotV * nDotV);
	const float ggxL = nDotV * std::sqrt((alphaT * tDotL) * (alphaT * tDotL)
		+ (alphaB * bDotL) * (alphaB * bDotL) + nDotL * nDotL);
	return std::clamp(0.5f / std::max(ggxV + ggxL, 1e-8f), 0.0f, 1.0f);
}

/**
 * @brief Schlick's Fresnel approximation.
 * @param vDotH `clamp(V·H, 0, 1)`.
 * @param f0 Reflectance at normal incidence: @ref kDielectricF0 for a dielectric, albedo for a metal.
 * @return `f0 + (1 - f0) (1 - V·H)⁵`, which goes to 1 at grazing incidence - every surface is a
 *         mirror when you look at it edge-on.
 */
[[nodiscard]] inline float fresnelSchlick(float vDotH, float f0) noexcept
{
	const float f = std::pow(1.0f - vDotH, 5.0f);
	return f0 + (1.0f - f0) * f;
}

/**
 * @brief A unit vector, or @p fallback when @p direction has no length.
 * @param direction Vector to normalize; need not be unit length.
 * @param fallback Value returned when the squared length is under the `1e-20` guard.
 * @return `normalize(direction)`, or @p fallback.
 *
 * The NaN guard of the surface references and of their shader twin (`normalizeOr` in
 * `pbr_shading.hlsl`): `normalize(0)`, `rsqrt(0)` and `0 / 0` all yield a NaN, and a *clamp does
 * not remove it*. `saturate(NaN)` is not defined by any spec - a target that lowers it to
 * `min(max(x, 0), 1)` gives 0 or 1 depending on how its min/max is implemented, a `clamp()`
 * call to the driver's GLSL gives whatever it gives - while this side's `Elv::Util::clamp01`
 * propagates the NaN (`value < 0 ? 0 : (value > 1 ? 1 : value)` falls through to `value`). So the
 * guard sits *before* the hazard: a length test with a documented fallback, never a clamp after
 * the fact. `[shading][nan]` pins both halves - the guarded helpers return their fallback, and
 * `clamp01` is shown to propagate a NaN rather than hide it.
 */
[[nodiscard]] inline glm::fvec3 normalizeOr(const glm::fvec3& direction,
											const glm::fvec3& fallback) noexcept
{
	const float lengthSquared = glm::dot(direction, direction);
	// `!(x > guard)` and not `x <= guard`: a NaN length takes the fallback as well, and an
	// infinite one does too - `inf * (1 / inf)` would be `inf * 0`, a NaN, so the guard has to
	// exclude it rather than rely on the reciprocal being finite.
	if (!(lengthSquared > 1e-20f) || !std::isfinite(lengthSquared)) {
		return fallback;
	}
	return direction * (1.0f / std::sqrt(lengthSquared));
}

/**
 * @brief Decodes an RGB normal-map texel into a tangent-space sample.
 * @param encoded Stored RGB in `[0, 1]`, the convention every normal map uses.
 * @return A unit sample in `[-1, 1]` per component, ready for @ref shadingNormal.
 *
 * The `2 * value - 1` decode is a texture-sampling detail, not a second normal model; the shader
 * performs the same expression after its fetch, and the reference keeps it here so a test can pin
 * the flat `(0.5, 0.5, 1)` texel to `(0, 0, 1)`.
 */
[[nodiscard]] inline glm::fvec3 decodeNormalSample(const glm::fvec3& encoded) noexcept
{
	return normalizeOr(encoded * 2.0f - 1.0f, glm::fvec3(0.0f, 0.0f, 1.0f));
}

/**
 * @brief The shading normal: the geometric normal perturbed by a tangent-space sample.
 * @param surface Fragment inputs; `tangent` is projected onto the plane `geometricNormal` defines.
 * @return A unit normal. With the default `normalSample == (0, 0, 1)` it *is* the geometric normal.
 *
 * The sample is in the glTF convention: `+x` is the tangent, `+y` the bitangent, `+z` out of the
 * surface, each component in `[-1, 1]` (an encoded texture channel is `2 * value - 1`). `normalScale`
 * scales the xy part, which is exactly `MaterialDescription::normalScale`.
 */
[[nodiscard]] inline glm::fvec3 shadingNormal(const SurfaceInputs& surface) noexcept
{
	// Every normalisation here is guarded (`normalizeOr`): a zero geometric normal, a tangent that
	// runs parallel to it and a zero-length blend are all NaN hazards, not clamps to rely on.
	const glm::fvec3 up(0.0f, 1.0f, 0.0f);
	const glm::fvec3 n = normalizeOr(surface.geometricNormal, up);
	const glm::fvec3 projected = surface.tangent - n * glm::dot(n, surface.tangent);
	// The fallback tangent is any unit vector perpendicular to the normal; `up` is not one when the
	// normal is `up` itself, so the helper picks the other axis the way `shadePbr`'s anisotropy
	// frame does.
	const glm::fvec3 tangentFallback = std::abs(n.y) < 0.999f
		? glm::cross(up, n) : glm::cross(glm::fvec3(1.0f, 0.0f, 0.0f), n);
	const glm::fvec3 tangent = normalizeOr(projected, tangentFallback);
	const glm::fvec3 bitangent = glm::cross(n, tangent);
	const glm::fvec3 sample = glm::fvec3(surface.normalSample.x * surface.normalScale,
										 surface.normalSample.y * surface.normalScale,
										 surface.normalSample.z);
	return normalizeOr(tangent * sample.x + bitangent * sample.y + n * sample.z, n);
}

/**
 * @brief Builds a tangent-space normal from a height-field gradient.
 * @param heightGradient `(dh/du, dh/dv)` in normalized height units per UV unit.
 * @param strength Bump strength; `0` returns the flat `(0, 0, 1)` normal.
 * @return A unit tangent-space normal, `+z` out of the surface.
 *
 * A bump map is a height field differentiated in the fragment shader and fed through the
 * same `shadingNormal` TBN path as an authored normal map. `n = normalize(-dh/du, -dh/dv, 1 / strength)`
 * keeps the relative slope convention of Blinn's formulation.
 */
[[nodiscard]] inline glm::fvec3 bumpNormal(const glm::fvec2& heightGradient,
					   float strength = 1.0f) noexcept
{
	if (!(strength > 0.0f)) {
		return glm::fvec3(0.0f, 0.0f, 1.0f);
	}
	return glm::normalize(glm::fvec3(-heightGradient.x * strength,
					 -heightGradient.y * strength, 1.0f));
}

/**
 * @brief Estimates the height gradient from four neighbouring height samples.
 * @param left,right,down,up Heights at `u-1/u+1/v-1/v+1`, in any consistent unit.
 * @param texelSize World or UV distance between adjacent samples; clamped positive.
 * @param strength Bump strength.
 */
[[nodiscard]] inline glm::fvec3 bumpNormalFromHeights(float left, float right, float down,
						       float up, float texelSize = 1.0f,
						       float strength = 1.0f) noexcept
{
	const float step = std::max(texelSize, 1e-6f);
	const glm::fvec2 gradient((right - left) / (2.0f * step),
				  (up - down) / (2.0f * step));
	return bumpNormal(gradient, strength);
}

/**
 * @brief How a detail normal map is combined with the base normal (roadmap §5.1).
 *
 * Both blends take two unit tangent-space normals (`+z` out of the surface) and return a unit
 * normal, so the result feeds `SurfaceInputs::normalSample` and `shadingNormal` maps it into the
 * TBN exactly as a single normal map would. See @ref blendDetailNormal.
 */
enum class DetailNormalBlend : std::uint8_t {
	/// `normalize(vec3(base.xy + detail.xy, base.z * detail.z))` - the common cheap blend
	/// ("UDN", the Unity/Unreal detail-normal default). It tilts the base normal by the detail
	/// without reorienting it, so a steep base flattens the detail.
	Udn,
	/// Reoriented normal mapping (Barré-Brisebois & Hill, "Blending in Detail", 2012):
	/// `t = base + (0, 0, 1)`, `u = detail * (-1, -1, 1)`, `r = normalize(t * dot(t, u) - u * t.z)`.
	/// The detail is applied *in the base normal's frame*, so it survives a steeply tilted base.
	Reoriented
};

/// @brief Name of one @ref DetailNormalBlend (`"udn"` / `"reoriented"`).
[[nodiscard]] inline constexpr std::string_view detailNormalBlendName(
		DetailNormalBlend blend) noexcept
{
	switch (blend) {
	case DetailNormalBlend::Udn: return "udn";
	case DetailNormalBlend::Reoriented: return "reoriented";
	}
	return "reoriented";
}

/// @brief Parses one @ref DetailNormalBlend name (`"udn"`, `"reoriented"` or `"rnm"`).
[[nodiscard]] inline bool parseDetailNormalBlend(std::string_view name,
		DetailNormalBlend& blend) noexcept
{
	if (name == "udn") { blend = DetailNormalBlend::Udn; return true; }
	if (name == "reoriented" || name == "rnm") {
		blend = DetailNormalBlend::Reoriented;
		return true;
	}
	return false;
}

/**
 * @brief Blends a detail normal into a base normal, both tangent-space with `+z` out.
 * @param base The base normal map's sample (a unit tangent-space normal; `(0, 0, 1)` when the
 *        material has no base normal map).
 * @param detail The detail normal map's sample (a unit tangent-space normal).
 * @param blend @ref DetailNormalBlend::Udn or @ref DetailNormalBlend::Reoriented.
 * @param strength How far the detail may tilt, `[0, 1]`; the detail sample is flattened towards
 *        `(0, 0, 1)` by it, so `0` returns @p base unchanged and `1` is the full sample.
 * @return A unit tangent-space normal.
 *
 * Both blends are exact identities for a flat detail (`(0, 0, 1)` returns @p base) and both reduce
 * to the detail sample for a flat base - the properties `[shading][normal]` pins, beside the one
 * they differ on: a detail applied on a steeply tilted base keeps its own slope with RNM and is
 * flattened by UDN.
 */
[[nodiscard]] inline glm::fvec3 blendDetailNormal(const glm::fvec3& base, const glm::fvec3& detail,
		DetailNormalBlend blend = DetailNormalBlend::Reoriented, float strength = 1.0f) noexcept
{
	const float baseLength = glm::length(base);
	const glm::fvec3 b = baseLength > 1e-6f ? base / baseLength : glm::fvec3(0.0f, 0.0f, 1.0f);
	const float amount = Elv::Util::clamp01(strength);
	if (!(amount > 0.0f)) {
		return b;
	}
	const float detailLength = glm::length(detail);
	const glm::fvec3 d = detailLength > 1e-6f ? detail / detailLength
											  : glm::fvec3(0.0f, 0.0f, 1.0f);
	// Strength flattens the detail sample towards the neutral normal before the blend, so a
	// partial strength moves the result continuously from `base` to the full blend.
	const glm::fvec3 flat(0.0f, 0.0f, 1.0f);
	const glm::fvec3 mixed = flat * (1.0f - amount) + d * amount;
	const float mixedLength = glm::length(mixed);
	const glm::fvec3 u0 = mixedLength > 1e-6f ? mixed / mixedLength : flat;
	if (blend == DetailNormalBlend::Udn) {
		const glm::fvec3 result = glm::fvec3(b.x + u0.x, b.y + u0.y, b.z * u0.z);
		const float length = glm::length(result);
		return length > 1e-6f ? result / length : b;
	}
	// Reoriented normal mapping: rotate the detail into the base's frame (the `(-1, -1, 1)`
	// mirror makes `u` the detail's copy reflected about the base's tangent plane).
	const glm::fvec3 t(b.x, b.y, b.z + 1.0f);
	const glm::fvec3 u(-u0.x, -u0.y, u0.z);
	const float tDotU = glm::dot(t, u);
	const glm::fvec3 result = t * tDotU - u * t.z;
	const float length = glm::length(result);
	return length > 1e-6f ? result / length : b;
}

/**
 * @brief The surface function: Lambert, in linear space.
 * @param surface The fragment's inputs.
 * @param lights The directional light and the ambient term.
 * @return Linear outgoing radiance, ready for the tonemap and the output transform.
 *
 * `albedo * (kPiInverse * pow(clamp(N·L, 0, 1), kLambertExponent) * lightColour + ambient)`, which
 * is §7.2's specification, term for term. An `unlit` surface returns @ref SurfaceInputs::albedo
 * unchanged - that is `KHR_materials_unlit`, and it must bypass the lighting rather than use a
 * light of zero, because an unlit surface keeps its own colour in a scene with no light at all.
 *
 * @note No gamma, no tonemap, no dithering. A caller that writes the result straight into an
 *       `RGBA8U` target gets a linear value stored as if it were sRGB; the roadmap's trap list is
 *       explicit that the output transform happens once, at the end of the chain.
 */
[[nodiscard]] inline glm::fvec3 shade(const SurfaceInputs& surface, const LightSet& lights) noexcept
{
	if (surface.unlit)
		return surface.albedo;

	// The shader normalizes both vectors per fragment; normalizing here keeps the reference's
	// answer independent of how the caller built them (an unnormalized normal is a common bug,
	// and it must not move these numbers). A zero-length vector takes the documented fallback
	// instead of `normalize(0)`'s NaN (`normalizeOr`, `[shading][nan]`).
	const glm::fvec3 normal = normalizeOr(surface.geometricNormal, glm::fvec3(0.0f, 1.0f, 0.0f));
	const glm::fvec3 toLight = normalizeOr(lights.directional.direction, glm::fvec3(0.0f, 1.0f, 0.0f));
	const float cosine =
		std::pow(Elv::Util::clamp01(glm::dot(normal, toLight)), kLambertExponent);
	// The shadow factor scales the direct term and nothing else; the clamp is the shader's.
	const float visibility = Elv::Util::clamp01(surface.shadow);
	return surface.albedo * (kPiInverse * cosine * visibility * lights.directional.colour +
							 lights.ambient);
}

/**
 * @brief Blinn-Phong CPU reference: the legacy compatibility rung of the BRDF ladder.
 * @param surface Fragment inputs; normally shaded with @ref shadingNormal.
 * @param lights Directional light and ambient.
 * @param shininess Specular exponent; clamped to at least `0`.
 * @param specularStrength Scale of the normalised Blinn-Phong specular lobe.
 * @return Linear radiance. Unlit surfaces return @p surface.albedo unchanged.
 *
 * This is deliberately CPU-only: it exists so a legacy `.lss`/Assimp material can be compared
 * against the shipping GGX model with the same light set, without adding a shader variant.
 * The specular lobe is `((shininess + 8) / 8pi) * pow(N·H, shininess) * N·L`, the normalized
 * Blinn-Phong form, scaled by the light's shadow visibility.
 */
[[nodiscard]] inline glm::fvec3 shadeBlinnPhong(const SurfaceInputs& surface,
						 const LightSet& lights,
						 float shininess = 32.0f,
						 float specularStrength = 0.5f) noexcept
{
	if (surface.unlit) {
		return surface.albedo;
	}
	const glm::fvec3 n = shadingNormal(surface);
	// Guarded normalisation: a zero-length light or view vector is a NaN hazard, and a clamp is
	// not a sanitiser (`normalizeOr`, `[shading][nan]`).
	const glm::fvec3 l = normalizeOr(lights.directional.direction, glm::fvec3(0.0f, 1.0f, 0.0f));
	const glm::fvec3 v = normalizeOr(surface.viewDirection, glm::fvec3(0.0f, 0.0f, 1.0f));
	const float nDotL = Elv::Util::clamp01(glm::dot(n, l));
	const float visibility = Elv::Util::clamp01(surface.shadow);
	const glm::fvec3 diffuse =
		surface.albedo * (kPiInverse * nDotL * visibility * lights.directional.colour);
	const float exponent = std::max(shininess, 0.0f);
	// `v + l` is zero when the light sits exactly behind the eye: the half vector falls back to
	// the shading normal instead of `normalize(0)`'s NaN.
	const glm::fvec3 h = normalizeOr(v + l, n);
	const float nDotH = Elv::Util::clamp01(glm::dot(n, h));
	const float normalization = (exponent + 8.0f) / (8.0f * kPi);
	const glm::fvec3 specular = lights.directional.colour
		* (std::max(specularStrength, 0.0f) * normalization
		   * std::pow(nDotH, exponent) * nDotL * visibility);
	return diffuse + specular + surface.albedo * lights.ambient;
}

/**
 * @brief The surface function: Cook-Torrance GGX, in linear space.
 * @param surface The fragment's inputs; @ref SurfaceInputs::viewDirection is required here.
 * @param lights The directional light and the ambient term.
 * @param material The fragment's metallic-roughness pair.
 * @return Linear outgoing radiance, ready for the tonemap and the output transform.
 *
 * The shipping model, and §5.2's rung 3:
 *
 * ```text
 * F0      = mix(vec3(kDielectricF0), albedo, metallic)
 * F       = FresnelSchlick(V·H, F0)
 * specular = D(GGX) * V(Smith, height-correlated) * F
 * diffuse  = (1 - F) * (1 - metallic) * albedo / pi
 * radiance = (diffuse + specular) * (N·L) * lightColour + albedo * (1 - metallic) * ambient
 * ```
 *
 * Two details are deliberate. `(1 - F)` on the diffuse is the energy split: light that the
 * specular lobe reflects is not re-emitted as diffuse, which is what keeps a grazing dielectric
 * from being brighter than the light that hits it. The ambient term is `albedo * ambient`, without
 * a `1/pi`, because it stands in for the *integral* over a uniform environment: a white Lambertian
 * surface under radiance `E` returns exactly `E`, which is §7 item 3's white-furnace check (a
 * point light's `1/pi` would make a white room grey).
 *
 * @note Nothing here applies gamma. `linearToSrgb` is the output transform and it happens once, at
 *       the end of the chain - see @ref linearToSrgb.
 */
[[nodiscard]] inline glm::fvec3 shadePbr(const SurfaceInputs& surface, const LightSet& lights,
										 const MaterialSample& material) noexcept
{
	if (surface.unlit)
		return surface.albedo;

	const float metallic = Elv::Util::clamp01(material.metallic);
	const glm::fvec3 albedo = glm::max(surface.albedo, glm::fvec3(0.0f));
	// `kDielectricF0` unless the material's extensions moved it (`KHR_materials_specular`, and the
	// thin-film tint of `KHR_materials_iridescence`); a metal ignores it entirely unless
	// `surfaceF0` already carries the feature-modified result.
	const glm::fvec3 computedF0 = glm::mix(
		glm::clamp(material.dielectricF0, glm::fvec3(0.0f), glm::fvec3(1.0f)), albedo, metallic);
	const glm::fvec3 f0 = material.surfaceF0.x >= 0.0f ? material.surfaceF0 : computedF0;

	const glm::fvec3 n = shadingNormal(surface);
	// Guarded normalisation: a zero-length light or view vector is a NaN hazard, and a clamp is
	// not a sanitiser (`normalizeOr`, `[shading][nan]`).
	const glm::fvec3 l = normalizeOr(lights.directional.direction, glm::fvec3(0.0f, 1.0f, 0.0f));
	const glm::fvec3 v = normalizeOr(surface.viewDirection, glm::fvec3(0.0f, 0.0f, 1.0f));
	// `v + l` is zero when the light sits exactly behind the eye: the half vector falls back to
	// the shading normal instead of `normalize(0)`'s NaN.
	const glm::fvec3 h = normalizeOr(v + l, n);
	const float nDotL = Elv::Util::clamp01(glm::dot(n, l));
	const float nDotV = Elv::Util::clamp01(glm::dot(n, v));
	const float nDotH = Elv::Util::clamp01(glm::dot(n, h));
	const float vDotH = Elv::Util::clamp01(glm::dot(v, h));
	const float alpha = ggxAlpha(material.roughness);

	// A back-facing light or eye contributes nothing; testing once here keeps the D and V terms
	// from being handed a zero that the 1/x would turn into an infinity.
	if (nDotL <= 0.0f || nDotV <= 0.0f) {
		return albedo * (1.0f - metallic) * lights.ambient;
	}

	const float anisotropyStrength = Elv::Util::clamp01(material.anisotropyStrength);
	float d = distributionGgx(nDotH, alpha);
	float vis = visibilitySmithGgx(nDotV, nDotL, alpha);
	if (anisotropyStrength > 0.0f) {
		glm::fvec3 axis = surface.tangent - n * glm::dot(n, surface.tangent);
		if (glm::dot(axis, axis) < 1e-8f) {
			const glm::fvec3 helper = std::abs(n.y) < 0.999f
				? glm::fvec3(0.0f, 1.0f, 0.0f) : glm::fvec3(1.0f, 0.0f, 0.0f);
			axis = glm::cross(helper, n);
		}
		axis = glm::normalize(axis);
		const glm::fvec3 bitangent = glm::normalize(glm::cross(n, axis));
		const float rotation = material.anisotropyRotation;
		const float cosine = std::cos(rotation);
		const float sine = std::sin(rotation);
		const glm::fvec3 anisoT = glm::normalize(axis * cosine + bitangent * sine);
		const glm::fvec3 anisoB = glm::normalize(glm::cross(n, anisoT));
		const float alphaT = std::max(glm::mix(alpha, 1.0f,
			anisotropyStrength * anisotropyStrength), 1e-4f);
		const float alphaB = std::max(alpha, 1e-4f);
		d = distributionGgxAnisotropic(nDotH, glm::dot(h, anisoT), glm::dot(h, anisoB),
			alphaT, alphaB);
		vis = visibilitySmithGgxAnisotropic(nDotV, nDotL, glm::dot(anisoT, v),
			glm::dot(anisoB, v), glm::dot(anisoT, l), glm::dot(anisoB, l), alphaT, alphaB);
	}
	const glm::fvec3 f = glm::fvec3(fresnelSchlick(vDotH, f0.x), fresnelSchlick(vDotH, f0.y),
									fresnelSchlick(vDotH, f0.z));
	// Multiple-scattering compensation (§5.2): the single-scatter lobe loses energy at high
	// roughness, and `1 + f0 (1/r - 1)` scales it back up. `r` is the lobe's directional albedo at
	// this `N·V` - the quantity the split-sum pair's `scale + bias` carries for `F0 = 1`.
	const glm::fvec3 specular = f * (d * vis)
		* specularMultiscatterScale(f0, specularDirectionalAlbedo(nDotV, material.roughness));
	const glm::fvec3 diffuse = (glm::fvec3(1.0f) - f) * (1.0f - metallic) * albedo * kPiInverse;

	// The shadow factor is the direct term's visibility: the ambient term stands in for the
	// environment, not for the light the map casts, so it is never scaled (`shade` says the same).
	const float visibility = Elv::Util::clamp01(surface.shadow);
	return (diffuse + specular) * (nDotL * visibility * lights.directional.colour)
		   + albedo * (1.0f - metallic) * lights.ambient;
}

/**
 * @brief Decodes one sRGB-encoded channel to linear.
 * @param encoded Stored channel value in `[0, 1]`.
 * @return Linear value.
 *
 * The piecewise curve, not a `pow(x, 2.2)`: the linear segment near black is what keeps dark
 * gradients from banding, and glTF, PNG and every reference image use it.
 */
[[nodiscard]] inline float srgbToLinear(float encoded) noexcept
{
	return encoded <= 0.04045f ? encoded / 12.92f
							   : std::pow((encoded + 0.055f) / 1.055f, 2.4f);
}

/**
 * @brief Encodes one linear channel to sRGB.
 * @param linear Linear value; clamped to `[0, 1]` first, so an HDR value needs the tonemap.
 * @return Stored channel value.
 */
[[nodiscard]] inline float linearToSrgb(float linear) noexcept
{
	const float value = Elv::Util::clamp01(linear);
	return value <= 0.0031308f ? value * 12.92f
							   : 1.055f * std::pow(value, 1.0f / 2.4f) - 0.055f;
}

/// @brief @ref srgbToLinear per channel; what a base-colour texture sample needs.
[[nodiscard]] inline glm::fvec3 srgbToLinear(const glm::fvec3& encoded) noexcept
{
	return glm::fvec3(srgbToLinear(encoded.x), srgbToLinear(encoded.y), srgbToLinear(encoded.z));
}

/**
 * @brief @ref linearToSrgb per channel: **the** output transform.
 *
 * Called once, by the composite pass, on the tonemapped image - and nowhere else. A shader that
 * applied it early would make every blend, bloom and CLUT operate on encoded values, which is the
 * trap `docs/graphics/RENDERING_ROADMAP.md` §5.7 names.
 */
[[nodiscard]] inline glm::fvec3 linearToSrgb(const glm::fvec3& linear) noexcept
{
	return glm::fvec3(linearToSrgb(linear.x), linearToSrgb(linear.y), linearToSrgb(linear.z));
}

} // namespace Material
} // namespace Lotte

#endif // LTESHADING_HPP
