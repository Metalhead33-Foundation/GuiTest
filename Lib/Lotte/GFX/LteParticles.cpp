#include <Lotte/GFX/LteParticles.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace Lotte {
namespace Gfx {
namespace {

constexpr std::uint32_t kFloatsPerParticle = 4;
constexpr std::uint32_t kIndirectWords = 5;

} // namespace

ParticlePool makeParticlePool(std::uint32_t capacity)
{
	ParticlePool pool;
	pool.capacity = capacity;
	pool.particles.reserve(capacity);
	return pool;
}

bool spawnParticle(ParticlePool& pool, const Particle& particle)
{
	if (pool.capacity == 0)
		return false;
	if (pool.particles.size() < pool.capacity) {
		pool.particles.push_back(particle);
		return true;
	}
	if (pool.particles.empty())
		return false;
	const std::size_t slot = pool.cursor % pool.particles.size();
	pool.particles[slot] = particle;
	pool.cursor = (pool.cursor + 1u) % pool.particles.size();
	return true;
}

std::uint32_t updateParticles(ParticlePool& pool, float deltaSeconds,
		const ParticleSettings& settings)
{
	const float dt = std::max(deltaSeconds, 0.0f);
	const float drag = std::clamp(settings.drag, 0.0f, 10.0f);
	const float damping = std::exp(-drag * dt);
	std::uint32_t aliveCount = 0;
	for (Particle& particle : pool.particles) {
		if (!particle.alive)
			continue;
		particle.age += dt;
		if (particle.lifetime > 0.0f && particle.age >= particle.lifetime) {
			particle.alive = false;
			continue;
		}
		particle.velocity += settings.gravity * dt;
		particle.velocity *= damping;
		particle.position += particle.velocity * dt;
		++aliveCount;
	}
	return aliveCount;
}

std::array<glm::fvec4, 4> packParticle(const Particle& particle)
{
	std::array<glm::fvec4, 4> packed {};
	packed[0] = glm::fvec4(particle.position, particle.age);
	packed[1] = glm::fvec4(particle.velocity, particle.lifetime);
	packed[2] = glm::fvec4(glm::fvec3(particle.colour), particle.size);
	packed[3] = glm::fvec4(particle.alive ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f);
	return packed;
}

namespace {

struct ComputeLayout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::StorageBufferBindingLayout, 3> storage { {
		Kld::StorageBufferBindingLayout { 0, 0, Kld::StorageAccess::ReadWrite,
			Kld::ShaderStage::Compute },
		Kld::StorageBufferBindingLayout { 1, 32, Kld::StorageAccess::ReadOnly,
			Kld::ShaderStage::Compute },
		Kld::StorageBufferBindingLayout { 2, 20, Kld::StorageAccess::ReadWrite,
			Kld::ShaderStage::Compute },
	} };
	Kld::PipelineBindingLayout binding {};
};

struct DrawLayout {
	std::array<Kld::ShaderBinaryDescriptor, 2> binaries {};
	std::array<Kld::StorageBufferBindingLayout, 1> storage { {
		Kld::StorageBufferBindingLayout { 0, 0, Kld::StorageAccess::ReadOnly,
			Kld::ShaderStage::Vertex },
	} };
	std::array<Kld::SampledTextureBindingLayout, 1> textures { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Fragment },
	} };
	std::array<Kld::SamplerBindingLayout, 1> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Fragment },
	} };
	std::array<Kld::UniformBufferBindingLayout, 2> uniforms { {
		Kld::UniformBufferBindingLayout { 0, 96, Kld::ShaderStage::Vertex },
		Kld::UniformBufferBindingLayout { 1, 16, Kld::ShaderStage::Fragment },
	} };
	Kld::PipelineBindingLayout binding {};
};

} // namespace

ParticlesPass::ParticlesPass() = default;
ParticlesPass::~ParticlesPass() = default;
ParticlesPass::ParticlesPass(ParticlesPass&&) noexcept = default;
ParticlesPass& ParticlesPass::operator=(ParticlesPass&&) noexcept = default;

ParticlesPass ParticlesPass::create(ResourceFactory& factory, std::uint32_t maxParticles)
{
	return ParticlesPass::create(factory, maxParticles, ParticleShaderOverrides {});
}

