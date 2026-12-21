#include <Lotte/GFX/LteSkybox.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <array>
#include <algorithm>
#include <stdexcept>

namespace Lotte {
namespace Gfx {

namespace {

struct Layout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::SampledTextureBindingLayout, 3> sampled { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::TextureCube, 1,
			Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 1, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 2, Kld::TextureBindingType::Texture3D, 1,
			Kld::ShaderStage::Compute },
	} };
	std::array<Kld::SamplerBindingLayout, 3> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Compute },
		Kld::SamplerBindingLayout { 1, 1, Kld::ShaderStage::Compute },
		Kld::SamplerBindingLayout { 2, 1, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::UniformBufferBindingLayout, 1> uniformBuffers { {
		Kld::UniformBufferBindingLayout { 0, static_cast<std::uint32_t>(sizeof(SkyboxUniforms)),
			Kld::ShaderStage::Compute },
	} };
	std::array<Kld::StorageImageBindingLayout, 1> images { {
		Kld::StorageImageBindingLayout { 0, Kld::StorageAccess::WriteOnly,
			Kld::ShaderStage::Compute, 1 },
	} };
	Kld::PipelineBindingLayout binding {};
};

} // namespace

SkyboxPass::SkyboxPass() = default;
SkyboxPass::~SkyboxPass() = default;
SkyboxPass::SkyboxPass(SkyboxPass&&) noexcept = default;
SkyboxPass& SkyboxPass::operator=(SkyboxPass&&) noexcept = default;

SkyboxPass SkyboxPass::create(ResourceFactory& factory, ClipSpaceConventions conventions)
{
	SkyboxPass pass;
	pass.factory_ = &factory;
	pass.conventions_ = conventions;

	auto layout = std::make_shared<Layout>();
	const EmbeddedShader& compute = embeddedShader("skybox.comp");
	layout->shader = compute.descriptor();
	layout->binding.sampledTextures = layout->sampled.data();
	layout->binding.sampledTextureCount = static_cast<std::uint32_t>(layout->sampled.size());
	layout->binding.samplers = layout->samplers.data();
	layout->binding.samplerCount = static_cast<std::uint32_t>(layout->samplers.size());
	layout->binding.uniformBuffers = layout->uniformBuffers.data();
	layout->binding.uniformBufferCount =
		static_cast<std::uint32_t>(layout->uniformBuffers.size());
	layout->binding.storageImages = layout->images.data();
	layout->binding.storageImageCount = static_cast<std::uint32_t>(layout->images.size());
	factory.retain(layout);

	pass.pipeline_ = factory.createComputePipeline("LotteSkybox", &layout->shader,
				&layout->binding);
	pass.sampler_ = factory.createSampler(Kld::SamplerFiltering::LINEAR_MIPMAP_LINEAR,
					      Kld::SamplerWrapping::CLAMP_TO_EDGE);
	pass.atmosphereSampler_ = factory.createSampler(Kld::SamplerFiltering::LINEAR,
					      Kld::SamplerWrapping::CLAMP_TO_EDGE);
	pass.skyViewSampler_ = factory.createSampler(Kld::SamplerFiltering::LINEAR,
				      Kld::SamplerWrapping::CLAMP_TO_EDGE);
	static const std::array<std::uint8_t, 4> black { 0u, 0u, 0u, 255u };
	pass.atmosphereFallback_.emplace(factory.createTexture2D(Kld::TextureFormat::RGBA8U,
		1, 1, black.data()));
	pass.skyViewFallback_.emplace(factory.createTexture3D(Kld::TextureFormat::RGBA8U,
		1, 1, 1, black.data()));
	return pass;
}

void SkyboxPass::prepare(const glm::mat4& inverseViewProjection, float intensity)
{
	if (!isValid() || factory_ == nullptr) {
		return;
	}
	uniformData_ = std::make_shared<SkyboxUniforms>();
	uniformData_->inverseViewProjection = inverseViewProjection;
	uniformData_->skyParameters.x = intensity;
	// The y-up flag the fragment shader uses to turn the fullscreen triangle's attribute uv into
	// a top-left uv: 1 on OpenGL, 0 on Vulkan, where the attribute counts up from the bottom.
	uniformData_->skyParameters.y = conventions_.yDown() ? 0.0f : 1.0f;
	uniformData_->atmosphereParameters = atmosphereState;
	uniformData_->skyViewParameters = skyViewState;
	if (uniforms_.id() == 0) {
		uniforms_ = factory_->createBuffer(static_cast<std::uint32_t>(sizeof(SkyboxUniforms)),
						   Kld::BUFFER_USAGE_UNIFORM, uniformData_.get(),
						   uniformData_);
	} else {
		uniforms_.update(0, static_cast<std::uint32_t>(sizeof(SkyboxUniforms)),
				 uniformData_.get());
	}
}

