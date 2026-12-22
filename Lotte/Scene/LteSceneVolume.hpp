#ifndef LTESCENEVOLUME_HPP
#define LTESCENEVOLUME_HPP
/**
 * @file LteSceneVolume.hpp
 * @brief Volume scene node seam carrying bounds/settings for a future volume renderer.
 *
 * @section lte_scene_volume_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | volume bounds | `Elv::Util::Aabb` (`ElvBounds.hpp`) | a second volume box |
 * | future volume data/pass | `Gfx::FroxelVolume` (`GFX/LteWorldData.hpp`), `Gfx::FrameGraph` | a second volume renderer or data format |
 *
 * No volume renderer exists in Lotte yet; the node participates in bounds/culling and is ready
 * for a future `VolumePass` that consumes `Gfx::FroxelVolume` machinery.
 */
#include <Lotte/Scene/LteSceneNode.hpp>
#include <Elvavena/Util/Math/ElvBounds.hpp>
#include <glm/glm.hpp>
#include <string>

namespace Lotte {
namespace Scene {

/** @brief Volume visibility/bounds settings; the volume renderer itself is TODO. */
struct SceneVolumeSettings {
	Elv::Util::Aabb bounds {};
	float density = 1.0f;
	glm::fvec4 colour { 1.0f, 1.0f, 1.0f, 1.0f };
};

/**
 * @brief Volume node seam with bounds/settings only.
 *
 * No volume renderer/data format exists in Lotte yet; a future `VolumePass` may consume this
 * node and the existing `Gfx::FroxelVolume` machinery. The node participates in bounds/culling.
 */
class MH_LOTTE_API SceneVolumeNode : public SceneNode {
public:
	SceneVolumeNode();
	explicit SceneVolumeNode(const SceneVolumeSettings& settings, std::string name = {});
	~SceneVolumeNode() override = default;

	[[nodiscard]] const SceneVolumeSettings& settings() const noexcept { return settings_; }
	SceneVolumeSettings& settings() noexcept { return settings_; }
	void setSettings(const SceneVolumeSettings& settings);
	[[nodiscard]] Elv::Util::Aabb localBounds() const noexcept override;
	void accept(SceneVisitor& visitor) override;

private:
	SceneVolumeSettings settings_;
};

} // namespace Scene
} // namespace Lotte

#endif // LTESCENEVOLUME_HPP
