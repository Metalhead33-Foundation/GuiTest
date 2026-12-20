#ifndef LTESHELL_HPP
#define LTESHELL_HPP
/**
 * @file LteShell.hpp
 * @brief The shell-texturing model: layer height/offset, strand coverage, AO and LOD.
 *
 * Shell texturing draws `N` copies of a mesh, each extruded along the vertex normal by a layer
 * height, and alpha-tests a procedural strand mask per layer (fur, foliage, anything with a
 * fibrous silhouette). The method follows Acerola's `Shell.shader`
 * (<https://github.com/GarrettGunnell/Shell-Texturing>, MIT): `shellHeight = (layer / count) ^
 * heightAttenuation`, a cell-hashed strand radius `strandThickness * (rand - height)` against the
 * cell distance, and `saturate(pow(h, aoAttenuation) + aoBias)` for the shell AO. What is *not*
 * Acerola's is the lighting: the shells go through `Material::shadePbr` (PBR), with only the AO
 * and the coverage being shell-specific, and the strand mask is a continuous coverage instead of a
 * binary discard so a caller can anti-alias it or feed it to hashed alpha.
 *
 * This header is the CPU reference; `Lotte/Shaders/shell.vert.hlsl` and `shell.frag.hlsl`
 * transcribe the same formulas, and `Gfx::ShellPass` (`GFX/LteShellPass.hpp`) records the draws.
 * `LteMaterialSurface.hpp` re-includes this header, so a translation unit that included the
 * surface header still sees `ShellSettings`/`shellOffset`/`shellOpacity` - which is where they
 * lived before the shell pass arrived.
 *
 * @section lte_shell_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the per-cell strand seed | `Euph::Util::cellRandom2D` (`Euphemy/Util/EuphNoise.hpp`), whose HLSL twin is `procCellRandom2D` | a third cell hash |
 * | the `[0, 1]` clamps | `Elv::Util::clamp01` (`Elvavena/Util/Math/ElvMathUtil.hpp`) | a private clamp |
 * | the radiance of a shell layer | `shadePbr`, `SurfaceInputs`, `LightSet`, `MaterialSample` (`LteShading.hpp`) | a second shading entry point or a half-Lambert |
 * | vectors | `glm` | a hand-written vector type |
 * | the settings struct | this header, extended in place with defaulted fields | a second shell settings type |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Material/LteShading.hpp>
#include <Elvavena/Util/Math/ElvMathUtil.hpp>
#include <Euphemy/Util/EuphNoise.hpp>
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace Lotte {
namespace Material {

/** @brief Seed the strand cell hash is evaluated with; fixed so the mask never animates. */
inline constexpr std::uint32_t kShellStrandSeed = 0u;

/**
 * @brief Shell-texture presentation settings for fur/foliage style layers.
 *
 * The first three fields are the original surface-detail seam and keep their defaults, so a
 * caller that only set `layers`/`thickness`/`density` keeps the linear offset and the volume
 * opacity it had; every field added with the shell pass is defaulted to the Acerola values.
 */
struct ShellSettings {
	std::uint32_t layers = 8;          ///< Number of shell layers; outermost is `layers - 1`.
	float thickness = 0.05f;           ///< Total normal-direction thickness of the shell stack.
	float density = 0.5f;              ///< Strand cells per UV unit (also scales `shellOpacity` volume).
	float heightAttenuation = 1.0f;    ///< Exponent on the normalised layer height `t = layer / (count - 1)`.
	float curvature = 1.0f;            ///< Exponent on the displacement attenuation (`pow(h, curvature)`).
	float displacementStrength = 0.0f; ///< Length of the curvature displacement along its direction.
	float noiseMin = 0.2f;             ///< Shortest strand, as a fraction of the cell (`rand` low end).
	float noiseMax = 1.0f;             ///< Longest strand, as a fraction of the cell (`rand` high end).
	float strandThickness = 0.5f;      ///< Radius of a strand cell at full strength, in cell units.
	float aoAttenuation = 2.0f;        ///< Exponent on the shell-height AO (`pow(h, aoAttenuation)`).
	float aoBias = 0.0f;               ///< Additive AO bias (in-scattering/fog lift at the base).
	float lodDistance = 25.0f;         ///< Beyond this view distance the layer count is halved.
	std::uint32_t minLayers = 2;       ///< Floor the LOD halving never goes below.
	/// @brief How far the shading normal tilts towards the strand tip at the outermost layer
	///        (`0` keeps the geometric normal); see @ref shellBentNormal.
	float bentNormalStrength = 0.0f;
};

