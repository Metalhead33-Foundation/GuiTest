#ifndef LTEPROCEDURALMATERIAL_HPP
#define LTEPROCEDURALMATERIAL_HPP
/**
 * @file LteProceduralMaterial.hpp
 * @brief Bridge from the 2D procedural `MaterialSample` contract to the 3D
 *        `Lotte::Material::MaterialDescription`.
 *
 * `Lotte/Procedural` produces albedo, grain height, metal, shine and a Blinn-Phong gloss;
 * `MaterialDescription` carries the physically based factors. This header is the one place the
 * two vocabularies meet: a sample fills base colour, metalness and a roughness converted from
 * gloss, so a procedural texture and a hand-authored glTF material share the 3D pipeline.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Material/LteMaterialModel.hpp>
#include <Procedural/ProceduralLib.hpp>
#include <Lotte/Procedural/LteMaterialGpu.hpp>
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>

namespace Lotte {
namespace Material {

/** @brief Converts a Blinn-Phong gloss exponent to a perceptual GGX roughness. */
[[nodiscard]] inline float glossToRoughness(float gloss) noexcept
{
	const float exponent = std::max(gloss, 0.0f);
	const float roughness = std::sqrt(2.0f / (exponent + 2.0f));
	return std::clamp(roughness, 0.0f, 1.0f);
}

/** @brief Applies one procedural sample's PBR-relevant channels to a material description. */
MH_PROCEDURAL_API void applyProceduralSample(const Procedural::ProceduralSample& sample,
		MaterialDescription& material) noexcept;

/**
 * @brief Builds a `MaterialDescription` from a procedural recipe at a reference sample.
 * @param params Recipe and packed style.
 * @param name Asset name for the description.
 * @param referencePosition Pixel whose albedo/metal/roughness seed the factors.
 * @param referenceDistance Signed distance passed to edge-gated recipes.
 */
[[nodiscard]] MH_PROCEDURAL_API MaterialDescription materialDescriptionFromProcedural(
		const Procedural::ProceduralMaterialParams& params, std::string name = {},
		glm::fvec2 referencePosition = glm::fvec2(0.5f),
		float referenceDistance = 0.0f);

/// @brief Detail settings for a procedural recipe (strength and tiling scale, clamped).
[[nodiscard]] MH_PROCEDURAL_API DetailSettings proceduralDetailSettings(
		const Procedural::ProceduralMaterialParams& params, float strength = 0.5f,
		float scale = 8.0f) noexcept;
/// @brief Evaluates the procedural detail multiplier at @p uv (use with @ref blendDetail).
[[nodiscard]] MH_PROCEDURAL_API glm::fvec3 proceduralDetailSample(
		const Procedural::ProceduralMaterialParams& params, glm::fvec2 uv,
		const DetailSettings& settings) noexcept;
/// @brief Applies procedural detail settings to @p material's detail layer.
MH_PROCEDURAL_API void applyProceduralDetail(MaterialDescription& material,
		const Procedural::ProceduralMaterialParams& params, float strength = 0.5f,
		float scale = 8.0f) noexcept;


} // namespace Material
} // namespace Lotte

#endif // LTEPROCEDURALMATERIAL_HPP
