#include <Lotte/GFX/LteScreenSpaceDisplacement.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <algorithm>
#include <array>
#include <stdexcept>
#include <utility>

namespace Lotte {
namespace Gfx {

struct ScreenSpaceDisplacementPass::Uniforms {
	glm::mat4 inverseViewProjection { 1.0f };
	glm::mat4 viewProjection { 1.0f };
	/// x scale, y steps, z maxScreenPixels, w creviceOcclusion.
	glm::fvec4 parameters { 0.015f, 16.0f, 8.0f, 0.18f };
	/// x 1/W, y 1/H, z yUpFlag (1 GL, 0 VK), w edgeFade.
	glm::fvec4 texelSize { 0.0f, 0.0f, 1.0f, 0.04f };
	/// x fadeStart, y fadeEnd, z heightMode (0 luma, 1 height tex, 2 surfaceData), w silhouetteProtrusion.
	glm::fvec4 fadeAndFlags { 12.0f, 35.0f, 0.0f, 1.0f };
	/// x silhouetteThreshold, y width, z height, w reserved.
	glm::fvec4 silhouetteParams { 0.08f, 1.0f, 1.0f, 0.0f };
};

namespace {

struct SsdLayout {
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
		Kld::UniformBufferBindingLayout { 0, 192, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::StorageImageBindingLayout, 4> images { {
		Kld::StorageImageBindingLayout { 0, Kld::StorageAccess::WriteOnly,
			Kld::ShaderStage::Compute, 1 },
		Kld::StorageImageBindingLayout { 1, Kld::StorageAccess::WriteOnly,
			Kld::ShaderStage::Compute, 1 },
		Kld::StorageImageBindingLayout { 2, Kld::StorageAccess::WriteOnly,
			Kld::ShaderStage::Compute, 1 },
		Kld::StorageImageBindingLayout { 3, Kld::StorageAccess::WriteOnly,
			Kld::ShaderStage::Compute, 1 },
	} };
	Kld::PipelineBindingLayout binding {};
};

} // namespace

ScreenSpaceDisplacementPass::ScreenSpaceDisplacementPass() = default;
ScreenSpaceDisplacementPass::~ScreenSpaceDisplacementPass() = default;
ScreenSpaceDisplacementPass::ScreenSpaceDisplacementPass(ScreenSpaceDisplacementPass&&) noexcept = default;
ScreenSpaceDisplacementPass& ScreenSpaceDisplacementPass::operator=(ScreenSpaceDisplacementPass&&) noexcept = default;

ScreenSpaceDisplacementPass ScreenSpaceDisplacementPass::create(ResourceFactory& factory,
	std::uint16_t width, std::uint16_t height, ClipSpaceConventions conventions)
{
	static_assert(sizeof(Uniforms) == 192,
		"ScreenSpaceDisplacementPass uniforms must stay a 192-byte std140 block");
	if (width == 0 || height == 0) {
		throw std::invalid_argument("ScreenSpaceDisplacementPass: zero target extent");
	}
	ScreenSpaceDisplacementPass pass;
	pass.factory_ = &factory;
	pass.width_ = width;
	pass.height_ = height;
	pass.conventions_ = conventions;

	const EmbeddedShader& compute = embeddedShader("ssd.comp");
	auto layout = std::make_shared<SsdLayout>();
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
	pass.pipeline_ = factory.createComputePipeline("LotteScreenSpaceDisplacement",
		&layout->shader, &layout->binding);
	pass.sampler_ = factory.createSampler(Kld::SamplerFiltering::NEAREST,
		Kld::SamplerWrapping::CLAMP_TO_EDGE);

	RenderTargetDescription colorDesc;
	colorDesc.width = width;
	colorDesc.height = height;
	colorDesc.colorFormat = Kld::TextureFormat::RGBA16F;
	colorDesc.depth = false;
	colorDesc.sampleable = true;
	colorDesc.storage = true;
	pass.colorTarget_ = RenderTarget::create(factory, colorDesc);
	pass.normalTarget_ = RenderTarget::create(factory, colorDesc);
	pass.ambientTarget_ = RenderTarget::create(factory, colorDesc);

	StorageTargetDescription depthDesc;
	depthDesc.width = width;
	depthDesc.height = height;
	depthDesc.format = Kld::TextureFormat::R32F;
	depthDesc.mipLevels = 1;
	pass.depthTarget_ = StorageTarget::create(factory, depthDesc);

	pass.fallbackHeight_.emplace(factory.createTexture2D(Kld::TextureFormat::RGBA8U, 1, 1,
		&pass.fallbackHeightTexel_));
	pass.uniformData_ = std::make_shared<Uniforms>();
	pass.uniforms_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
		Kld::BUFFER_USAGE_UNIFORM, pass.uniformData_.get(), pass.uniformData_);
	return pass;
}

void ScreenSpaceDisplacementPass::record(Kld::HandleId sceneColor, Kld::HandleId sceneDepth,
	Kld::HandleId sceneNormal, Kld::HandleId sceneAmbient,
	const glm::mat4& inverseViewProjection, const ScreenSpaceDisplacementSettings& settings,
	Kld::HandleId heightMap, bool heightIsSurfaceData)
{
	if (!isValid() || factory_ == nullptr) {
		throw std::logic_error("ScreenSpaceDisplacementPass: the pass is invalid");
	}
	const bool hasHeightMap = heightMap != 0u;
	const Kld::HandleId boundHeight = hasHeightMap ? heightMap : fallbackHeight_->id();

	uniformData_ = std::make_shared<Uniforms>();
	uniformData_->inverseViewProjection = inverseViewProjection;
	uniformData_->viewProjection = glm::inverse(inverseViewProjection);
	uniformData_->parameters = glm::fvec4(
		std::max(settings.scale, 0.0f),
		float(std::clamp<std::uint32_t>(settings.steps, 4u, 32u)),
		std::max(settings.maxScreenPixels, 1.0f),
		std::clamp(settings.creviceOcclusion, 0.0f, 1.0f));
	uniformData_->texelSize = glm::fvec4(
		1.0f / float(width_),
		1.0f / float(height_),
		conventions_.yDown() ? 0.0f : 1.0f,
		std::max(settings.edgeFade, 0.0f));
	uniformData_->fadeAndFlags = glm::fvec4(
		std::max(settings.fadeStart, 0.0f),
		std::max(settings.fadeEnd, 0.0f),
		hasHeightMap ? (heightIsSurfaceData ? 2.0f : 1.0f) : 0.0f,
		settings.silhouetteProtrusion ? 1.0f : 0.0f);
	uniformData_->silhouetteParams = glm::fvec4(
		std::max(settings.silhouetteThreshold, 0.01f),
		float(width_),
		float(height_),
		0.0f);

	factory_->retain(uniformData_);
	CommandBuffer& commands = factory_->commands();
	commands.push({ Kld::Opcode::UpdateBufferObject,
		{ .opUpdateBufferObject = { uniforms_.id(), 0u,
			static_cast<std::uint32_t>(sizeof(Uniforms)), uniformData_.get() } } });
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
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 4, boundHeight, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindSampler,
		{ .opBindSampler = { 0, sampler_.id() } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
		{ .opBindUniformBuffer = { 0, uniforms_.id(), 0,
			static_cast<std::uint32_t>(sizeof(Uniforms)) } } });
	recordBindStorageImage(commands, colorTarget_.colorImage().id(), 0,
		Kld::StorageAccess::WriteOnly);
	recordBindStorageImage(commands, depthTarget_.imageHandle(), 1,
		Kld::StorageAccess::WriteOnly);
	recordBindStorageImage(commands, normalTarget_.colorImage().id(), 2,
		Kld::StorageAccess::WriteOnly);
	recordBindStorageImage(commands, ambientTarget_.colorImage().id(), 3,
		Kld::StorageAccess::WriteOnly);

	const std::uint32_t groupsX = (std::uint32_t(width_) + 7u) / 8u;
	const std::uint32_t groupsY = (std::uint32_t(height_) + 7u) / 8u;
	commands.push({ Kld::Opcode::DispatchCompute,
		{ .opDispatchCompute = { std::max(groupsX, 1u), std::max(groupsY, 1u), 1u } } });

	const std::array<Kld::HandleId, 4> outputs {
		colorTarget_.colorImage().id(),
		depthTarget_.imageHandle(),
		normalTarget_.colorImage().id(),
		ambientTarget_.colorImage().id(),
	};
	for (const Kld::HandleId image : outputs) {
		recordImageBarrier(commands, image, Kld::ResourceState::ShaderWrite,
			Kld::ResourceState::ShaderRead, Kld::PIPELINE_STAGE_COMPUTE_SHADER,
			Kld::PIPELINE_STAGE_COMPUTE_SHADER | Kld::PIPELINE_STAGE_FRAGMENT_SHADER,
			Kld::ACCESS_SHADER_WRITE, Kld::ACCESS_SHADER_READ);
	}
}

} // namespace Gfx
} // namespace Lotte
