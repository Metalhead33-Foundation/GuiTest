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

Gfx::VolumeSettings SceneVolumeNode::volumeSettings() const noexcept
{
	Gfx::VolumeSettings volume;
	// The world bounds already carry the node's transform; `worldBounds` refreshes lazily.
	const Elv::Util::Aabb bounds = worldBounds();
	if (!bounds.isEmpty()) {
		volume.boundsMin = bounds.minimum;
		volume.boundsMax = bounds.maximum;
	}
	volume.density = settings_.density;
	volume.emission = glm::fvec3(settings_.colour);
	return volume;
}

bool SceneVolumeNode::recordVolume(Gfx::VolumePass& pass, Kld::HandleId sceneColor,
		Kld::HandleId sceneDepth, Kld::HandleId destination,
		const glm::mat4& inverseViewProjection, const glm::vec3& cameraPosition,
		std::uint16_t width, std::uint16_t height) const
{
	if (!pass.isValid())
		return false;
	const Gfx::VolumeSettings volume = volumeSettings();
	if (!volume.valid())
		return false;
	pass.record(sceneColor, sceneDepth, destination, volume, inverseViewProjection,
		cameraPosition, width, height);
	return true;
}

void SceneVolumeNode::accept(SceneVisitor& visitor)
{
	SceneNode::accept(visitor);
}

} // namespace Scene
} // namespace Lotte
