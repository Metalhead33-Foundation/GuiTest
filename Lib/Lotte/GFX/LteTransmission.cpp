#include <Lotte/GFX/LteTransmission.hpp>
/**
 * @file LteTransmission.cpp
 * @brief Implements the bounded screen-space transmission/refraction pass.
 */
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LtePipeline.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <algorithm>
#include <array>
#include <memory>
#include <stdexcept>
#include <vector>

namespace Lotte {
namespace Gfx {

namespace {

}

namespace {

struct Layout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::SampledTextureBindingLayout, 8> sampled { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 1, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 2, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 3, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 4, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 5, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 6, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 7, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::SamplerBindingLayout, 1> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::UniformBufferBindingLayout, 1> uniforms { {
		Kld::UniformBufferBindingLayout { 0, 192, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::StorageImageBindingLayout, 1> images { {
		Kld::StorageImageBindingLayout { 0, Kld::StorageAccess::WriteOnly,
			Kld::ShaderStage::Compute, 1 },
	} };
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
	const EmbeddedShader& compute = embeddedShader("transmission.resolve");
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
	pass.pipeline_ = factory.createComputePipeline("LotteTransmissionPass", &layout->shader,
		&layout->binding);
	pass.sampler_ = factory.createSampler(Kld::SamplerFiltering::NEAREST,
										  Kld::SamplerWrapping::CLAMP_TO_EDGE);
	pass.uniformData_ = std::make_shared<Uniforms>();
	pass.uniforms_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
										  Kld::BUFFER_USAGE_UNIFORM, pass.uniformData_.get(),
										  pass.uniformData_);
	// The "no Hi-Z chain" fallback: slot 7 is bound to a 1x1 texture and `hierarchyInfo.y` is 0,
	// so the shader takes the bounded step march.
	pass.hierarchyFallback_ = factory.createTexture2D(Kld::TextureFormat::R32F, 1, 1,
		pass.hierarchyFallbackTexel_.data());
	return pass;
}

void TransmissionPass::record(Kld::HandleId opaqueColor, Kld::HandleId opaqueDepth,
							  Kld::HandleId surfaceColor, Kld::HandleId surfaceDepth,
							  Kld::HandleId surfaceNormal, Kld::HandleId transmissionData,
							  Kld::HandleId volumeData, const glm::mat4& inverseViewProjection,
							  const glm::vec3& cameraPosition, const TransmissionSettings& settings,
							  std::uint16_t width, std::uint16_t height, Kld::HandleId destination,
							  Kld::HandleId hierarchy, std::uint32_t hierarchyLevels)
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
	// The Hi-Z chain is opt-in per record call: no handle (or no levels) keeps the bounded march.
	uniformData_->hierarchyInfo = glm::fvec4(float(hierarchyLevels),
		hierarchy != 0u && hierarchyLevels > 0u ? 1.0f : 0.0f, 0.0f, 0.0f);
	factory_->retain(uniformData_);
	CommandBuffer& commands = factory_->commands();
	commands.push({ Kld::Opcode::UpdateBufferObject,
		{ .opUpdateBufferObject = { uniforms_.id(), 0u,
									static_cast<std::uint32_t>(sizeof(Uniforms)),
									uniformData_.get() } } });
	commands.push({ Kld::Opcode::BindComputePipeline,
		{ .opBindComputePipeline = { pipeline_.id() } } });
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
	const Kld::HandleId hierarchyTexture = hierarchy != 0u && hierarchyLevels > 0u
		? hierarchy : hierarchyFallback_->id();
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 7, hierarchyTexture, Kld::TextureBindingType::Texture2D } } });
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

}
}
