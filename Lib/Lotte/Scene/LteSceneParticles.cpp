#include <Lotte/Scene/LteSceneParticles.hpp>
#include <Lotte/Scene/LteSceneTraversal.hpp>
#include <Lotte/GFX/LteParticles.hpp>
#include <algorithm>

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

Gfx::ParticlesPass SceneParticleNode::createPass(Gfx::ResourceFactory& factory) const
{
	return Gfx::ParticlesPass::create(factory,
		static_cast<std::uint32_t>(std::max<std::size_t>(pool_->capacity, 1u)));
}

bool SceneParticleNode::recordCompute(Gfx::ParticlesPass& pass, CommandBuffer& commands,
		float deltaSeconds) const
{
	if (!pass.isValid())
		return false;
	pass.recordCompute(commands, deltaSeconds, *settings_);
	return true;
}

bool SceneParticleNode::recordDraw(Gfx::ParticlesPass& pass, CommandBuffer& commands,
		Kld::HandleId sceneDepth, const glm::mat4& viewProjection, const glm::vec3& cameraRight,
		const glm::vec3& cameraUp, float fadeDistance) const
{
	if (!pass.isValid())
		return false;
	pass.recordDraw(commands, sceneDepth, viewProjection, cameraRight, cameraUp, fadeDistance);
	return true;
}

void SceneParticleNode::update(const SceneUpdateContext& context)
{
	Gfx::updateParticles(*pool_, context.deltaSeconds, *settings_);
}

void SceneParticleNode::accept(SceneVisitor& visitor)
{
	SceneNode::accept(visitor);
}

} // namespace Scene
} // namespace Lotte