void SkyboxPass::prepareAtmosphere(const glm::vec3& sunDirection, bool enabled) noexcept
{
	const glm::vec3 sun = glm::length(sunDirection) > 1e-6f
		? glm::normalize(sunDirection) : glm::vec3(0.0f, 1.0f, 0.0f);
	atmosphereState = glm::fvec4(enabled ? 1.0f : 0.0f, sun.x, sun.y, sun.z);
	if (!uniformData_) {
		return;
	}
	uniformData_->atmosphereParameters = atmosphereState;
	if (uniforms_.id() != 0 && factory_ != nullptr) {
		uniforms_.update(0, static_cast<std::uint32_t>(sizeof(SkyboxUniforms)),
			uniformData_.get());
	}
}

void SkyboxPass::prepareSkyView(bool enabled) noexcept
{
	skyViewState = glm::fvec4(enabled ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f);
	if (!uniformData_) {
		return;
	}
	uniformData_->skyViewParameters = skyViewState;
	if (uniforms_.id() != 0 && factory_ != nullptr) {
		uniforms_.update(0, static_cast<std::uint32_t>(sizeof(SkyboxUniforms)),
			uniformData_.get());
	}
}

void SkyboxPass::record(const RenderTarget& target, Kld::HandleId cube)
{
	record(target, cube, 0, 0);
}

void SkyboxPass::record(const RenderTarget& target, Kld::HandleId cube, Kld::HandleId atmosphereLut)
{
	record(target, cube, atmosphereLut, 0);
}

void SkyboxPass::record(const RenderTarget& target, Kld::HandleId cube, Kld::HandleId atmosphereLut,
		Kld::HandleId skyViewLut)
{
	if (!isValid() || factory_ == nullptr) {
		throw std::logic_error("SkyboxPass: the pass is invalid");
	}
	if (cube == 0 || uniforms_.id() == 0) {
		return;
	}
	CommandBuffer& commands = factory_->commands();
	// The destination extent belongs to the frame, not to the pass: put it into the block the
	// prepare() call built, so one uniform buffer serves every target size.
	uniformData_->targetRect = glm::fvec4(1.0f / static_cast<float>(target.width()),
		1.0f / static_cast<float>(target.height()), static_cast<float>(target.width()),
		static_cast<float>(target.height()));
	uniforms_.update(0, static_cast<std::uint32_t>(sizeof(SkyboxUniforms)), uniformData_.get());

	commands.push({ Kld::Opcode::BindComputePipeline,
		{ .opBindComputePipeline = { pipeline_.id() } } });
	commands.push({ Kld::Opcode::BindTexture,
			{ .opBindTexture = { 0, cube, Kld::TextureBindingType::TextureCube } } });
	commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 0, sampler_.id() } } });
	const Kld::HandleId atmosphere = atmosphereLut != 0
		? atmosphereLut : atmosphereFallback_->id();
	commands.push({ Kld::Opcode::BindTexture,
			{ .opBindTexture = { 1, atmosphere, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindSampler,
			{ .opBindSampler = { 1, atmosphereSampler_.id() } } });
	const Kld::HandleId skyView = skyViewLut != 0 ? skyViewLut : skyViewFallback_->id();
	commands.push({ Kld::Opcode::BindTexture,
			{ .opBindTexture = { 2, skyView, Kld::TextureBindingType::Texture3D } } });
	commands.push({ Kld::Opcode::BindSampler,
			{ .opBindSampler = { 2, skyViewSampler_.id() } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
			{ .opBindUniformBuffer = { 0, uniforms_.id(), 0,
						   static_cast<std::uint32_t>(sizeof(SkyboxUniforms)) } } });
	target.bindStorage(commands, 0, Kld::StorageAccess::WriteOnly);
	const std::uint32_t groupsX = (std::uint32_t(target.width()) + 7u) / 8u;
	const std::uint32_t groupsY = (std::uint32_t(target.height()) + 7u) / 8u;
	commands.push({ Kld::Opcode::DispatchCompute,
		{ .opDispatchCompute = { std::max(groupsX, 1u), std::max(groupsY, 1u), 1u } } });
	// The skybox is written before the forward pass opens a render pass on the same target:
	// the barrier names the colour-attachment stage as well as the sampler stages so the
	// attachment load is ordered after the compute store.
	recordImageBarrier(commands, target.colorImage().id(), Kld::ResourceState::ShaderWrite,
		Kld::ResourceState::ShaderRead, Kld::PIPELINE_STAGE_COMPUTE_SHADER,
		Kld::PIPELINE_STAGE_COMPUTE_SHADER | Kld::PIPELINE_STAGE_FRAGMENT_SHADER
			| Kld::PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT,
		Kld::ACCESS_SHADER_WRITE,
		Kld::ACCESS_SHADER_READ | Kld::ACCESS_COLOR_ATTACHMENT_READ
			| Kld::ACCESS_COLOR_ATTACHMENT_WRITE);
}

} // namespace Gfx
} // namespace Lotte
