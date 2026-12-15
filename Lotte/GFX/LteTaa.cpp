#include <Lotte/GFX/LteTaa.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/LteKld.hpp>
#include <algorithm>
#include <array>
#include <memory>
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

} // namespace

TaaPass::TaaPass() = default;
TaaPass::~TaaPass() = default;
TaaPass::TaaPass(TaaPass&&) noexcept = default;
TaaPass& TaaPass::operator=(TaaPass&&) noexcept = default;

TaaPass TaaPass::create(ResourceFactory& factory, std::uint16_t width, std::uint16_t height,
						const TaaSettings& settings, ClipSpaceConventions conventions)
{
	if (width == 0 || height == 0)
		throw std::invalid_argument("TaaPass: the target extent is zero");
	TaaPass pass;
	pass.factory_ = &factory;
	pass.settings_ = settings;
	pass.conventions_ = conventions;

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
			Kld::UniformBufferBindingLayout { 0, 160, Kld::ShaderStage::Fragment },
		} };
		Kld::PipelineBindingLayout binding {};
		std::array<Kld::ShaderBinaryDescriptor, 2> binaries {};
	};
	auto layout = std::make_shared<Layout>();
	layout->binding.sampledTextures = layout->textures.data();
	layout->binding.sampledTextureCount = 3;
	layout->binding.samplers = layout->samplers.data();
	layout->binding.samplerCount = 1;
	layout->binding.uniformBuffers = layout->uniforms.data();
	layout->binding.uniformBufferCount = 1;
	const EmbeddedShader& vertex = embeddedShader("grade.fullscreen");
	const EmbeddedShader& fragment = embeddedShader("taa.frag");
	layout->binaries[0] =
		Kld::ShaderBinaryDescriptor { vertex.stage, vertex.words, vertex.wordCount };
	layout->binaries[1] =
		Kld::ShaderBinaryDescriptor { fragment.stage, fragment.words, fragment.wordCount };
	factory.retain(layout);
	pass.pipeline_ = factory.createPipeline("LotteTaaResolve", layout->binaries.data(), 2, nullptr,
											&layout->binding);
	pass.sampler_ =
		factory.createSampler(Kld::SamplerFiltering::LINEAR, Kld::SamplerWrapping::CLAMP_TO_EDGE);

	RenderTargetDescription description;
	description.width = width;
	description.height = height;
	description.colorFormat = Kld::TextureFormat::RGBA16F;
	description.depth = false;
	description.mipLevels = 1;
	description.sampleable = true;
	RenderTarget first = RenderTarget::create(factory, description);
	RenderTarget second = RenderTarget::create(factory, description);
	pass.targets_ = PingPong<RenderTarget>(std::move(first), std::move(second));

	pass.uniformData_ = std::make_shared<Uniforms>();
	pass.uniformData_->texelSize = glm::fvec4(1.0f / float(width), 1.0f / float(height),
		conventions.yDown() ? 0.0f : 1.0f, 0.0f);
	pass.uniforms_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
		Kld::BUFFER_USAGE_UNIFORM, pass.uniformData_.get(), pass.uniformData_);
	return pass;
}

void TaaPass::record(Kld::HandleId currentColor, Kld::HandleId sceneDepth,
					 const glm::mat4& inverseViewProjection,
					 const glm::mat4& previousViewProjection)
{
	if (!isValid() || factory_ == nullptr)
		throw std::logic_error("TaaPass: the pass is invalid");
	uniformData_ = std::make_shared<Uniforms>();
	uniformData_->inverseViewProjection = inverseViewProjection;
	uniformData_->previousViewProjection = previousViewProjection;
	uniformData_->parameters = glm::fvec4(std::clamp(settings_.historyWeight, 0.0f, 0.98f),
		resetPending_ ? 1.0f : 0.0f, 0.0f, 0.0f);
	uniformData_->texelSize = glm::fvec4(1.0f / float(targets_.write().width()),
		1.0f / float(targets_.write().height()), conventions_.yDown() ? 0.0f : 1.0f, 0.0f);
	uniforms_ = factory_->createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
		Kld::BUFFER_USAGE_UNIFORM, uniformData_.get(), uniformData_);

	CommandBuffer& commands = factory_->commands();
	{
		RenderPassScope pass = targets_.write().beginPass(commands);
		setTargetViewport(commands, targets_.write(), conventions_);
		commands.push({ Kld::Opcode::BindPipeline, { .opBindPipeline = { pipeline_.id() } } });
		commands.push({ Kld::Opcode::BindTexture,
			{ .opBindTexture = { 0, currentColor, Kld::TextureBindingType::Texture2D } } });
		commands.push({ Kld::Opcode::BindTexture,
			{ .opBindTexture = { 1, targets_.read().colorImage().id(),
				Kld::TextureBindingType::Texture2D } } });
		commands.push({ Kld::Opcode::BindTexture,
			{ .opBindTexture = { 2, sceneDepth, Kld::TextureBindingType::Texture2D } } });
		commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 0, sampler_.id() } } });
		commands.push({ Kld::Opcode::BindUniformBuffer,
			{ .opBindUniformBuffer = { 0, uniforms_.id(), 0,
				static_cast<std::uint32_t>(sizeof(Uniforms)) } } });
		recordFullscreenDraw(commands);
	}
	targets_.swap();
	resetPending_ = false;
}

} // namespace Gfx
} // namespace Lotte
