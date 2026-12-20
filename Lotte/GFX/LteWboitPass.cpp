#include <Lotte/GFX/LteWboitPass.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LteScreenSpace.hpp>
#include <array>
#include <stdexcept>

namespace Lotte {
namespace Gfx {

namespace {

struct Layout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::SampledTextureBindingLayout, 3> textures { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 1, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 2, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
	} };
	std::array<Kld::SamplerBindingLayout, 1> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::UniformBufferBindingLayout, 1> uniforms { {
		Kld::UniformBufferBindingLayout { 0, 16, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::StorageImageBindingLayout, 1> images { {
		Kld::StorageImageBindingLayout { 0, Kld::StorageAccess::WriteOnly,
			Kld::ShaderStage::Compute, 1 },
	} };
	Kld::PipelineBindingLayout binding {};
};

} // namespace

WboitPass::WboitPass() = default;
WboitPass::~WboitPass() = default;
WboitPass::WboitPass(WboitPass&&) noexcept = default;
WboitPass& WboitPass::operator=(WboitPass&&) noexcept = default;

WboitPass WboitPass::create(ResourceFactory& factory, std::uint16_t width,
		std::uint16_t height, ClipSpaceConventions conventions)
{
	if (width == 0 || height == 0)
		throw std::invalid_argument("WboitPass: the target extent is zero");
	WboitPass pass;
	pass.factory_ = &factory;
	pass.conventions_ = conventions;

	auto layout = std::make_shared<Layout>();
	layout->binding.sampledTextures = layout->textures.data();
	layout->binding.sampledTextureCount = static_cast<std::uint32_t>(layout->textures.size());
	layout->binding.samplers = layout->samplers.data();
	layout->binding.samplerCount = static_cast<std::uint32_t>(layout->samplers.size());
	layout->binding.uniformBuffers = layout->uniforms.data();
	layout->binding.uniformBufferCount = static_cast<std::uint32_t>(layout->uniforms.size());
	layout->binding.storageImages = layout->images.data();
	layout->binding.storageImageCount = static_cast<std::uint32_t>(layout->images.size());
	const EmbeddedShader& compute = embeddedShader("wboit.resolve");
	layout->shader = compute.descriptor();
	factory.retain(layout);
	pass.pipeline_ = factory.createComputePipeline("LotteWboit", &layout->shader,
		&layout->binding);
	pass.sampler_ = factory.createSampler(Kld::SamplerFiltering::LINEAR,
		Kld::SamplerWrapping::CLAMP_TO_EDGE);

	RenderTargetDescription description;
	description.width = width;
	description.height = height;
	description.colorFormat = Kld::TextureFormat::RGBA16F;
	description.depth = false;
	description.mipLevels = 1;
	description.sampleable = true;
	pass.accumulation_ = RenderTarget::create(factory, description);
	pass.revealage_ = RenderTarget::create(factory, description);
	pass.result_ = RenderTarget::create(factory, description);

	pass.uniformData_ = std::make_shared<Uniforms>();
	pass.uniformData_->flipV = 1.0f;
	pass.uniformData_->targetTexelX = 1.0f / float(width);
	pass.uniformData_->targetTexelY = 1.0f / float(height);
	pass.uniforms_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
		Kld::BUFFER_USAGE_UNIFORM, pass.uniformData_.get(), pass.uniformData_);
	return pass;
}

void WboitPass::record(Kld::HandleId background)
{
	if (!isValid() || factory_ == nullptr)
		throw std::logic_error("WboitPass: the pass is invalid");
	record(background, accumulation_.colorImage().id(), revealage_.colorImage().id());
}

void WboitPass::record(Kld::HandleId background, Kld::HandleId accumulation,
		Kld::HandleId revealage)
{
	if (!isValid() || factory_ == nullptr)
		throw std::logic_error("WboitPass: the pass is invalid");
	CommandBuffer& commands = factory_->commands();
	commands.push({ Kld::Opcode::BindComputePipeline,
		{ .opBindComputePipeline = { pipeline_.id() } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 0, background, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 1, accumulation, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 2, revealage, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 0, sampler_.id() } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
		{ .opBindUniformBuffer = { 0, uniforms_.id(), 0,
			static_cast<std::uint32_t>(sizeof(Uniforms)) } } });
	result_.bindStorage(commands, 0, Kld::StorageAccess::WriteOnly);
	const std::uint32_t groupsX = (std::uint32_t(result_.width()) + 7u) / 8u;
	const std::uint32_t groupsY = (std::uint32_t(result_.height()) + 7u) / 8u;
	commands.push({ Kld::Opcode::DispatchCompute,
		{ .opDispatchCompute = { std::max(groupsX, 1u), std::max(groupsY, 1u), 1u } } });
	recordImageBarrier(commands, result_.colorImage().id(),
		Kld::ResourceState::ShaderWrite, Kld::ResourceState::ShaderRead,
		Kld::PIPELINE_STAGE_COMPUTE_SHADER,
		Kld::PIPELINE_STAGE_COMPUTE_SHADER | Kld::PIPELINE_STAGE_FRAGMENT_SHADER,
		Kld::ACCESS_SHADER_WRITE, Kld::ACCESS_SHADER_READ);
}

} // namespace Gfx
} // namespace Lotte
