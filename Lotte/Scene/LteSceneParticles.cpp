#include <Lotte/Scene/LteSceneParticles.hpp>
#include <Lotte/Scene/LteSceneTraversal.hpp>
#include <Lotte/GFX/LteParticles.hpp>

namespace Lotte {
namespace Scene {

SceneParticleNode::SceneParticleNode(std::uint32_t capacity, std::string name)
	: SceneNode(std::move(name))
	, pool_(std::make_shared<Gfx::ParticlePool>(Gfx::makeParticlePool(capacity)))
	, settings_(std::make_shared<Gfx::ParticleSettings>())
{
	settings_->maxParticles = capacity;
}

SceneParticleNode::~SceneParticleNode() = default;

Gfx::ParticlePool& SceneParticleNode::particles() noexcept { return *pool_; }

const Gfx::ParticlePool& SceneParticleNode::particles() const noexcept { return *pool_; }

Gfx::ParticleSettings& SceneParticleNode::settings() noexcept { return *settings_; }

const Gfx::ParticleSettings& SceneParticleNode::settings() const noexcept { return *settings_; }

void SceneParticleNode::update(const SceneUpdateContext& context)
{
	Gfx::updateParticles(*pool_, context.deltaSeconds, *settings_);
	// TODO: expose the pool to Gfx::ParticlesPass through the render adapter; the CPU seam is
	// intentionally the only update here.
}

void SceneParticleNode::accept(SceneVisitor& visitor)
{
	SceneNode::accept(visitor);
}

} // namespace Scene
} // namespace Lotte
