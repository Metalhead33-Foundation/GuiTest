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
 * | GPU compute/indirect draw (future) | `Gfx::ParticlesPass` | a second particle pass |
 * | scene ownership/time | `SceneNode`, `SceneUpdateContext` | a second frame clock |
 *
 * The CPU update runs in `SceneNode::update`; binding the pool to `Gfx::ParticlesPass` through the
 * render adapter is TODO.
 */
#include <Lotte/Scene/LteSceneNode.hpp>
#include <Lotte/Scene/LteSceneTypes.hpp>
#include <cstdint>
#include <memory>
#include <string>

namespace Lotte {
namespace Gfx {
struct ParticlePool;
struct ParticleSettings;
}

namespace Scene {

/**
 * @brief Particle node seam around `Gfx::ParticlePool` / `ParticlesPass`.
 *
 * The CPU update runs in `SceneNode::update`; GPU pass recording is TODO and remains the
 * render adapter's or application's job. No second particle pool/update rule is added.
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
	void update(const SceneUpdateContext& context) override;
	void accept(SceneVisitor& visitor) override;

private:
	std::shared_ptr<Gfx::ParticlePool> pool_;
	std::shared_ptr<Gfx::ParticleSettings> settings_;
};

} // namespace Scene
} // namespace Lotte

#endif // LTESCENEPARTICLES_HPP
