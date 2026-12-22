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

std::vector<std::size_t> cullPortalScene(const PortalChildView& view,
		std::span<const Elv::Util::Aabb> bounds)
{
	std::vector<std::size_t> visible;
	for (std::size_t index = 0; index < bounds.size(); ++index) {
		if (portalBoundsVisible(view, bounds[index]))
			visible.push_back(index);
	}
	return visible;
}

std::uint32_t recordPortalChildViews(CommandBuffer& commands,
		std::span<const PortalChildView> views, PortalViewTargets& targets,
		std::span<const Elv::Util::Aabb> bounds, const PortalChildDrawCallback& draw,
		bool cull)
{
	if (!draw)
		return 0;
	std::uint32_t rendered = 0;
	for (const PortalChildView& view : views) {
		if (!view.valid)
			continue;
		const RenderTarget* target = targets.target(view.depth);
		if (target == nullptr || !target->isValid())
			continue;
		RenderPassOptions clear;
		clear.clearColor = true;
		clear.clearDepth = true;
		{
			RenderPassScope clearPass = target->beginPass(commands, clear);
		}
		PortalChildPass pass;
		pass.view = &view;
		pass.target = target;
		pass.viewProjection = portalClipViewProjection(view);
		pass.depth = view.depth;
		pass.windingFlipped = true;
		for (std::size_t index = 0; index < bounds.size(); ++index) {
			if (cull && !portalBoundsVisible(view, bounds[index]))
				continue;
			draw(commands, pass, index);
			++rendered;
		}
	}
	return rendered;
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
