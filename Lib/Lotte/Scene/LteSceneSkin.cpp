#include <Lotte/Scene/LteSceneSkin.hpp>
#include <utility>

namespace Lotte {
namespace Scene {

SceneSkinNode::SceneSkinNode()
	: SceneNode()
{
}

SceneSkinNode::SceneSkinNode(std::string name)
	: SceneNode(std::move(name))
{
}

void SceneSkinNode::setJoints(std::vector<std::shared_ptr<SceneNode>> joints)
{
	joints_ = std::move(joints);
	lastJointWorld_.clear();
	palette_ = Gfx::SkinPalette(static_cast<std::uint32_t>(joints_.size()));
	previousPalette_ = Gfx::SkinPalette(static_cast<std::uint32_t>(joints_.size()));
	++revision_;
}

void SceneSkinNode::rememberPreviousPalette()
{
	previousPalette_ = palette_;
}

void SceneSkinNode::setInverseBindMatrices(std::vector<glm::mat4> inverseBinds)
{
	inverseBindMatrices_ = std::move(inverseBinds);
	lastJointWorld_.clear();
	++revision_;
}

void SceneSkinNode::update(const SceneUpdateContext& context)
{
	(void)context;
	const std::size_t count = joints_.size();
	if (count == 0u)
		return;
	if (palette_.jointCount() != count)
		palette_.resize(static_cast<std::uint32_t>(count));
	if (lastJointWorld_.size() != count)
		lastJointWorld_.assign(count, glm::mat4(0.0f));

	// Refresh the joints here instead of trusting the traversal order: a skin may be visited
	// before the subtree its joints live in, and the palette must still be this frame's pose.
	bool changed = false;
	for (std::size_t index = 0u; index < count; ++index)
	{
		const SceneNode* joint = joints_[index].get();
		glm::mat4 world(1.0f);
		if (joint != nullptr)
		{
			joint->refreshWorldTransform();
			world = glm::mat4(joint->worldMatrix());
		}
		if (lastJointWorld_[index] != world)
		{
			lastJointWorld_[index] = world;
			changed = true;
		}
	}
	if (!changed)
		return;

	// Preserve the prior palette before writing the new pose so dynamic velocity passes can
	// compute per-joint screen-space motion vectors.
	previousPalette_ = palette_;

	for (std::size_t index = 0u; index < count; ++index)
	{
		const glm::mat4 inverseBind = index < inverseBindMatrices_.size()
			? inverseBindMatrices_[index] : glm::mat4(1.0f);
		palette_.setJoint(static_cast<std::uint32_t>(index), lastJointWorld_[index],
			inverseBind);
	}
	++revision_;
}

} // namespace Scene
} // namespace Lotte
