#ifndef LTESCENEPARTICLES_HPP
#define LTESCENEPARTICLES_HPP
/**
 * @file LteSceneParticles.hpp
 * @brief Scene particle node seam around the existing `Gfx::ParticlePool`/`ParticlesPass`.
 *
 * @section lte_scene_particles_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | CPU particle state/update | `Gfx::ParticlePool`, `Gfx::updateParticles`, `ParticleSettings` (`GFX/LteParticles.hpp`) | a second particle simulation |
 * | GPU compute and indirect draw | `Gfx::ParticlesPass` (`GFX/LteParticles.hpp`) | a second particle pass |
 * | pass ownership | `Gfx::ResourceFactory`, `Gfx::ParticlesPass::create` | a second pipeline cache |
 * | scene ownership/time | `SceneNode`, `SceneUpdateContext` | a second frame clock |
 *
 * The CPU update runs in `SceneNode::update`; @ref Lotte::Scene::SceneParticleNode::createPass sizes a
 * `Gfx::ParticlesPass` to the node's capacity and @ref Lotte::Scene::SceneParticleNode::recordCompute /
 * @ref Lotte::Scene::SceneParticleNode::recordDraw are the GPU binding - the node uploads its settings and
 * draws through the one pass the application owns.
 */
#include <Lotte/Scene/LteSceneNode.hpp>
#include <Lotte/Scene/LteSceneTypes.hpp>
#include <Lotte/GFX/LteParticles.hpp>
#include <cstdint>
#include <memory>
#include <string>

namespace Lotte {
namespace Scene {

/**
 * @brief Particle node around `Gfx::ParticlePool` / `Gfx::ParticlesPass`.
 *
 * The CPU pool and its update rule are the existing ones. The GPU half is the binding:
 * @ref createPass makes a pass sized to the pool, @ref recordCompute records the compute
 * integration with the node's own @ref settings, and @ref recordDraw records the
 * indexed-indirect billboard draw. No second particle pool/update rule is added.
 */
class MH_LOTTE_API SceneParticleNode : public SceneNode {
public:
	explicit SceneParticleNode(std::uint32_t capacity = 1024, std::string name = {});
	~SceneParticleNode() override;
	SceneParticleNode(const SceneParticleNode&) = delete;
	SceneParticleNode& operator=(const SceneParticleNode&) = delete;

	[[nodiscard]] Gfx::ParticlePool& particles() noexcept;
	[[nodiscard]] const Gfx::ParticlePool& particles() const noexcept;
	[[nodiscard]] Gfx::ParticleSettings& settings() noexcept;
	[[nodiscard]] const Gfx::ParticleSettings& settings() const noexcept;
	/** @brief Creates a `Gfx::ParticlesPass` holding this node's pool capacity. */
	[[nodiscard]] Gfx::ParticlesPass createPass(Gfx::ResourceFactory& factory) const;
	/**
	 * @brief Records the particle compute integration into @p pass with this node's settings.
	 * @return True when a dispatch was recorded; false for an invalid pass.
	 */
	bool recordCompute(Gfx::ParticlesPass& pass, CommandBuffer& commands, float deltaSeconds) const;
	/**
	 * @brief Records the indirect billboard draw of @p pass.
	 * @return True when a draw was recorded; false for an invalid pass.
	 */
	bool recordDraw(Gfx::ParticlesPass& pass, CommandBuffer& commands, Kld::HandleId sceneDepth,
			const glm::mat4& viewProjection, const glm::vec3& cameraRight,
			const glm::vec3& cameraUp, float fadeDistance = 1.0f) const;
	void update(const SceneUpdateContext& context) override;
	void accept(SceneVisitor& visitor) override;

private:
	std::shared_ptr<Gfx::ParticlePool> pool_;
	std::shared_ptr<Gfx::ParticleSettings> settings_;
};

} // namespace Scene
} // namespace Lotte

#endif // LTESCENEPARTICLES_HPP
