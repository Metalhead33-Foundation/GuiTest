#include <Lotte/GFX/LteTransmission.hpp>
/**
 * @file LteTransmission.cpp
 * @brief Implements the bounded screen-space transmission/refraction pass.
 */
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LtePipeline.hpp>
#include <algorithm>
#include <array>
#include <memory>
#include <stdexcept>
#include <vector>

namespace Lotte {
namespace Gfx {

namespace {

void recordFullscreenDraw(CommandBuffer& commands)
{
	commands.push({ Kld::Opcode::DrawTriangles, { .opDrawTriangles = { 0, 3 } } });
}

}

namespace {

struct Layout {
	std::shared_ptr<Lotte::Gfx::Pipeline> shader;
	std::array<Kld::SampledTextureBindingLayout, 7> sampled { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 1, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 2, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 3, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 4, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 5, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 6, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Fragment },
	} };
	std::array<Kld::SamplerBindingLayout, 1> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Fragment },
	} };
	std::array<Kld::UniformBufferBindingLayout, 1> uniforms { {
		Kld::UniformBufferBindingLayout { 0, 176, Kld::ShaderStage::Fragment },
	} };
	Kld::VertexDescriptor vertexInput {};
	Kld::PipelineBindingLayout binding {};
};

}

TransmissionPass::TransmissionPass() = default;
TransmissionPass::~TransmissionPass() = default;
TransmissionPass::TransmissionPass(TransmissionPass&&) noexcept = default;
TransmissionPass& TransmissionPass::operator=(TransmissionPass&&) noexcept = default;

TransmissionPass TransmissionPass::create(ResourceFactory& factory,
										  ClipSpaceConventions conventions)
{
	TransmissionPass pass;
	pass.factory_ = &factory;
	pass.conventions_ = conventions;
	const EmbeddedShader& vertex = embeddedShader("grade.fullscreen");
	const EmbeddedShader& fragment = embeddedShader("transmission.resolve");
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
	pass.pipeline_ = factory.createPipeline("LotteTransmissionPass", descriptors->data(),
		static_cast<std::uint32_t>(descriptors->size()), &layout->vertexInput, &layout->binding);
	pass.sampler_ = factory.createSampler(Kld::SamplerFiltering::NEAREST,
										  Kld::SamplerWrapping::CLAMP_TO_EDGE);
	pass.uniformData_ = std::make_shared<Uniforms>();
	pass.uniforms_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
										  Kld::BUFFER_USAGE_UNIFORM, pass.uniformData_.get(),
										  pass.uniformData_);
	return pass;
}

void TransmissionPass::record(Kld::HandleId opaqueColor, Kld::HandleId opaqueDepth,
							  Kld::HandleId surfaceColor, Kld::HandleId surfaceDepth,
							  Kld::HandleId surfaceNormal, Kld::HandleId transmissionData,
							  Kld::HandleId volumeData, const glm::mat4& inverseViewProjection,
							  const glm::vec3& cameraPosition, const TransmissionSettings& settings,
							  std::uint16_t width, std::uint16_t height)
{
	if (!isValid() || factory_ == nullptr)
		throw std::logic_error("TransmissionPass: the pass is invalid");
	uniformData_ = std::make_shared<Uniforms>();
	uniformData_->inverseViewProjection = inverseViewProjection;
	uniformData_->viewProjection = glm::inverse(inverseViewProjection);
	uniformData_->cameraPosition = glm::fvec4(cameraPosition, 0.0f);
	uniformData_->parameters = glm::fvec4(std::max(settings.stepLength, 1e-4f),
		std::max(settings.hitTolerance, 0.0f), std::max(settings.thicknessScale, 0.0f),
		float(std::clamp<std::uint32_t>(settings.maxSteps, 1u, 64u)));
	uniformData_->texelSize = glm::fvec4(width > 0 ? 1.0f / float(width) : 0.0f,
		height > 0 ? 1.0f / float(height) : 0.0f,
		conventions_.yDown() ? 0.0f : 1.0f, 0.0f);
	uniforms_ = factory_->createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
		Kld::BUFFER_USAGE_UNIFORM, uniformData_.get(), uniformData_);
	CommandBuffer& commands = factory_->commands();
	commands.push({ Kld::Opcode::BindPipeline, { .opBindPipeline = { pipeline_.id() } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 0, opaqueColor, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 1, opaqueDepth, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 2, surfaceColor, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 3, surfaceDepth, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 4, surfaceNormal, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 5, transmissionData, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 6, volumeData, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 0, sampler_.id() } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
		{ .opBindUniformBuffer = { 0, uniforms_.id(), 0,
								   static_cast<std::uint32_t>(sizeof(Uniforms)) } } });
	recordFullscreenDraw(commands);
}

}
}
