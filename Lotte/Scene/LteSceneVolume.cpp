#include <Lotte/Scene/LteSceneVolume.hpp>
#include <Lotte/Scene/LteSceneTraversal.hpp>

namespace Lotte {
namespace Scene {

SceneVolumeNode::SceneVolumeNode() = default;

SceneVolumeNode::SceneVolumeNode(const SceneVolumeSettings& settings, std::string name)
	: SceneNode(std::move(name))
	, settings_(settings)
{
}

void SceneVolumeNode::setSettings(const SceneVolumeSettings& settings)
{
	settings_ = settings;
	markBoundsDirty();
}

Elv::Util::Aabb SceneVolumeNode::localBounds() const noexcept
{
	return settings_.bounds;
}

void SceneVolumeNode::accept(SceneVisitor& visitor)
{
	SceneNode::accept(visitor);
}

} // namespace Scene
} // namespace Lotte
