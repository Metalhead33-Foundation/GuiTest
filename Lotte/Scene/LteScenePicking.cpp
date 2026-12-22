#include <Lotte/Scene/LteScenePicking.hpp>
#include <algorithm>
#include <limits>

namespace Lotte {
namespace Scene {

ScenePickVisitor::ScenePickVisitor(const Elv::Util::Ray& ray, SceneTraversalMask mask)
	: SceneVisitor(mask)
	, ray_(ray)
{
}

ScenePickResult ScenePickVisitor::closest() const noexcept
{
	ScenePickResult result;
	float best = std::numeric_limits<float>::infinity();
	for (const ScenePickResult& hit : hits_) {
		if (hit.hit && hit.distance < best) {
			best = hit.distance;
			result = hit;
		}
	}
	return result;
}

void ScenePickVisitor::testBounds(const SceneNode& node)
{
	const Elv::Util::Aabb& bounds = node.worldBounds();
	if (bounds.isEmpty())
		return;
	const Elv::Util::RayHit hit = Elv::Util::intersect(ray_, bounds);
	if (!hit.hit)
		return;
	ScenePickResult result;
	result.hit = true;
	result.node = node.id();
	result.distance = hit.distance;
	result.point = hit.point;
	result.normal = hit.normal;
	result.nodePath = path_;
	result.nodePath.push_back(node.id());
	hits_.push_back(std::move(result));
}

void ScenePickVisitor::visit(SceneGroup& node)
{
	updateNodeWorld(node);
	if (!node.visible())
		return;
	if (!node.worldBounds().isEmpty() && !Elv::Util::intersects(ray_, node.worldBounds()))
		return;
	path_.push_back(node.id());
	SceneVisitor::visit(node);
	path_.pop_back();
}

void ScenePickVisitor::visit(SceneTransform& node)
{
	visit(static_cast<SceneGroup&>(node));
}

void ScenePickVisitor::visit(SceneMatrixTransform& node)
{
	visit(static_cast<SceneGroup&>(node));
}

void ScenePickVisitor::visit(SceneSwitch& node)
{
	visit(static_cast<SceneGroup&>(node));
}

void ScenePickVisitor::visit(SceneLod& node)
{
	visit(static_cast<SceneGroup&>(node));
}

void ScenePickVisitor::visit(SceneLayer& node)
{
	visit(static_cast<SceneGroup&>(node));
}

void ScenePickVisitor::visit(SceneStaticMesh& node)
{
	updateNodeWorld(node);
	testBounds(node);
}

void ScenePickVisitor::visit(SceneInstancedMesh& node)
{
	updateNodeWorld(node);
	testBounds(node);
}

void ScenePickVisitor::visit(SceneGraph& node)
{
	visit(static_cast<SceneGroup&>(node));
}

} // namespace Scene
} // namespace Lotte
