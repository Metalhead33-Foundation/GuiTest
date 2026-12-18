#include <Lotte/GFX/LtePortalConsumer.hpp>

namespace Lotte {
namespace Gfx {

bool isMirrorSurface(const Material::MaterialDescription& material) noexcept
{
	return Material::hasSurfaceFlag(material.surfaceFlags, Material::SurfaceFlag::Mirror)
		|| Material::hasSurfaceFlag(material.surfaceFlags, Material::SurfaceFlag::Portal);
}

std::optional<PortalSurface> portalSurfaceFromMaterial(
const Material::MaterialDescription& material, const glm::mat4& modelMatrix,
		glm::vec2 halfExtent)
{
	if (!isMirrorSurface(material) || halfExtent.x <= 0.0f || halfExtent.y <= 0.0f)
		return std::nullopt;
	const glm::vec3 normal = glm::vec3(modelMatrix[2]);
	if (glm::length(normal) <= 1e-6f)
		return std::nullopt;
	PortalSurface surface;
	surface.centre = glm::vec3(modelMatrix[3]);
	surface.normal = glm::normalize(normal);
	surface.halfExtent = halfExtent;
	surface.kind = Material::hasSurfaceFlag(material.surfaceFlags, Material::SurfaceFlag::Mirror)
		? PortalKind::Mirror : PortalKind::Portal;
	return surface;
}

std::vector<PortalConsumerBinding> bindPortalConsumers(
		std::span<const Material::MaterialDescription> materials,
		std::span<const glm::mat4> modelMatrices, std::span<const glm::vec2> halfExtents,
		std::span<const PortalChildView> views, std::span<const Kld::HandleId> targetColours)
{
	std::vector<PortalConsumerBinding> bindings;
	const std::size_t count = std::min({ materials.size(), modelMatrices.size(), halfExtents.size() });
	for (std::size_t index = 0; index < count; ++index) {
		const std::optional<PortalSurface> surface =
			portalSurfaceFromMaterial(materials[index], modelMatrices[index], halfExtents[index]);
		if (!surface)
			continue;
		for (const PortalChildView& view : views) {
			if (!view.valid || view.portal != index)
				continue;
			PortalConsumerBinding binding;
			binding.material = index;
			binding.portal = index;
			binding.kind = surface->kind;
			binding.targetLevel = view.depth;
			binding.viewProjection = view.viewProjection;
			if (view.depth < targetColours.size())
				binding.colourTarget = targetColours[view.depth];
			bindings.push_back(binding);
			break;
		}
	}
	return bindings;
}

std::vector<PortalConsumerBinding> bindPortalConsumers(
		std::span<const Material::MaterialDescription> materials,
		std::span<const glm::mat4> modelMatrices, std::span<const glm::vec2> halfExtents,
		std::span<const PortalChildView> views, const PortalViewTargets& targets)
{
	std::vector<Kld::HandleId> colours;
	colours.reserve(targets.levelCount());
	for (std::uint32_t level = 0; level < targets.levelCount(); ++level)
		colours.push_back(targets.colorImage(level));
	return bindPortalConsumers(materials, modelMatrices, halfExtents, views, colours);
}

} // namespace Gfx
} // namespace Lotte
