#ifndef LTESCENETRAVERSAL_HPP
#define LTESCENETRAVERSAL_HPP
/**
 * @file LteSceneTraversal.hpp
 * @brief Phase visitors and the CPU draw-list seam for the scene graph.
 *
 * @section lte_scene_traversal_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | frustum culling | `Gfx::Camera::frustum()`, `Elv::Util::classify`/`Aabb` | a second frustum/cull test |
 * | LOD error metric | `Gfx::screenSpaceError`, `Gfx::LodChain` | a second screen-size formula |
 * | draw ordering | `Material::RenderQueue`/`queueOffset` (`Material/LteMaterialModel.hpp`) | a second queue enum |
 * | picking ray | `Elv::Util::Ray`/`intersect` (`ElvRay.hpp`) | a second ray type |
 * | world bounds | `Elv::Util::Aabb` (`ElvBounds.hpp`) | a second box type |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Scene/LteSceneNode.hpp>
#include <Lotte/Scene/LteSceneVisibility.hpp>
#include <Lotte/GFX/LteCamera.hpp>
#include <Lotte/GFX/LteOcclusion.hpp>
#include <Lotte/Material/LteMaterialModel.hpp>
#include <Elvavena/Util/Math/ElvFrustum.hpp>
#include <Elvavena/Util/Math/ElvRay.hpp>
#include <glm/glm.hpp>
#include <functional>
#include <vector>

namespace Lotte {
namespace Scene {

/** @brief Base typed visitor; `accept` calls the matching overload. */
class MH_LOTTE_API SceneVisitor {
public:
	explicit SceneVisitor(SceneTraversalMask mask = {});
	virtual ~SceneVisitor() = default;

	[[nodiscard]] SceneTraversalMask& traversalMask() noexcept { return traversalMask_; }
	[[nodiscard]] const SceneTraversalMask& traversalMask() const noexcept { return traversalMask_; }
	[[nodiscard]] bool accepts(const SceneNode& node) const noexcept
	{
		return traversalMask_.accepts(node.mask());
	}

	virtual void visit(SceneNode& node);
	virtual void visit(SceneGroup& node);
	virtual void visit(SceneTransform& node);
	virtual void visit(SceneMatrixTransform& node);
	virtual void visit(SceneSwitch& node);
	virtual void visit(SceneLod& node);
	virtual void visit(SceneLayer& node);
	virtual void visit(SceneStaticMesh& node);
	virtual void visit(SceneInstancedMesh& node);
	virtual void visit(SceneCamera& node);
	virtual void visit(SceneLight& node);
	virtual void visit(SceneGraph& node);

protected:
	virtual void beforeNode(SceneNode& node) { (void)node; }
	virtual void afterNode(SceneNode& node) { (void)node; }
	/// @brief Lazily refreshes @p node's world matrix from its parent's current matrix.
	void updateNodeWorld(SceneNode& node) noexcept
	{
		const glm::dmat4 parentWorld = node.parent() != nullptr
			? node.parent()->worldMatrix() : glm::dmat4(1.0);
		node.updateWorldMatrix(parentWorld);
	}
	SceneTraversalMask traversalMask_;
};

/** @brief Updates node behaviour and world matrices; optionally drives physics first. */
class MH_LOTTE_API SceneUpdateVisitor : public SceneVisitor {
public:
	explicit SceneUpdateVisitor(const SceneUpdateContext& context);
	[[nodiscard]] const SceneUpdateContext& context() const noexcept { return context_; }

protected:
	void beforeNode(SceneNode& node) override;
	void visit(SceneGroup& node) override;
	void visit(SceneTransform& node) override;
	void visit(SceneMatrixTransform& node) override;
	void visit(SceneSwitch& node) override;
	void visit(SceneLod& node) override;
	void visit(SceneLayer& node) override;
	void visit(SceneStaticMesh& node) override;
	void visit(SceneInstancedMesh& node) override;
	void visit(SceneCamera& node) override;
	void visit(SceneLight& node) override;

private:
	void updateNode(SceneNode& node);
	SceneUpdateContext context_ {};
};

