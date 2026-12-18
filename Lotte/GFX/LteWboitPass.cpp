#include <Lotte/GFX/LteWboitPass.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LteScreenSpace.hpp>
#include <array>
#include <stdexcept>

namespace Lotte {
namespace Gfx {

namespace {

void setTargetViewport(CommandBuffer& commands, const RenderTarget& target,
		const ClipSpaceConventions& conventions)
{
	const float height = static_cast<float>(target.height());
	const PixelRect viewport = conventions.halRect(
		PixelRect { 0.0f, 0.0f, static_cast<float>(target.width()), height }, height);
	KldOopDetail::setViewport(commands, viewport.x, viewport.y, viewport.width, viewport.height,
		0.0f, 1.0f);
}

void recordFullscreenDraw(CommandBuffer& commands)
{
	commands.push({ Kld::Opcode::DrawTriangles, { .opDrawTriangles = { 0, 3 } } });
}

struct Layout {
	std::array<Kld::SampledTextureBindingLayout, 3> textures { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 1, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 2, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Fragment },
	} };
	std::array<Kld::SamplerBindingLayout, 1> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Fragment },
	} };
	std::array<Kld::UniformBufferBindingLayout, 1> uniforms { {
		Kld::UniformBufferBindingLayout { 0, 16, Kld::ShaderStage::Fragment },
	} };
	Kld::PipelineBindingLayout binding {};
	std::array<Kld::ShaderBinaryDescriptor, 2> binaries {};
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
	const EmbeddedShader& vertex = embeddedShader("grade.fullscreen");
	const EmbeddedShader& fragment = embeddedShader("wboit.resolve");
	layout->binaries[0] = Kld::ShaderBinaryDescriptor { vertex.stage, vertex.words, vertex.wordCount };
	layout->binaries[1] = Kld::ShaderBinaryDescriptor { fragment.stage, fragment.words,
		fragment.wordCount };
	factory.retain(layout);
	pass.pipeline_ = factory.createPipeline("LotteWboit", layout->binaries.data(), 2, nullptr,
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
	pass.uniformData_->flipV = conventions.yDown() ? 1.0f : 0.0f;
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
	RenderPassScope scope = result_.beginPass(commands);
	setTargetViewport(commands, result_, conventions_);
	commands.push({ Kld::Opcode::BindPipeline, { .opBindPipeline = { pipeline_.id() } } });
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
	recordFullscreenDraw(commands);
}

} // namespace Gfx
} // namespace Lotte
