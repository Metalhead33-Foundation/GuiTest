#include <Procedural/LteProceduralMaterial.hpp>
#include <Procedural/LteProceduralMaterialEval.hpp>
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

DetailSettings proceduralDetailSettings(const Procedural::ProceduralMaterialParams& params,
		float strength, float scale) noexcept
{
	(void)params;
	DetailSettings settings;
	settings.strength = std::clamp(strength, 0.0f, 1.0f);
	settings.scale = scale > 0.0f ? scale : 1.0f;
	settings.quality = settings.strength > 0.0f ? DetailQuality::Full : DetailQuality::Off;
	return settings;
}

glm::fvec3 proceduralDetailSample(const Procedural::ProceduralMaterialParams& params, glm::fvec2 uv,
		const DetailSettings& settings) noexcept
{
	if (!detailEnabled(settings))
		return glm::fvec3(1.0f);
	const glm::fvec2 tiled = detailUv(uv, settings);
	const glm::fvec2 position(glm::fract(tiled.x), glm::fract(tiled.y));
	const Procedural::MaterialSample sample = Procedural::evaluateProceduralMaterial(params, position);
	const glm::vec3 albedo = glm::clamp(glm::vec3(sample.albedo), 0.0f, 1.0f);
	return glm::mix(glm::vec3(1.0f), glm::vec3(0.5f) + 0.5f * albedo, settings.strength);
}

void applyProceduralDetail(MaterialDescription& material,
		const Procedural::ProceduralMaterialParams& params, float strength, float scale) noexcept
{
	const DetailSettings settings = proceduralDetailSettings(params, strength, scale);
	material.detail.strength = settings.strength;
	material.detail.scale = settings.scale;
	material.detail.quality = settings.quality;
}

} // namespace Material
} // namespace Lotte