/**
 * @brief Normalised, attenuated height of shell @p layer in `[0, 1]`.
 * @param layer Shell index; clamped to `layerCount - 1`.
 * @param layerCount Total shell layers of the draw.
 * @param settings Height attenuation exponent.
 * @return `pow(layer / (layerCount - 1), heightAttenuation)`; `0` for layer 0 and `layerCount <= 1`.
 *
 * Layer 0 is the base mesh (no offset), so every offset/extrusion helper is zero there by
 * construction, and the function is non-decreasing in @p layer for a non-negative exponent.
 */
[[nodiscard]] inline float shellLayerHeight(std::uint32_t layer, std::uint32_t layerCount,
		const ShellSettings& settings = {}) noexcept
{
	if (layerCount <= 1u || layer == 0u) {
		return 0.0f;
	}
	const float t = float(std::min(layer, layerCount - 1u)) / float(layerCount - 1u);
	return std::pow(Elv::Util::clamp01(t), std::max(settings.heightAttenuation, 0.0f));
}

/**
 * @brief World-space offset of shell @p layer: the normal extrusion plus the curvature tip.
 * @param normal Unit vertex normal (the extrusion direction).
 * @param displacementDirection Direction the tips bend towards; only used with a non-zero
 *        `displacementStrength`.
 * @param layer Shell index; @param layerCount Total shell layers.
 * @param settings Thickness, height attenuation, curvature and displacement strength.
 * @return `normal * thickness * h + displacementDirection * pow(h, curvature) * displacementStrength`
 *         where `h = shellLayerHeight(layer, layerCount, settings)`.
 */
[[nodiscard]] inline glm::vec3 shellLayerOffset(const glm::vec3& normal,
		const glm::vec3& displacementDirection, std::uint32_t layer,
		std::uint32_t layerCount, const ShellSettings& settings = {}) noexcept
{
	if (layerCount <= 1u) {
		return glm::vec3(0.0f);
	}
	const float height = shellLayerHeight(layer, layerCount, settings);
	const float displacement = std::pow(height, std::max(settings.curvature, 0.0f))
		* std::max(settings.displacementStrength, 0.0f);
	return normal * (std::max(settings.thickness, 0.0f) * height)
		+ displacementDirection * displacement;
}

/**
 * @brief World-space shading normal of shell @p layer, tilted towards the strand tip.
 * @param normal Unit vertex normal (the extrusion direction).
 * @param displacementDirection Direction the strands bend towards (same vector as
 *        @ref shellLayerOffset); its component along @p normal is removed.
 * @param layer Shell index; @param layerCount Total shell layers.
 * @param settings `bentNormalStrength` scales the tilt; the shell height (`shellLayerHeight`)
 *        scales it per layer, so the base (layer 0) keeps the geometric normal.
 * @return `normalize(normal + tip * bentNormalStrength * h)` where `tip` is the normalized
 *         component of @p displacementDirection perpendicular to @p normal; @p normal when the
 *         strength is zero, the height is zero or the tip direction is degenerate.
 *
 * The anisotropic strand normal: a fur strand is a cone, not a plane, so its shading normal
 * follows the tip rather than the base surface. The shader twin is `shellBentNormal` in
 * `Shaders/shell_common.hlsl`; a CPU caller copies the result into
 * `SurfaceInputs::geometricNormal` before calling @ref shellShade.
 */
[[nodiscard]] inline glm::vec3 shellBentNormal(const glm::vec3& normal,
		const glm::vec3& displacementDirection, std::uint32_t layer, std::uint32_t layerCount,
		const ShellSettings& settings = {}) noexcept
{
	const float strength = std::max(settings.bentNormalStrength, 0.0f);
	if (strength <= 0.0f || layerCount <= 1u) {
		return normal;
	}
	const float height = shellLayerHeight(layer, layerCount, settings);
	const glm::vec3 tip = displacementDirection - normal * glm::dot(normal, displacementDirection);
	const float tipLength = glm::length(tip);
	if (!(height > 0.0f) || !(tipLength > 1e-6f)) {
		return normal;
	}
	const glm::vec3 bent = normal + (tip / tipLength) * (strength * height);
	const float length = glm::length(bent);
	return length > 1e-6f ? bent / length : normal;
}

