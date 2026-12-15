#include <Lotte/Material/LteProceduralMaterial.hpp>
#include <algorithm>
#include <cmath>

namespace Lotte {
namespace Material {

void applyProceduralSample(const Procedural::ProceduralSample& sample,
		MaterialDescription& material) noexcept
{
	const glm::vec3 albedo = glm::clamp(glm::vec3(sample.albedoMicro), 0.0f, 1.0f);
	material.baseColourFactor = glm::vec4(albedo, material.baseColourFactor.a);
	material.metallicFactor = std::clamp(sample.surface.x, 0.0f, 1.0f);
	material.roughnessFactor = glossToRoughness(sample.surface.z);
}

MaterialDescription materialDescriptionFromProcedural(
		const Procedural::ProceduralMaterialParams& params, std::string name,
		glm::fvec2 referencePosition, float referenceDistance)
{
	MaterialDescription description;
	description.name = std::move(name);
	const Procedural::MaterialSample sample =
		Procedural::evaluateProceduralMaterial(params, referencePosition, referenceDistance);
	applyProceduralSample(Procedural::packProceduralSample(sample), description);
	return description;
}

} // namespace Material
} // namespace Lotte
