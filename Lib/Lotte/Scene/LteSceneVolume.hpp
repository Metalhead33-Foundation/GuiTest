#ifndef LTESCENEVOLUME_HPP
#define LTESCENEVOLUME_HPP
/**
 * @file LteSceneVolume.hpp
 * @brief Volume scene node: a box-bounded homogeneous volume with a renderer producer.
 *
 * @section lte_scene_volume_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | volume bounds | `Elv::Util::Aabb` (`ElvBounds.hpp`) | a second volume box |
 * | the renderer | `Gfx::VolumePass`, `Gfx::VolumeSettings` (`GFX/LteVolume.hpp`) | a second volume renderer |
 * | world-space box | `SceneNode::worldBounds` (`LteSceneNode.hpp`) | a second transform of the box |
 *
 * The node carries the volume's local bounds, extinction and colour, participates in
 * bounds/culling, and @ref Lotte::Scene::SceneVolumeNode::recordVolume records `Gfx::VolumePass` for its world-space box - the
 * box-bounded homogeneous volume renderer in `GFX/LteVolume.hpp`.
 */
#include <Lotte/Scene/LteSceneNode.hpp>
#include <Lotte/GFX/LteVolume.hpp>
#include <Elvavena/Util/Math/ElvBounds.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <string>

namespace Lotte {
namespace Scene {

/** @brief The volume node's local bounds, extinction and emission colour. */
struct SceneVolumeSettings {
	Elv::Util::Aabb bounds {};           ///< Local-space box the volume fills.
	float density = 1.0f;                ///< Extinction per world unit.
	glm::fvec4 colour { 1.0f, 1.0f, 1.0f, 1.0f }; ///< Emission colour; `a` unused.
};

/**
 * @brief Volume node: bounds, extinction, emission and the `Gfx::VolumePass` producer.
 *
 * The node participates in bounds/culling; @ref volumeSettings converts it into the renderer's
 * world-space box (the world bounds, so a transform carries the volume) and @ref recordVolume
 * records one volume composite.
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
	/** @brief The node as the renderer's world-space box volume (`Gfx::VolumeSettings`). */
	[[nodiscard]] Gfx::VolumeSettings volumeSettings() const noexcept;
	/**
	 * @brief Records the volume composite for this node's world-space box.
	 * @return True when a dispatch was recorded; false when the pass is invalid or the
	 *         volume is empty (`density <= 0` or an empty box).
	 */
	bool recordVolume(Gfx::VolumePass& pass, Kld::HandleId sceneColor, Kld::HandleId sceneDepth,
			Kld::HandleId destination, const glm::mat4& inverseViewProjection,
			const glm::vec3& cameraPosition, std::uint16_t width, std::uint16_t height) const;
	void accept(SceneVisitor& visitor) override;

private:
	SceneVolumeSettings settings_;
};

} // namespace Scene
} // namespace Lotte

#endif // LTESCENEVOLUME_HPP