/**
 * @brief World-space offset of shell @p layer along @p normal (the zero-displacement case).
 * @param normal Unit vertex normal.
 * @param layer Shell index; @param layerCount Total shell layers.
 * @param thickness Total normal-direction thickness of the stack.
 * @return `normal * thickness * t` with `t = layer / (layerCount - 1)`; `0` for `layerCount <= 1`.
 *
 * The original surface-detail helper, kept source-compatible: it delegates to
 * @ref shellLayerOffset with a linear height ramp and no displacement.
 */
[[nodiscard]] inline glm::vec3 shellOffset(const glm::vec3& normal, std::uint32_t layer,
		std::uint32_t layerCount, float thickness) noexcept
{
	ShellSettings settings;
	settings.thickness = thickness;
	return shellLayerOffset(normal, glm::vec3(0.0f), layer, layerCount, settings);
}

/**
 * @brief Shell coverage from a volume-height sample.
 * @param heightSample Height/volume sample in `[0, 1]`.
 * @param layer Shell index, @param layerCount Total shell layers.
 * @param settings Shell density and stack shape.
 * @return Opacity in `[0, 1]`; lower layers retain more volume than outer tips.
 */
[[nodiscard]] inline float shellOpacity(float heightSample, std::uint32_t layer,
		std::uint32_t layerCount,
		const ShellSettings& settings = {}) noexcept
{
	if (layerCount <= 1u) return 0.0f;
	const float layerFraction = float(layer) / float(layerCount - 1u);
	const float volume = Elv::Util::clamp01(heightSample);
	const float density = std::max(settings.density, 0.0f);
	return Elv::Util::clamp01((volume * density) - layerFraction * (1.0f - volume));
}

/**
 * @brief The strand hash of the cell containing @p uv: a pure function of the cell index.
 * @param uv Texture coordinate.
 * @param settings Strand density (`density` cells per UV unit).
 * @return `Euph::Util::cellRandom2D(floor(uv.x * density), floor(uv.y * density), kShellStrandSeed)`.
 *
 * Deterministic: no time or random input, so the same texel gets the same strand length on every
 * frame and on every backend; the HLSL twin is `procCellRandom2D` (`procedural_noise.hlsl`).
 */
[[nodiscard]] inline float shellStrandSeed(const glm::fvec2& uv,
		const ShellSettings& settings = {}) noexcept
{
	const float density = std::max(settings.density, 0.0f);
	const auto cellX = static_cast<std::int32_t>(std::floor(uv.x * density));
	const auto cellY = static_cast<std::int32_t>(std::floor(uv.y * density));
	return Euph::Util::Noise::cellRandom2D(cellX, cellY, kShellStrandSeed);
}

/**
 * @brief Continuous strand coverage in `[0, 1]` for a fragment of shell @p layer.
 * @param uv Texture coordinate of the fragment.
 * @param layer Shell index; @param layerCount Total shell layers.
 * @param settings Strand density, thickness, noise range and height attenuation.
 * @return `1` for layer 0 (the base mesh has no holes); `0` outside the strand radius; and
 *         `clamp01((radius - distance) / radius)` inside, with
 *         `radius = strandThickness * (rand - height)` and
 *         `distance = length(frac(uv * density) * 2 - 1)` (`0` at the cell centre, `sqrt(2)` at its
 *         corners).
 *
 * Acerola discards a fragment whenever `distance > radius`; here the same threshold becomes a
 * radial ramp that is `1` at the cell centre and falls to `0` at the radius, so `ShellPass` can
 * discard on `coverage <= 0`, antialias the edge, or hand it to hashed alpha. A strand whose
 * `rand - height` is not positive has no radius and therefore no coverage at that layer.
 */
