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

} // namespace Gfx
} // namespace Lotte