ParticlesPass ParticlesPass::create(ResourceFactory& factory, std::uint32_t maxParticles,
		const ParticleShaderOverrides& shaders)
{
	if (maxParticles == 0)
		throw std::invalid_argument("ParticlesPass: maxParticles must be non-zero");
	ParticlesPass pass;
	pass.factory_ = &factory;
	pass.maxParticles_ = maxParticles;
	const std::uint32_t particleBytes =
		maxParticles * kFloatsPerParticle * static_cast<std::uint32_t>(sizeof(glm::fvec4));
	const std::uint32_t indirectBytes = kIndirectWords
		* static_cast<std::uint32_t>(sizeof(std::uint32_t));

	auto computeLayout = std::make_shared<ComputeLayout>();
	if (shaders.computeShader) {
		auto bin = std::make_shared<ShaderBinary>(*shaders.computeShader);
		computeLayout->shader = bin->descriptor();
		factory.retain(std::move(bin));
	} else {
		const EmbeddedShader& compute = embeddedShader("particles.comp");
		computeLayout->shader = compute.descriptor();
	}
	computeLayout->storage[0].size = particleBytes;
	computeLayout->binding.storageBuffers = computeLayout->storage.data();
	computeLayout->binding.storageBufferCount =
		static_cast<std::uint32_t>(computeLayout->storage.size());
	factory.retain(computeLayout);
	pass.computePipeline_ = factory.createComputePipeline("LotteParticles",
		&computeLayout->shader, &computeLayout->binding);

	auto drawLayout = std::make_shared<DrawLayout>();
	if (shaders.vertexShader) {
		auto bin = std::make_shared<ShaderBinary>(*shaders.vertexShader);
		drawLayout->binaries[0] = bin->descriptor();
		factory.retain(std::move(bin));
	} else {
		const EmbeddedShader& vertex = embeddedShader("particles.vert");
		drawLayout->binaries[0] = Kld::ShaderBinaryDescriptor { vertex.stage, vertex.words,
			vertex.wordCount };
	}
	if (shaders.fragmentShader) {
		auto bin = std::make_shared<ShaderBinary>(*shaders.fragmentShader);
		drawLayout->binaries[1] = bin->descriptor();
		factory.retain(std::move(bin));
	} else {
		const EmbeddedShader& fragment = embeddedShader("particles.frag");
		drawLayout->binaries[1] = Kld::ShaderBinaryDescriptor { fragment.stage, fragment.words,
			fragment.wordCount };
	}
	drawLayout->storage[0].size = particleBytes;
	drawLayout->binding.storageBuffers = drawLayout->storage.data();
	drawLayout->binding.storageBufferCount =
		static_cast<std::uint32_t>(drawLayout->storage.size());
	drawLayout->binding.sampledTextures = drawLayout->textures.data();
	drawLayout->binding.sampledTextureCount =
		static_cast<std::uint32_t>(drawLayout->textures.size());
	drawLayout->binding.samplers = drawLayout->samplers.data();
	drawLayout->binding.samplerCount = static_cast<std::uint32_t>(drawLayout->samplers.size());
	drawLayout->binding.uniformBuffers = drawLayout->uniforms.data();
	drawLayout->binding.uniformBufferCount =
		static_cast<std::uint32_t>(drawLayout->uniforms.size());
	factory.retain(drawLayout);
	pass.drawPipeline_ = factory.createPipeline("LotteParticlesBillboard",
		drawLayout->binaries.data(), 2, nullptr, &drawLayout->binding);

	pass.particles_ = factory.createBuffer(particleBytes, Kld::BUFFER_USAGE_STORAGE);
	pass.settings_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(ComputeSettings)),
		Kld::BUFFER_USAGE_STORAGE);
	pass.indirect_ = factory.createBuffer(indirectBytes,
		Kld::BUFFER_USAGE_STORAGE | Kld::BUFFER_USAGE_INDIRECT);
	const std::array<std::uint32_t, 6> indices { 0u, 1u, 2u, 0u, 2u, 3u };
	auto indexData = std::make_shared<std::array<std::uint32_t, 6> >(indices);
	pass.quadIndices_ = factory.createBuffer(
		static_cast<std::uint32_t>(sizeof(indices)), Kld::BUFFER_USAGE_INDEX, indexData->data(),
		indexData);
	pass.cameraData_ = std::make_shared<CameraUniforms>();
	pass.cameraBuffer_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(CameraUniforms)),
		Kld::BUFFER_USAGE_UNIFORM, pass.cameraData_.get(), pass.cameraData_);
	pass.fadeData_ = std::make_shared<FadeUniforms>();
	pass.fadeBuffer_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(FadeUniforms)),
		Kld::BUFFER_USAGE_UNIFORM, pass.fadeData_.get(), pass.fadeData_);
	pass.sampler_ = factory.createSampler(Kld::SamplerFiltering::NEAREST,
		Kld::SamplerWrapping::CLAMP_TO_EDGE);
	return pass;
}

