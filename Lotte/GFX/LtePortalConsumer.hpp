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
#include <cstddef>
#include <optional>
#include <span>
#include <vector>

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

/** @brief One resolved portal consumer binding for a forward pass. */
struct PortalConsumerBinding {
	std::size_t material = 0;         ///< Material index in the caller's list.
	std::size_t portal = 0;           ///< Portal surface index.
	PortalKind kind = PortalKind::Portal; ///< Mirror or portal.
	std::uint32_t targetLevel = 0;    ///< View target level to sample.
	glm::mat4 viewProjection { 1.0f }; ///< Reflection view-projection for the target.
	Kld::HandleId colourTarget = 0;   ///< Target colour image handle (0 when none).
};

/**
 * @brief Resolves mirror/portal materials to child views and target colour handles.
 * @param materials Material descriptions in scene order.
 * @param modelMatrices World transforms matching @p materials.
 * @param halfExtents Quad half-extents matching @p materials.
 * @param views Child views produced by `buildPortalViews`/`buildPortalPairViews`.
 * @param targetColours Colour image handles indexed by view depth/target level.
 * @return One binding per material that has a flagged surface and a matching child view.
 */
[[nodiscard]] MH_LOTTE_API std::vector<PortalConsumerBinding> bindPortalConsumers(
		std::span<const Material::MaterialDescription> materials,
		std::span<const glm::mat4> modelMatrices, std::span<const glm::vec2> halfExtents,
		std::span<const PortalChildView> views, std::span<const Kld::HandleId> targetColours);

/// @brief Convenience overload reading target handles from @p targets.
[[nodiscard]] MH_LOTTE_API std::vector<PortalConsumerBinding> bindPortalConsumers(
		std::span<const Material::MaterialDescription> materials,
		std::span<const glm::mat4> modelMatrices, std::span<const glm::vec2> halfExtents,
		std::span<const PortalChildView> views, const PortalViewTargets& targets);

} // namespace Gfx
} // namespace Lotte
#endif // LTEPORTALCONSUMER_HPP
