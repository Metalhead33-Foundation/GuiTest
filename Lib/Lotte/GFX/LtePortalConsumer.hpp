#ifndef LTEPORTALCONSUMER_HPP
#define LTEPORTALCONSUMER_HPP
/**
 * @file LtePortalConsumer.hpp
 * @brief Mirror/portal material consumer: turns a material's surface flags into a `PortalSurface`.
 *
 * @section lte_portal_consumer_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | portal/mirror quad, recursive views, targets and clipping | `PortalSurface`, `PortalChildView`, `buildPortalViews`, `buildPortalPairViews`, `PortalViewTargets`, `portalClipViewProjection`, `portalViewFrustum`, `portalBoundsVisible` (`GFX/LteReflection.hpp`) | a second portal-view or clip-plane implementation |
 * | box/frustum tests | `Elv::Util::Aabb`, `Elv::Util::Frustum::fromViewProjection`, `Visibility` (`Elvavena/Util/Math`) | a private plane extractor or AABB test |
 * | target pass clearing and lifetime | `RenderTarget::beginPass`, `RenderPassScope`, `RenderPassOptions` (`GFX/LteRenderTarget.hpp`) | a second pass recorder |
 * | child frame uniforms and draw recording | `FrameUniforms`, `ForwardPass::record`, `portalChildFrame` (`GFX/LteForwardPass.hpp`), `CommandBuffer` | a second forward-pass or scene-graph recorder |
 * | material flags and surface resolution | `Material::SurfaceFlag`, `Material::MaterialDescription` (`Material/LteMaterialModel.hpp`) | a second mirror-material classification |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/GFX/LteReflection.hpp>
#include <Lotte/Material/LteMaterialModel.hpp>
#include <glm/glm.hpp>
#include <cstddef>
#include <functional>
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

/** @brief How portal child views map onto `PortalViewTargets` slots. */
enum class PortalTargetPolicy : std::uint8_t {
	PerDepth, ///< Legacy mode: one target slot per recursion depth (`view.depth`).
	PerView   ///< One target slot per child view index, so same-depth portals never overwrite each other.
};

/** @brief One resolved portal consumer binding for a forward pass. */
struct PortalConsumerBinding {
	std::size_t material = 0;         ///< Material index in the caller's list.
	std::size_t portal = 0;           ///< Portal surface index.
	PortalKind kind = PortalKind::Portal; ///< Mirror or portal.
	std::uint32_t targetLevel = 0;    ///< View recursion depth (`view.depth`).
	std::uint32_t targetSlot = 0;     ///< Target slot selected by `PortalTargetPolicy`.
	glm::mat4 viewProjection { 1.0f }; ///< Child view-projection for the target.
	Kld::HandleId colourTarget = 0;   ///< Target colour image handle (0 when none).
};

/** @brief One child-view pass handed to @ref recordPortalChildViews' draw callback. */
struct PortalChildPass {
	const PortalChildView* view = nullptr; ///< Source child view (eye, clip plane, depth).
	const RenderTarget* target = nullptr;  ///< Target already cleared for this view.
	glm::mat4 viewProjection { 1.0f };     ///< Oblique-clipped child view-projection.
	std::uint32_t depth = 0;               ///< Recursion depth (`view.depth`).
	std::uint32_t targetSlot = 0;          ///< Target slot selected by `PortalTargetPolicy`.
	/** @brief True when triangle winding is reversed (odd number of mirror reflections). */
	bool windingFlipped = true;
};

/** @brief Records one culled draw into @p pass; @param itemIndex indexes the bounds list. */
using PortalChildDrawCallback = std::function<void(CommandBuffer&, const PortalChildPass&,
		std::size_t itemIndex)>;

/**
 * @brief Culls scene bounds against one portal child view.
 * @param view Child view from @ref buildPortalViews / @ref buildPortalPairViews.
 * @param bounds World-space boxes parallel to the caller's draw list.
 * @return Indices of boxes inside the child frustum and in front of its clip plane.
 */
[[nodiscard]] MH_LOTTE_API std::vector<std::size_t> cullPortalScene(
		const PortalChildView& view, std::span<const Elv::Util::Aabb> bounds);

/**
 * @brief Clears each child target and records its culled child scene passes.
 * @param commands Command buffer to append to.
 * @param views Child views from @ref buildPortalViews / @ref buildPortalPairViews.
 * @param targets Target pool (indexed by depth or view index per @p targetPolicy).
 * @param bounds Scene draw bounds parallel to the callback's item indices.
 * @param draw Callback that records one visible draw with @ref PortalChildPass.
 * @param cull When false, every item in @p bounds is offered to the callback.
 * @param targetPolicy Slot mapping policy (`PerDepth` default, or `PerView` for multiple portals per depth).
 * @return Number of callback draws recorded.
 *
 * Each view's target is cleared with an explicit colour/depth pass before the callback runs;
 * the callback records its draw with the target's own pass (`clearColor`/`clearDepth` false),
 * so the forward pass, its material bindings and its winding state stay with the host.
 */
[[nodiscard]] MH_LOTTE_API std::uint32_t recordPortalChildViews(
		CommandBuffer& commands, std::span<const PortalChildView> views,
		PortalViewTargets& targets, std::span<const Elv::Util::Aabb> bounds,
		const PortalChildDrawCallback& draw, bool cull = true,
		PortalTargetPolicy targetPolicy = PortalTargetPolicy::PerDepth);

/**
 * @brief Resolves mirror/portal materials to child views and target colour handles.
 * @param materials Material descriptions in scene order.
 * @param modelMatrices World transforms matching @p materials.
 * @param halfExtents Quad half-extents matching @p materials.
 * @param views Child views produced by `buildPortalViews`/`buildPortalPairViews`.
 * @param targetColours Colour image handles indexed per @p targetPolicy.
 * @param targetPolicy Slot mapping policy (`PerDepth` default, or `PerView` for multiple portals per depth).
 * @return One binding per material that has a flagged surface and a matching child view.
 */
[[nodiscard]] MH_LOTTE_API std::vector<PortalConsumerBinding> bindPortalConsumers(
		std::span<const Material::MaterialDescription> materials,
		std::span<const glm::mat4> modelMatrices, std::span<const glm::vec2> halfExtents,
		std::span<const PortalChildView> views, std::span<const Kld::HandleId> targetColours,
		PortalTargetPolicy targetPolicy = PortalTargetPolicy::PerDepth);

/// @brief Convenience overload reading target handles from @p targets.
[[nodiscard]] MH_LOTTE_API std::vector<PortalConsumerBinding> bindPortalConsumers(
		std::span<const Material::MaterialDescription> materials,
		std::span<const glm::mat4> modelMatrices, std::span<const glm::vec2> halfExtents,
		std::span<const PortalChildView> views, const PortalViewTargets& targets,
		PortalTargetPolicy targetPolicy = PortalTargetPolicy::PerDepth);

} // namespace Gfx
} // namespace Lotte
#endif // LTEPORTALCONSUMER_HPP