void ParticlesPass::recordCompute(CommandBuffer& commands, float deltaSeconds,
		const ParticleSettings& settings)
{
	if (!isValid())
		return;
	ComputeSettings data;
	data.gravityAndDrag = glm::fvec4(settings.gravity, std::clamp(settings.drag, 0.0f, 10.0f));
	data.parameters = glm::fvec4(std::max(deltaSeconds, 0.0f), float(maxParticles_), 0.0f, 0.0f);
	const std::uint32_t settingsBytes = static_cast<std::uint32_t>(sizeof(ComputeSettings));
	const std::uint32_t particleBytes = maxParticles_ * kFloatsPerParticle
		* static_cast<std::uint32_t>(sizeof(glm::fvec4));
	const std::uint32_t indirectBytes = kIndirectWords
		* static_cast<std::uint32_t>(sizeof(std::uint32_t));
	settings_.update(0, settingsBytes, &data);
	const std::array<std::uint32_t, 5> initialIndirect { 6u, maxParticles_, 0u, 0u, 0u };
	indirect_.update(0, indirectBytes, initialIndirect.data());
	commands.push({ Kld::Opcode::BindComputePipeline,
		{ .opBindComputePipeline = { computePipeline_.id() } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 0, particles_.id(), 0, particleBytes,
			Kld::StorageAccess::ReadWrite } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 1, settings_.id(), 0, settingsBytes,
			Kld::StorageAccess::ReadOnly } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 2, indirect_.id(), 0, indirectBytes,
			Kld::StorageAccess::ReadWrite } } });
	const std::uint32_t groups = (maxParticles_ + 63u) / 64u;
	commands.push({ Kld::Opcode::DispatchCompute,
		{ .opDispatchCompute = { std::max(groups, 1u), 1u, 1u } } });
}

void ParticlesPass::recordDraw(CommandBuffer& commands, Kld::HandleId sceneDepth,
		const glm::mat4& viewProjection, const glm::vec3& cameraRight,
		const glm::vec3& cameraUp, float fadeDistance)
{
	if (!isValid())
		return;
	cameraData_->viewProjection = viewProjection;
	cameraData_->cameraRight = glm::fvec4(glm::normalize(cameraRight), 0.0f);
	cameraData_->cameraUp = glm::fvec4(glm::normalize(cameraUp), 0.0f);
	fadeData_->parameters = glm::fvec4(std::max(fadeDistance, 0.0f), 0.0f, 0.0f, 0.0f);
	cameraBuffer_.update(0, static_cast<std::uint32_t>(sizeof(CameraUniforms)),
		cameraData_.get());
	fadeBuffer_.update(0, static_cast<std::uint32_t>(sizeof(FadeUniforms)), fadeData_.get());
	const std::uint32_t particleBytes = maxParticles_ * kFloatsPerParticle
		* static_cast<std::uint32_t>(sizeof(glm::fvec4));
	commands.push({ Kld::Opcode::BindPipeline, { .opBindPipeline = { drawPipeline_.id() } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 0, particles_.id(), 0, particleBytes,
			Kld::StorageAccess::ReadOnly } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 0, sceneDepth, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 0, sampler_.id() } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
		{ .opBindUniformBuffer = { 0, cameraBuffer_.id(), 0,
			static_cast<std::uint32_t>(sizeof(CameraUniforms)) } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
		{ .opBindUniformBuffer = { 1, fadeBuffer_.id(), 0,
			static_cast<std::uint32_t>(sizeof(FadeUniforms)) } } });
	quadIndices_.bindIndex(0, Kld::IndexType::Uint32);
	commands.push({ Kld::Opcode::DrawIndexedIndirect,
		{ .opDrawIndexedIndirect = { indirect_.id(), 0, 1u,
			kIndirectWords * static_cast<std::uint32_t>(sizeof(std::uint32_t)) } } });
}

} // namespace Gfx
} // namespace Lotte
