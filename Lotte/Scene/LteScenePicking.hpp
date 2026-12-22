#ifndef LTESCENEPICKING_HPP
#define LTESCENEPICKING_HPP
/**
 * @file LteScenePicking.hpp
 * @brief CPU ray picking over the scene graph using @ref Elv::Util::Ray.
 *
 * @section lte_scene_picking_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | ray primitive and ray/AABB test | `Elv::Util::Ray`, `Elv::Util::intersect` (`ElvRay.hpp`) | a second ray type |
 * | screen-to-ray | `Gfx::Camera::rayThroughPixel` (`GFX/LteCamera.hpp`) | a second unprojection |
 * | bounds | `SceneNode::worldBounds` (`ElvBounds.hpp`) | a second picking acceleration |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Scene/LteSceneNode.hpp>
#include <Lotte/Scene/LteSceneTraversal.hpp>
#include <Lotte/Scene/LteSceneTypes.hpp>
#include <Elvavena/Util/Math/ElvRay.hpp>
#include <vector>

namespace Lotte {
namespace Scene {

/** @brief Collects ray hits against leaf bounds; nearest hit is available through @ref closest. */
class MH_LOTTE_API ScenePickVisitor : public SceneVisitor {
public:
	explicit ScenePickVisitor(const Elv::Util::Ray& ray, SceneTraversalMask mask = {});

	[[nodiscard]] const std::vector<ScenePickResult>& hits() const noexcept { return hits_; }
	[[nodiscard]] bool hit() const noexcept { return !hits_.empty(); }
	[[nodiscard]] ScenePickResult closest() const noexcept;

	void visit(SceneGroup& node) override;
	void visit(SceneTransform& node) override;
	void visit(SceneMatrixTransform& node) override;
	void visit(SceneSwitch& node) override;
	void visit(SceneLod& node) override;
	void visit(SceneLayer& node) override;
	void visit(SceneStaticMesh& node) override;
	void visit(SceneInstancedMesh& node) override;
	void visit(SceneGraph& node) override;

private:
	void testBounds(const SceneNode& node);
	const Elv::Util::Ray& ray_;
	std::vector<ScenePickResult> hits_;
	std::vector<SceneNodeId> path_;
};

} // namespace Scene
} // namespace Lotte

#endif // LTESCENEPICKING_HPP
