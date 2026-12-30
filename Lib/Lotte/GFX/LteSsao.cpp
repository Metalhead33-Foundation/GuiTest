#include <Lotte/GFX/LteSsao.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LtePipeline.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <algorithm>
#include <memory>
#include <vector>
#include <stdexcept>
#include <utility>

namespace Lotte {
namespace Gfx {

namespace {

} // namespace

struct SsaoPass::Uniforms {
	glm::mat4 inverseViewProjection { 1.0f };
	glm::mat4 viewProjection { 1.0f };
	/// x maximum pixel radius, y strength, z world bias, w sample count.
	glm::fvec4 parameters { 160.0f, 2.0f, 0.02f, 24.0f };
	/// x/y one source texel, z y-flip, w world-space falloff radius.
	glm::fvec4 texelSize { 0.0f, 0.0f, 0.0f, 2.0f };
	/// x variant index (0 depth difference, 1 HBAO, 2 SAO, 3 GTAO), y directions,
	/// z radii per direction, w reserved.
	glm::fvec4 variantInfo { 0.0f, 8.0f, 2.0f, 0.0f };
};

namespace {

struct Layout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::SampledTextureBindingLayout, 4> sampled { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 1, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 2, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 3, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
	} };
	std::array<Kld::SamplerBindingLayout, 1> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::UniformBufferBindingLayout, 1> uniforms { {
		Kld::UniformBufferBindingLayout { 0, 176, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::StorageImageBindingLayout, 1> images { {
		Kld::StorageImageBindingLayout { 0, Kld::StorageAccess::WriteOnly,
			Kld::ShaderStage::Compute, 1 },
	} };
	Kld::PipelineBindingLayout binding {};
};

struct HalfLayout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::SampledTextureBindingLayout, 2> sampled { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 1, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
	} };
	std::array<Kld::SamplerBindingLayout, 1> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::UniformBufferBindingLayout, 1> uniforms { {
		Kld::UniformBufferBindingLayout { 0, 176, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::StorageImageBindingLayout, 1> images { {
		Kld::StorageImageBindingLayout { 0, Kld::StorageAccess::WriteOnly,
			Kld::ShaderStage::Compute, 1 },
	} };
	Kld::PipelineBindingLayout binding {};
};

struct UpsampleLayout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::SampledTextureBindingLayout, 5> sampled { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 1, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 2, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 3, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 4, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
	} };
	std::array<Kld::SamplerBindingLayout, 1> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::UniformBufferBindingLayout, 1> uniforms { {
		Kld::UniformBufferBindingLayout { 0, 176, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::StorageImageBindingLayout, 1> images { {
		Kld::StorageImageBindingLayout { 0, Kld::StorageAccess::WriteOnly,
			Kld::ShaderStage::Compute, 1 },
	} };
	Kld::PipelineBindingLayout binding {};
};

} // namespace

SsaoPass::SsaoPass() = default;
SsaoPass::~SsaoPass() = default;
SsaoPass::SsaoPass(SsaoPass&&) noexcept = default;
SsaoPass& SsaoPass::operator=(SsaoPass&&) noexcept = default;

SsaoPass SsaoPass::create(ResourceFactory& factory, ClipSpaceConventions conventions)
{
	SsaoPass pass;
	pass.factory_ = &factory;
	pass.conventions_ = conventions;

	const EmbeddedShader& compute = embeddedShader("ssao.comp");
	auto layout = std::make_shared<Layout>();
	layout->shader = compute.descriptor();
	layout->binding.sampledTextures = layout->sampled.data();
	layout->binding.sampledTextureCount = static_cast<std::uint32_t>(layout->sampled.size());
	layout->binding.samplers = layout->samplers.data();
	layout->binding.samplerCount = static_cast<std::uint32_t>(layout->samplers.size());
	layout->binding.uniformBuffers = layout->uniforms.data();
	layout->binding.uniformBufferCount = static_cast<std::uint32_t>(layout->uniforms.size());
	layout->binding.storageImages = layout->images.data();
	layout->binding.storageImageCount = static_cast<std::uint32_t>(layout->images.size());
	factory.retain(layout);
	pass.pipeline_ = factory.createComputePipeline("LotteSsaoPass", &layout->shader,
		&layout->binding);
	pass.sampler_ = factory.createSampler(Kld::SamplerFiltering::NEAREST,
		Kld::SamplerWrapping::CLAMP_TO_EDGE);
	pass.uniformRing_[0] = std::make_shared<Uniforms>();
	pass.uniforms_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
		Kld::BUFFER_USAGE_UNIFORM, pass.uniformRing_[0].get(), pass.uniformRing_[0]);
	return pass;
}

SsaoPass SsaoPass::createHalfResolution(ResourceFactory& factory, std::uint16_t width,
	std::uint16_t height, ClipSpaceConventions conventions)
{
	SsaoPass pass;
	pass.factory_ = &factory;
	pass.conventions_ = conventions;
	pass.halfResolution_ = true;

	const std::uint16_t halfW = std::max<std::uint16_t>(1u, static_cast<std::uint16_t>((width + 1u) / 2u));
	const std::uint16_t halfH = std::max<std::uint16_t>(1u, static_cast<std::uint16_t>((height + 1u) / 2u));
	RenderTargetDescription halfDesc;
	halfDesc.width = halfW;
	halfDesc.height = halfH;
	halfDesc.colorFormat = Kld::TextureFormat::RGBA16F;
	halfDesc.depth = false;
	halfDesc.sampleable = true;
	pass.halfTarget_ = RenderTarget::create(factory, halfDesc);

	const EmbeddedShader& halfShader = embeddedShader("ssao_half.comp");
	auto halfLayout = std::make_shared<HalfLayout>();
	halfLayout->shader = halfShader.descriptor();
	halfLayout->binding.sampledTextures = halfLayout->sampled.data();
	halfLayout->binding.sampledTextureCount = static_cast<std::uint32_t>(halfLayout->sampled.size());
	halfLayout->binding.samplers = halfLayout->samplers.data();
	halfLayout->binding.samplerCount = static_cast<std::uint32_t>(halfLayout->samplers.size());
	halfLayout->binding.uniformBuffers = halfLayout->uniforms.data();
	halfLayout->binding.uniformBufferCount = static_cast<std::uint32_t>(halfLayout->uniforms.size());
	halfLayout->binding.storageImages = halfLayout->images.data();
	halfLayout->binding.storageImageCount = static_cast<std::uint32_t>(halfLayout->images.size());
	factory.retain(halfLayout);
	pass.halfPipeline_ = factory.createComputePipeline("LotteSsaoHalfPass", &halfLayout->shader,
		&halfLayout->binding);

	const EmbeddedShader& upShader = embeddedShader("ssao_upsample.comp");
	auto upLayout = std::make_shared<UpsampleLayout>();
	upLayout->shader = upShader.descriptor();
	upLayout->binding.sampledTextures = upLayout->sampled.data();
	upLayout->binding.sampledTextureCount = static_cast<std::uint32_t>(upLayout->sampled.size());
	upLayout->binding.samplers = upLayout->samplers.data();
	upLayout->binding.samplerCount = static_cast<std::uint32_t>(upLayout->samplers.size());
	upLayout->binding.uniformBuffers = upLayout->uniforms.data();
	upLayout->binding.uniformBufferCount = static_cast<std::uint32_t>(upLayout->uniforms.size());
	upLayout->binding.storageImages = upLayout->images.data();
	upLayout->binding.storageImageCount = static_cast<std::uint32_t>(upLayout->images.size());
	factory.retain(upLayout);
	pass.upsamplePipeline_ = factory.createComputePipeline("LotteSsaoUpsamplePass",
		&upLayout->shader, &upLayout->binding);

	pass.sampler_ = factory.createSampler(Kld::SamplerFiltering::NEAREST,
		Kld::SamplerWrapping::CLAMP_TO_EDGE);
	pass.uniformRing_[0] = std::make_shared<Uniforms>();
	pass.uniforms_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
		Kld::BUFFER_USAGE_UNIFORM, pass.uniformRing_[0].get(), pass.uniformRing_[0]);
	pass.halfUniformRing_[0] = std::make_shared<Uniforms>();
	pass.halfUniforms_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
		Kld::BUFFER_USAGE_UNIFORM, pass.halfUniformRing_[0].get(), pass.halfUniformRing_[0]);
	return pass;
}

void SsaoPass::record(Kld::HandleId sceneColor, Kld::HandleId sceneDepth,
	Kld::HandleId sceneNormal, Kld::HandleId sceneAmbient,
	const glm::mat4& inverseViewProjection,
	const SsaoSettings& settings, std::uint16_t width, std::uint16_t height,
	Kld::HandleId destination)
{
	static_assert(sizeof(Uniforms) == 176,
				  "SsaoPass uniforms must stay a 176-byte std140 block");
	if (!isValid() || factory_ == nullptr) {
		throw std::logic_error("SsaoPass: the pass is invalid");
	}
	const std::size_t slot = uniformRingSlot_;
	uniformRingSlot_ = (uniformRingSlot_ + 1u) % kUniformRingSize;
	std::shared_ptr<Uniforms>& data = uniformRing_[slot];
	if (!data || data.use_count() > 1) {
		data = std::make_shared<Uniforms>();
	}
	data->inverseViewProjection = inverseViewProjection;
	data->viewProjection = glm::inverse(inverseViewProjection);
	data->parameters = glm::fvec4(std::max(settings.radius, 0.001f),
		std::max(settings.intensity, 0.0f), std::max(settings.bias, 0.0f),
		float(std::min<std::uint32_t>(settings.sampleCount, 24u)));
	data->texelSize = glm::fvec4(width > 0 ? 1.0f / float(width) : 0.0f,
		height > 0 ? 1.0f / float(height) : 0.0f,
		conventions_.yDown() ? 0.0f : 1.0f, std::max(settings.worldRadius, 0.01f));
	// The variant's direction/ring counts are the CPU reference's (`SsaoDetail::horizonEstimate`):
	// HBAO 8x2, SAO 6x3, GTAO 6x4; the base spiral ignores the field.
	switch (settings.variant) {
	case SsaoVariant::Hbao:
		data->variantInfo = glm::fvec4(1.0f, 8.0f, 2.0f, 0.0f);
		break;
	case SsaoVariant::Sao:
		data->variantInfo = glm::fvec4(2.0f, 6.0f, 3.0f, 0.0f);
		break;
	case SsaoVariant::Gtao:
		data->variantInfo = glm::fvec4(3.0f, 6.0f, 4.0f, 0.0f);
		break;
	case SsaoVariant::DepthDifference:
		data->variantInfo = glm::fvec4(0.0f, 8.0f, 2.0f, 0.0f);
		break;
	}
	factory_->retain(data);
	CommandBuffer& commands = factory_->commands();
	commands.push({ Kld::Opcode::UpdateBufferObject,
		{ .opUpdateBufferObject = { uniforms_.id(), 0u,
									static_cast<std::uint32_t>(sizeof(Uniforms)),
									data.get() } } });

	if (halfResolution_) {
		std::shared_ptr<Uniforms>& halfData = halfUniformRing_[slot];
		if (!halfData || halfData.use_count() > 1) {
			halfData = std::make_shared<Uniforms>();
		}
		*halfData = *data;
		const std::uint16_t halfW = halfTarget_.width();
		const std::uint16_t halfH = halfTarget_.height();
		halfData->parameters.x = std::max(settings.radius * 0.5f, 1.0f);
		halfData->texelSize.x = halfW > 0 ? 1.0f / float(halfW) : 0.0f;
		halfData->texelSize.y = halfH > 0 ? 1.0f / float(halfH) : 0.0f;
		factory_->retain(halfData);
		commands.push({ Kld::Opcode::UpdateBufferObject,
			{ .opUpdateBufferObject = { halfUniforms_.id(), 0u,
										static_cast<std::uint32_t>(sizeof(Uniforms)),
										halfData.get() } } });

		commands.push({ Kld::Opcode::BindComputePipeline,
			{ .opBindComputePipeline = { halfPipeline_.id() } } });
		commands.push({ Kld::Opcode::BindTexture,
			{ .opBindTexture = { 0, sceneDepth, Kld::TextureBindingType::Texture2D } } });
		commands.push({ Kld::Opcode::BindTexture,
			{ .opBindTexture = { 1, sceneNormal, Kld::TextureBindingType::Texture2D } } });
		commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 0, sampler_.id() } } });
		commands.push({ Kld::Opcode::BindUniformBuffer,
			{ .opBindUniformBuffer = { 0, halfUniforms_.id(), 0,
									  static_cast<std::uint32_t>(sizeof(Uniforms)) } } });
		recordBindStorageImage(commands, halfTarget_.colorImage().id(), 0,
			Kld::StorageAccess::WriteOnly);
		commands.push({ Kld::Opcode::DispatchCompute,
			{ .opDispatchCompute = { std::max((std::uint32_t(halfW) + 7u) / 8u, 1u),
									 std::max((std::uint32_t(halfH) + 7u) / 8u, 1u), 1u } } });
		recordImageBarrier(commands, halfTarget_.colorImage().id(), Kld::ResourceState::ShaderWrite,
			Kld::ResourceState::ShaderRead, Kld::PIPELINE_STAGE_COMPUTE_SHADER,
			Kld::PIPELINE_STAGE_COMPUTE_SHADER, Kld::ACCESS_SHADER_WRITE,
			Kld::ACCESS_SHADER_READ);

		commands.push({ Kld::Opcode::BindComputePipeline,
			{ .opBindComputePipeline = { upsamplePipeline_.id() } } });
		commands.push({ Kld::Opcode::BindTexture,
			{ .opBindTexture = { 0, sceneColor, Kld::TextureBindingType::Texture2D } } });
		commands.push({ Kld::Opcode::BindTexture,
			{ .opBindTexture = { 1, sceneDepth, Kld::TextureBindingType::Texture2D } } });
		commands.push({ Kld::Opcode::BindTexture,
			{ .opBindTexture = { 2, sceneNormal, Kld::TextureBindingType::Texture2D } } });
		commands.push({ Kld::Opcode::BindTexture,
			{ .opBindTexture = { 3, sceneAmbient, Kld::TextureBindingType::Texture2D } } });
		commands.push({ Kld::Opcode::BindTexture,
			{ .opBindTexture = { 4, halfTarget_.colorImage().id(),
								 Kld::TextureBindingType::Texture2D } } });
		commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 0, sampler_.id() } } });
		commands.push({ Kld::Opcode::BindUniformBuffer,
			{ .opBindUniformBuffer = { 0, uniforms_.id(), 0,
									  static_cast<std::uint32_t>(sizeof(Uniforms)) } } });
		recordBindStorageImage(commands, destination, 0, Kld::StorageAccess::WriteOnly);
		commands.push({ Kld::Opcode::DispatchCompute,
			{ .opDispatchCompute = { std::max((std::uint32_t(width) + 7u) / 8u, 1u),
									 std::max((std::uint32_t(height) + 7u) / 8u, 1u), 1u } } });
		recordImageBarrier(commands, destination, Kld::ResourceState::ShaderWrite,
			Kld::ResourceState::ShaderRead, Kld::PIPELINE_STAGE_COMPUTE_SHADER,
			Kld::PIPELINE_STAGE_COMPUTE_SHADER | Kld::PIPELINE_STAGE_FRAGMENT_SHADER,
			Kld::ACCESS_SHADER_WRITE, Kld::ACCESS_SHADER_READ);
		return;
	}

	commands.push({ Kld::Opcode::BindComputePipeline,
		{ .opBindComputePipeline = { pipeline_.id() } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 0, sceneColor, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 1, sceneDepth, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 2, sceneNormal, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 3, sceneAmbient, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 0, sampler_.id() } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
		{ .opBindUniformBuffer = { 0, uniforms_.id(), 0,
								  static_cast<std::uint32_t>(sizeof(Uniforms)) } } });
	recordBindStorageImage(commands, destination, 0, Kld::StorageAccess::WriteOnly);
	const std::uint32_t groupsX = (std::uint32_t(width) + 7u) / 8u;
	const std::uint32_t groupsY = (std::uint32_t(height) + 7u) / 8u;
	commands.push({ Kld::Opcode::DispatchCompute,
		{ .opDispatchCompute = { std::max(groupsX, 1u), std::max(groupsY, 1u), 1u } } });
	recordImageBarrier(commands, destination, Kld::ResourceState::ShaderWrite,
		Kld::ResourceState::ShaderRead, Kld::PIPELINE_STAGE_COMPUTE_SHADER,
		Kld::PIPELINE_STAGE_COMPUTE_SHADER | Kld::PIPELINE_STAGE_FRAGMENT_SHADER,
		Kld::ACCESS_SHADER_WRITE, Kld::ACCESS_SHADER_READ);
}

} // namespace Gfx
} // namespace Lotte
