#ifndef LTEPORTALCONSUMER_HPP
#define LTEPORTALCONSUMER_HPP
/**
 * @file LtePortalConsumer.hpp
 * @brief Mirror/portal material consumer: turns a material's surface flags into a `PortalSurface`.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/GFX/LteReflection.hpp>
#include <Lotte/Material/LteMaterialModel.hpp>
#include <glm/glm.hpp>
#include <optional>

namespace Lotte {
namespace Gfx {

/// @brief True when @p material carries `SurfaceFlag::Mirror` or `SurfaceFlag::Portal`.
[[nodiscard]] MH_LOTTE_API bool isMirrorSurface(
const Material::MaterialDescription& material) noexcept;

/**
 * @brief Builds the portal/mirror quad of a flagged material.
 * @param material Material whose surface flags are inspected.
 * @param modelMatrix World transform of the surface; local +Z is the portal normal, the
 *        translation is the centre.
 * @param halfExtent Quad half-extents along local tangent/bitangent; non-positive yields null.
 * @return The portal surface (`Mirror` when the mirror flag is set, else `Portal`), or null when
 *         the material is not a portal/mirror or its world normal is degenerate.
 */
[[nodiscard]] MH_LOTTE_API std::optional<PortalSurface> portalSurfaceFromMaterial(
const Material::MaterialDescription& material, const glm::mat4& modelMatrix,
glm::vec2 halfExtent);

} // namespace Gfx
} // namespace Lotte
#endif // LTEPORTALCONSUMER_HPP