[[nodiscard]] inline float shellStrandCoverage(const glm::fvec2& uv, std::uint32_t layer,
		std::uint32_t layerCount, const ShellSettings& settings = {}) noexcept
{
	if (layerCount == 0u) {
		return 0.0f;
	}
	if (layer == 0u || layerCount == 1u) {
		return 1.0f;
	}
	if (!(settings.density > 0.0f)) {
		return 0.0f;
	}
	const float height = shellLayerHeight(layer, layerCount, settings);
	const float rand01 = Elv::Util::clamp01(shellStrandSeed(uv, settings));
	const float strand = settings.noiseMin + (settings.noiseMax - settings.noiseMin) * rand01;
	const float radius = std::max(settings.strandThickness, 0.0f) * (strand - height);
	if (!(radius > 0.0f)) {
		return 0.0f;
	}
	const glm::fvec2 cell = uv * settings.density;
	const glm::fvec2 local = cell - glm::floor(cell);
	const float distance = glm::length(local * 2.0f - 1.0f);
	return Elv::Util::clamp01((radius - distance) / radius);
}

/**
 * @brief Shell ambient occlusion factor in `[0, 1]`.
 * @param layer Shell index; @param layerCount Total shell layers.
 * @param settings AO attenuation exponent and bias.
 * @return `clamp01(pow(h, aoAttenuation) + aoBias)` with `h = shellLayerHeight(...)`.
 *
 * The base shell (layer 0) receives the least ambient light and the tip the most, which is what
 * reads as depth in a strand stack; the bias lifts the base when the base must not go fully dark.
 */
[[nodiscard]] inline float shellAmbientOcclusion(std::uint32_t layer, std::uint32_t layerCount,
		const ShellSettings& settings = {}) noexcept
{
	const float height = shellLayerHeight(layer, layerCount, settings);
	return Elv::Util::clamp01(std::pow(height, std::max(settings.aoAttenuation, 0.0f))
		+ settings.aoBias);
}

/**
 * @brief The shell layer count a view @p distance asks for.
 * @param distance View distance in world units.
 * @param settings Layer count, LOD distance and the layer floor.
 * @return `layers` up to `lodDistance`; beyond it `max(minLayers, layers / 2)`, never above
 *         `layers` and never below 1.
 *
 * The shell-specific LOD rule: halving the layer count halves the fill and vertex cost at a
 * distance where the individual strands are sub-pixel. Mesh LOD selection is `Gfx::selectLod`'s
 * job (`GFX/LteInstancing.hpp`); this helper only decides how many shells to draw of the mesh
 * that was chosen.
 */
[[nodiscard]] inline std::uint32_t shellLayerCountForDistance(float distance,
		const ShellSettings& settings = {}) noexcept
{
	const std::uint32_t layers = std::max(settings.layers, 1u);
	const std::uint32_t minimum = std::clamp(settings.minLayers, 1u, layers);
	if (!(distance > settings.lodDistance)) {
		return layers;
	}
	return std::max(minimum, layers / 2u);
}

/**
 * @brief The radiance of one shell layer: `shadePbr` with the ambient term scaled by the AO.
 * @param surface Surface inputs of the fragment (albedo already multiplied by the base colour).
 * @param lights Directional light and ambient term.
 * @param material Metallic-roughness of the material.
 * @param layer Shell index; @param layerCount Total shell layers.
 * @param settings Shell AO shape.
 * @return Direct radiance plus the ambient radiance times @ref shellAmbientOcclusion.
 *
 * The split is exact, not an approximation: `shadePbr` returns
 * `(diffuse + specular) * (N·L * shadow * lightColour) + albedo * (1 - metallic) * ambient`, so
 * evaluating it once with the ambient zeroed and once with the directional colour zeroed gives the
 * two terms separately and lets the shell scale exactly the ambient half.
 */
[[nodiscard]] inline glm::vec3 shellShade(const SurfaceInputs& surface, const LightSet& lights,
		const MaterialSample& material, std::uint32_t layer, std::uint32_t layerCount,
		const ShellSettings& settings = {}) noexcept
{
	const float ambientOcclusion = shellAmbientOcclusion(layer, layerCount, settings);
	LightSet direct = lights;
	direct.ambient = glm::vec3(0.0f);
	LightSet ambientOnly = lights;
	ambientOnly.directional.colour = glm::vec3(0.0f);
	if (glm::dot(ambientOnly.directional.direction, ambientOnly.directional.direction) < 1e-8f) {
		ambientOnly.directional.direction = glm::vec3(0.0f, 1.0f, 0.0f);
	}
	return shadePbr(surface, direct, material)
		+ shadePbr(surface, ambientOnly, material) * ambientOcclusion;
}

} // namespace Material
} // namespace Lotte

#endif // LTESHELL_HPP
