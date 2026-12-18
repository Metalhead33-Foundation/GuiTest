#include <Lotte/GFX/LteSsao.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LtePipeline.hpp>
#include <algorithm>
#include <memory>
#include <vector>
#include <stdexcept>
#include <utility>

namespace Lotte {
namespace Gfx {

namespace {

void recordFullscreenDraw(CommandBuffer& commands)
{
	commands.push({ Kld::Opcode::DrawTriangles, { .opDrawTriangles = { 0, 3 } } });
}

} // namespace

struct SsaoPass::Uniforms {
	glm::mat4 inverseViewProjection { 1.0f };
	glm::mat4 viewProjection { 1.0f };
	/// x maximum pixel radius, y strength, z world bias, w sample count.
	glm::fvec4 parameters { 160.0f, 2.0f, 0.02f, 24.0f };
	/// x/y one source texel, z y-flip, w world-space falloff radius.
	glm::fvec4 texelSize { 0.0f, 0.0f, 0.0f, 2.0f };
};

namespace {

struct Layout {
	std::shared_ptr<Lotte::Gfx::Pipeline> shader;
	std::array<Kld::SampledTextureBindingLayout, 4> sampled { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
									   Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 1, Kld::TextureBindingType::Texture2D, 1,
									   Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 2, Kld::TextureBindingType::Texture2D, 1,
									   Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 3, Kld::TextureBindingType::Texture2D, 1,
									   Kld::ShaderStage::Fragment },
	} };
	std::array<Kld::SamplerBindingLayout, 1> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Fragment },
	} };
	std::array<Kld::UniformBufferBindingLayout, 1> uniforms { {
		Kld::UniformBufferBindingLayout { 0, 160, Kld::ShaderStage::Fragment },
	} };
	Kld::VertexDescriptor vertexInput {};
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

	const EmbeddedShader& vertex = embeddedShader("grade.fullscreen");
	const EmbeddedShader& fragment = embeddedShader("ssao.frag");
	auto layout = std::make_shared<Layout>();
	layout->shader = std::make_shared<Lotte::Gfx::Pipeline>(
		std::vector<ShaderBinary> { ShaderBinary(vertex.stage, vertex.wordSpan()),
			ShaderBinary(fragment.stage, fragment.wordSpan()) },
		std::vector<Kld::AttributeDescriptor> {}, 0);
	layout->binding.sampledTextures = layout->sampled.data();
	layout->binding.sampledTextureCount = static_cast<std::uint32_t>(layout->sampled.size());
	layout->binding.samplers = layout->samplers.data();
	layout->binding.samplerCount = static_cast<std::uint32_t>(layout->samplers.size());
	layout->binding.uniformBuffers = layout->uniforms.data();
	layout->binding.uniformBufferCount = static_cast<std::uint32_t>(layout->uniforms.size());
	factory.retain(layout);
	auto descriptors = std::make_shared<std::vector<Kld::ShaderBinaryDescriptor>>(
		layout->shader->shaderDescriptors());
	factory.retain(descriptors);
	pass.pipeline_ = factory.createPipeline("LotteSsaoPass", descriptors->data(),
		static_cast<std::uint32_t>(descriptors->size()), &layout->vertexInput, &layout->binding);
	pass.sampler_ = factory.createSampler(Kld::SamplerFiltering::NEAREST,
		Kld::SamplerWrapping::CLAMP_TO_EDGE);
	pass.uniformData_ = std::make_shared<Uniforms>();
	pass.uniforms_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
		Kld::BUFFER_USAGE_UNIFORM, pass.uniformData_.get(), pass.uniformData_);
	return pass;
}

void SsaoPass::record(Kld::HandleId sceneColor, Kld::HandleId sceneDepth,
	Kld::HandleId sceneNormal, Kld::HandleId sceneAmbient,
	const glm::mat4& inverseViewProjection,
	const SsaoSettings& settings, std::uint16_t width, std::uint16_t height)
{
	static_assert(sizeof(Uniforms) == 160,
				  "SsaoPass uniforms must stay a 160-byte std140 block");
	if (!isValid() || factory_ == nullptr) {
		throw std::logic_error("SsaoPass: the pass is invalid");
	}
	uniformData_ = std::make_shared<Uniforms>();
	uniformData_->inverseViewProjection = inverseViewProjection;
	uniformData_->viewProjection = glm::inverse(inverseViewProjection);
	uniformData_->parameters = glm::fvec4(std::max(settings.radius, 0.001f),
		std::max(settings.intensity, 0.0f), std::max(settings.bias, 0.0f),
		float(std::min<std::uint32_t>(settings.sampleCount, 24u)));
	uniformData_->texelSize = glm::fvec4(width > 0 ? 1.0f / float(width) : 0.0f,
		height > 0 ? 1.0f / float(height) : 0.0f,
		conventions_.yDown() ? 0.0f : 1.0f, std::max(settings.worldRadius, 0.01f));
	uniforms_ = factory_->createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
		Kld::BUFFER_USAGE_UNIFORM, uniformData_.get(), uniformData_);
	CommandBuffer& commands = factory_->commands();
	commands.push({ Kld::Opcode::BindPipeline, { .opBindPipeline = { pipeline_.id() } } });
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
	recordFullscreenDraw(commands);
}

} // namespace Gfx
} // namespace Lotte
