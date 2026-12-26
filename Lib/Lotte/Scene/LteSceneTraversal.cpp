#include <Lotte/Scene/LteSceneTraversal.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace Lotte {
namespace Scene {

namespace {

bool isOutside(const Elv::Util::Frustum& frustum, const Elv::Util::Aabb& bounds) noexcept
{
	return !bounds.isEmpty()
		&& Elv::Util::classify(frustum, bounds) == Elv::Util::Visibility::Outside;
}

float boundsRadius(const Elv::Util::Aabb& bounds) noexcept
{
	if (bounds.isEmpty())
		return 0.0f;
	const glm::vec3 half = bounds.halfExtent();
	return std::sqrt(half.x * half.x + half.y * half.y + half.z * half.z);
}

Material::RenderQueue queueOf(const SceneMaterial* material) noexcept
{
	if (material != nullptr && material->description != nullptr)
		return material->description->state.queue;
	return Material::RenderQueue::Opaque;
}

std::int16_t queueOffsetOf(const SceneMaterial* material) noexcept
{
	if (material != nullptr && material->description != nullptr)
		return material->description->state.queueOffset;
	return 0;
}

} // namespace

SceneVisitor::SceneVisitor(SceneTraversalMask mask)
	: traversalMask_(mask)
{
}

void SceneVisitor::visit(SceneNode& node)
{
	beforeNode(node);
	node.traverse(*this);
	afterNode(node);
}

void SceneVisitor::visit(SceneGroup& node)
{
	beforeNode(node);
	node.traverse(*this);
	afterNode(node);
}

void SceneVisitor::visit(SceneTransform& node)
{
	visit(static_cast<SceneGroup&>(node));
}

void SceneVisitor::visit(SceneMatrixTransform& node)
{
	visit(static_cast<SceneGroup&>(node));
}

void SceneVisitor::visit(SceneSwitch& node)
{
	visit(static_cast<SceneGroup&>(node));
}

void SceneVisitor::visit(SceneLod& node)
{
	visit(static_cast<SceneGroup&>(node));
}

void SceneVisitor::visit(SceneLayer& node)
{
	visit(static_cast<SceneGroup&>(node));
}

void SceneVisitor::visit(SceneStaticMesh& node)
{
	beforeNode(node);
	afterNode(node);
}

void SceneVisitor::visit(SceneInstancedMesh& node)
{
	beforeNode(node);
	afterNode(node);
}

void SceneVisitor::visit(SceneCamera& node)
{
	beforeNode(node);
	afterNode(node);
}

void SceneVisitor::visit(SceneLight& node)
{
	beforeNode(node);
	afterNode(node);
}

void SceneVisitor::visit(SceneGraph& node)
{
	visit(static_cast<SceneGroup&>(node));
}

void SceneNode::accept(SceneVisitor& visitor)
{
	if (visitor.accepts(*this))
		visitor.visit(*this);
}

void SceneGraph::updateGraph(const SceneUpdateContext& context)
{
	SceneUpdateVisitor visitor(context);
	accept(visitor);
}

void SceneGroup::accept(SceneVisitor& visitor)
{
	if (visitor.accepts(*this))
		visitor.visit(*this);
}

void SceneTransform::accept(SceneVisitor& visitor)
{
	if (visitor.accepts(*this))
		visitor.visit(*this);
}

void SceneMatrixTransform::accept(SceneVisitor& visitor)
{
	if (visitor.accepts(*this))
		visitor.visit(*this);
}

void SceneSwitch::accept(SceneVisitor& visitor)
{
	if (visitor.accepts(*this))
		visitor.visit(*this);
}

void SceneLod::accept(SceneVisitor& visitor)
{
	if (visitor.accepts(*this))
		visitor.visit(*this);
}

void SceneLayer::accept(SceneVisitor& visitor)
{
	if (visitor.accepts(*this))
		visitor.visit(*this);
}

void SceneStaticMesh::accept(SceneVisitor& visitor)
{
	if (visitor.accepts(*this))
		visitor.visit(*this);
}

void SceneInstancedMesh::accept(SceneVisitor& visitor)
{
	if (visitor.accepts(*this))
		visitor.visit(*this);
}

void SceneCamera::accept(SceneVisitor& visitor)
{
	if (visitor.accepts(*this))
		visitor.visit(*this);
}

void SceneLight::accept(SceneVisitor& visitor)
{
	if (visitor.accepts(*this))
		visitor.visit(*this);
}

void SceneGraph::accept(SceneVisitor& visitor)
{
	if (visitor.accepts(*this))
		visitor.visit(*this);
}

SceneUpdateVisitor::SceneUpdateVisitor(const SceneUpdateContext& context)
	: context_(context)
{
}

void SceneUpdateVisitor::updateNode(SceneNode& node)
{
	node.update(context_);
	const glm::dmat4 parentWorld = node.parent() != nullptr
		? node.parent()->worldMatrix() : glm::dmat4(1.0);
	node.updateWorldMatrix(parentWorld);
}

void SceneUpdateVisitor::beforeNode(SceneNode& node)
{
	updateNode(node);
}

void SceneUpdateVisitor::visit(SceneGroup& node)
{
	updateNode(node);
	node.traverse(*this);
}

void SceneUpdateVisitor::visit(SceneTransform& node)
{
	visit(static_cast<SceneGroup&>(node));
}

void SceneUpdateVisitor::visit(SceneMatrixTransform& node)
{
	visit(static_cast<SceneGroup&>(node));
}

void SceneUpdateVisitor::visit(SceneSwitch& node)
{
	visit(static_cast<SceneGroup&>(node));
}

void SceneUpdateVisitor::visit(SceneLod& node)
{
	visit(static_cast<SceneGroup&>(node));
}

void SceneUpdateVisitor::visit(SceneLayer& node)
{
	visit(static_cast<SceneGroup&>(node));
}

void SceneUpdateVisitor::visit(SceneStaticMesh& node)
{
	updateNode(node);
}

void SceneUpdateVisitor::visit(SceneInstancedMesh& node)
{
	updateNode(node);
}

void SceneUpdateVisitor::visit(SceneCamera& node)
{
	updateNode(node);
}

void SceneUpdateVisitor::visit(SceneLight& node)
{
	updateNode(node);
}

SceneCullVisitor::SceneCullVisitor(const Gfx::Camera& camera, SceneCullSettings settings,
		SceneDrawList& draws)
	: SceneVisitor(settings.mask)
	, camera_(&camera)
	, settings_(settings)
	, frustum_(camera.frustum())
	, draws_(draws)
{
}

bool SceneCullVisitor::visibleInFrustum(const SceneNode& node) const noexcept
{
	if (camera_ == nullptr)
		return true;
	const Elv::Util::Aabb& bounds = node.worldBounds();
	if (settings_.frustumCulling && !bounds.isEmpty()) {
		if (isOutside(frustum_, bounds))
			return false;
		if (settings_.maxDistance > 0.0f && distanceTo(node) > settings_.maxDistance)
			return false;
	}
	if (settings_.sectorVisibility != nullptr
			&& !settings_.sectorVisibility->isNodeVisible(node.id(), bounds))
		return false;
	if (settings_.antiPortals != nullptr && !bounds.isEmpty()
			&& settings_.antiPortals->isOccluded(bounds))
		return false;
	if (settings_.occlusionGate != nullptr && settings_.occlusionGate->isReady()
			&& !bounds.isEmpty()
			&& settings_.occlusionGate->test(bounds) == Gfx::OcclusionVerdict::Occluded)
		return false;
	return true;
}

float SceneCullVisitor::distanceTo(const SceneNode& node) const noexcept
{
	if (camera_ == nullptr)
		return 0.0f;
	const Elv::Util::Aabb& bounds = node.worldBounds();
	if (bounds.isEmpty())
		return 0.0f;
	return glm::length(bounds.centre() - camera_->position());
}

void SceneCullVisitor::visit(SceneGroup& node)
{
	updateNodeWorld(node);
	if (!node.visible() || !visibleInFrustum(node))
		return;
	SceneVisitor::visit(node);
}

void SceneCullVisitor::visit(SceneTransform& node)
{
	visit(static_cast<SceneGroup&>(node));
}

void SceneCullVisitor::visit(SceneMatrixTransform& node)
{
	visit(static_cast<SceneGroup&>(node));
}


void SceneCullVisitor::visit(SceneSwitch& node)
{
	updateNodeWorld(node);
	if (!node.visible() || !visibleInFrustum(node))
		return;
	for (std::size_t index = 0; index < node.childCount(); ++index) {
		if (!traversalMask_.accepts(node.childMask(index)))
			continue;
		if (const std::shared_ptr<SceneNode>& child = node.child(index))
			child->accept(*this);
	}
}

void SceneCullVisitor::visit(SceneLod& node)
{
	updateNodeWorld(node);
	if (!node.visible() || !visibleInFrustum(node))
		return;
	const Elv::Util::Aabb& bounds = node.worldBounds();
	const float radius = boundsRadius(bounds);
	const float distance = distanceTo(node);
	const float error = Gfx::screenSpaceError(radius, distance, settings_.fovYRadians,
		static_cast<std::uint32_t>(std::max(settings_.viewportHeight, 1.0f)))
		* settings_.lodScale;
	const std::size_t index = node.select(error);
	if (index < node.childCount()) {
		if (const std::shared_ptr<SceneNode>& child = node.child(index))
			child->accept(*this);
	}
}

void SceneCullVisitor::visit(SceneLayer& node)
{
	updateNodeWorld(node);
	if (!node.visible() || !visibleInFrustum(node))
		return;
	const SceneTraversalMask saved = traversalMask_;
	traversalMask_.include &= node.subgraphMask();
	SceneVisitor::visit(static_cast<SceneGroup&>(node));
	traversalMask_ = saved;
}

void SceneCullVisitor::emit(SceneStaticMesh& node)
{
	updateNodeWorld(node);
	if (!node.visible() || !visibleInFrustum(node))
		return;
	if (settings_.nodeOcclusion && settings_.nodeOcclusion(node) == Gfx::OcclusionVerdict::Occluded)
		return;
	if (settings_.shadowCastersOnly && !node.castsShadow())
		return;
	const std::shared_ptr<const SceneMeshResource>& resource = node.meshResource();
	if (!resource || !resource->isValid())
		return;
	for (const Gfx::MeshDrawRange& range : node.ranges()) {
		if (range.indexCount == 0u)
			continue;
		SceneDraw draw;
		draw.node = node.id();
		draw.staticMesh = &node;
		draw.mesh = resource.get();
		draw.material = node.material().get();
		draw.range = range;
		draw.world = node.worldMatrix();
		draw.bounds = node.worldBounds();
		draw.queue = queueOf(draw.material);
		draw.queueOffset = queueOffsetOf(draw.material);
		draw.distance = distanceTo(node);
		draw.castsShadow = node.castsShadow();
		draw.receivesShadow = node.receivesShadow();
		if (const auto* morph = dynamic_cast<const SceneMorphNode*>(&node))
			draw.morphTargets = morph->morphTargets().get();
		draws_.push_back(std::move(draw));
	}
}

void SceneCullVisitor::emit(SceneInstancedMesh& node)
{
	updateNodeWorld(node);
	if (!node.visible() || !visibleInFrustum(node))
		return;
	if (settings_.nodeOcclusion && settings_.nodeOcclusion(node) == Gfx::OcclusionVerdict::Occluded)
		return;
	if (settings_.shadowCastersOnly && !node.castsShadow())
		return;
	const std::shared_ptr<const SceneMeshResource>& resource = node.meshResource();
	if (!resource || !resource->isValid() || node.instances().empty())
		return;
	for (const Gfx::MeshDrawRange& range : node.ranges()) {
		if (range.indexCount == 0u)
			continue;
		SceneDraw draw;
		draw.node = node.id();
		draw.instancedMesh = &node;
		draw.mesh = resource.get();
		draw.material = node.material().get();
		draw.range = range;
		draw.range.instanceCount = static_cast<std::uint32_t>(node.instances().size());
		draw.world = node.worldMatrix();
		draw.bounds = node.worldBounds();
		draw.queue = queueOf(draw.material);
		draw.queueOffset = queueOffsetOf(draw.material);
		draw.distance = distanceTo(node);
		draw.instanced = true;
		draw.castsShadow = node.castsShadow();
		draw.receivesShadow = node.receivesShadow();
		// An instanced node with morph targets is the instanced morph draw
		// (`ForwardPass::createInstancedMorphed`): the adapter sets both the instance buffer and
		// the morph target set per draw.
		if (node.morphTargets()) {
			draw.morphTargets = node.morphTargets().get();
			draw.morphVertexBase = node.morphVertexBase();
		}
		draws_.push_back(std::move(draw));
	}
}

void SceneCullVisitor::visit(SceneStaticMesh& node)
{
	emit(node);
}

void SceneCullVisitor::visit(SceneInstancedMesh& node)
{
	emit(node);
}

void SceneCullVisitor::visit(SceneGraph& node)
{
	visit(static_cast<SceneGroup&>(node));
}

void sortSceneDraws(SceneDrawList& draws)
{
	std::stable_sort(draws.begin(), draws.end(), [](const SceneDraw& left, const SceneDraw& right) {
		const int leftQueue = static_cast<int>(left.queue);
		const int rightQueue = static_cast<int>(right.queue);
		if (leftQueue != rightQueue)
			return leftQueue < rightQueue;
		if (left.queueOffset != right.queueOffset)
			return left.queueOffset < right.queueOffset;
		const bool leftTransparent = left.queue == Material::RenderQueue::Transparent;
		const bool rightTransparent = right.queue == Material::RenderQueue::Transparent;
		if (leftTransparent != rightTransparent)
			return !leftTransparent;
		if (left.distance != right.distance)
			return leftTransparent ? left.distance > right.distance : left.distance < right.distance;
		if (left.node != right.node)
			return left.node < right.node;
		if (left.range.indexOffset != right.range.indexOffset)
			return left.range.indexOffset < right.range.indexOffset;
		return left.range.indexCount < right.range.indexCount;
	});
}

void updateScene(SceneGraph& graph, const SceneUpdateContext& context)
{
	SceneUpdateVisitor visitor(context);
	graph.accept(visitor);
}

SceneDrawList cullScene(SceneGraph& graph, const Gfx::Camera& camera,
		const SceneCullSettings& settings)
{
	SceneDrawList draws;
	SceneCullVisitor visitor(camera, settings, draws);
	graph.accept(visitor);
	sortSceneDraws(draws);
	return draws;
}

} // namespace Scene
} // namespace Lotte

