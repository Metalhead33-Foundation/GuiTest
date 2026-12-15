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
MH_LOTTE_API void applyProceduralSample(const Procedural::ProceduralSample& sample,
		MaterialDescription& material) noexcept;

/**
 * @brief Builds a `MaterialDescription` from a procedural recipe at a reference sample.
 * @param params Recipe and packed style.
 * @param name Asset name for the description.
 * @param referencePosition Pixel whose albedo/metal/roughness seed the factors.
 * @param referenceDistance Signed distance passed to edge-gated recipes.
 */
[[nodiscard]] MH_LOTTE_API MaterialDescription materialDescriptionFromProcedural(
		const Procedural::ProceduralMaterialParams& params, std::string name = {},
		glm::fvec2 referencePosition = glm::fvec2(0.5f),
		float referenceDistance = 0.0f);

} // namespace Material
} // namespace Lotte

#endif // LTEPROCEDURALMATERIAL_HPP