/** @brief Refreshes cached world bounds for the whole graph. */
class MH_LOTTE_API SceneBoundsVisitor : public SceneVisitor {
public:
	SceneBoundsVisitor() = default;
protected:
	void beforeNode(SceneNode& node) override
	{
		updateNodeWorld(node);
		(void)node.worldBounds();
	}
};

/** @brief Settings for one cull traversal. */
struct SceneCullSettings {
	SceneTraversalMask mask {};
	bool frustumCulling = true;
	float lodScale = 1.0f;
	float fovYRadians = 1.0471975512f;
	float viewportHeight = 1080.0f;
	float maxDistance = 0.0f;
	bool shadowCastersOnly = false;
	/// @brief Optional occlusion gate (Hi-Z, anti-portal or composite).
	const Gfx::OcclusionGate* occlusionGate = nullptr;
	/// @brief Optional prepared anti-portal set tested on nodes and leaves.
	const AntiPortalSet* antiPortals = nullptr;
	/// @brief Optional sector-portal visibility result from `SectorPortalGraph::cull`.
	const SectorVisibilityResult* sectorVisibility = nullptr;
	/// @brief Optional per-leaf occlusion callback (e.g. `HiZOcclusionConsumer` verdict lookup).
	std::function<Gfx::OcclusionVerdict(const SceneNode&)> nodeOcclusion;
};

/** @brief One draw produced by culling; the render adapter turns it into pass commands. */
struct SceneDraw {
	SceneNodeId node = InvalidSceneNodeId;
	const SceneStaticMesh* staticMesh = nullptr;
	const SceneInstancedMesh* instancedMesh = nullptr;
	const SceneMeshResource* mesh = nullptr;
	const SceneMaterial* material = nullptr;
	Gfx::MeshDrawRange range {};
	glm::dmat4 world { 1.0 };
	Elv::Util::Aabb bounds {};
	Material::RenderQueue queue = Material::RenderQueue::Opaque;
	std::int16_t queueOffset = 0;
	float distance = 0.0f;
	bool instanced = false;
	bool castsShadow = true;
	bool receivesShadow = true;
	/// @brief Morph targets for a morphed mesh draw, or null for the base vertex path.
	const Gfx::MorphTargetSet* morphTargets = nullptr;
	/// @brief First vertex of the morph target range in the mesh's vertex buffer.
	std::uint32_t morphVertexBase = 0u;
};

using SceneDrawList = std::vector<SceneDraw>;

/** @brief Culls a scene into a CPU draw list; no renderer calls are made. */
class MH_LOTTE_API SceneCullVisitor : public SceneVisitor {
public:
	SceneCullVisitor(const Gfx::Camera& camera, SceneCullSettings settings, SceneDrawList& draws);
	[[nodiscard]] const SceneDrawList& draws() const noexcept { return draws_; }

	virtual void visit(SceneGroup& node) override;
	void visit(SceneTransform& node) override;
	void visit(SceneMatrixTransform& node) override;
	void visit(SceneSwitch& node) override;
	void visit(SceneLod& node) override;
	void visit(SceneLayer& node) override;
	void visit(SceneStaticMesh& node) override;
	void visit(SceneInstancedMesh& node) override;
	void visit(SceneGraph& node) override;

private:
	bool visibleInFrustum(const SceneNode& node) const noexcept;
	float distanceTo(const SceneNode& node) const noexcept;
	void emit(SceneStaticMesh& node);
	void emit(SceneInstancedMesh& node);

	const Gfx::Camera* camera_ = nullptr;
	SceneCullSettings settings_ {};
	Elv::Util::Frustum frustum_ {};
	SceneDrawList& draws_;
};

/** @brief Sorts opaque draws by queue and transparent draws back-to-front. */
MH_LOTTE_API void sortSceneDraws(SceneDrawList& draws);

/** @brief Convenience: apply the update visitor to @p graph. */
MH_LOTTE_API void updateScene(SceneGraph& graph, const SceneUpdateContext& context);

/** @brief Convenience: cull @p graph and return the sorted draw list. */
[[nodiscard]] MH_LOTTE_API SceneDrawList cullScene(SceneGraph& graph, const Gfx::Camera& camera,
		const SceneCullSettings& settings = {});

} // namespace Scene
} // namespace Lotte

#endif // LTESCENETRAVERSAL_HPP
