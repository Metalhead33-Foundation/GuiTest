#include <Lotte/GFX/LteGodRays.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <algorithm>
#include <array>
#include <stdexcept>

namespace Lotte {
namespace Gfx {
namespace {

struct Layout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::SampledTextureBindingLayout, 1> textures { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
	} };
	std::array<Kld::SamplerBindingLayout, 1> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::UniformBufferBindingLayout, 1> uniforms { {
		Kld::UniformBufferBindingLayout { 0, 64, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::StorageImageBindingLayout, 1> images { {
		Kld::StorageImageBindingLayout { 0, Kld::StorageAccess::WriteOnly,
			Kld::ShaderStage::Compute, 1 },
	} };
	Kld::PipelineBindingLayout binding {};
};

void writeSettings(GodRaysPass::Uniforms& uniform, const GodRaySettings& settings,
		std::uint16_t width, std::uint16_t height, const ClipSpaceConventions& conventions)
{
	// Keep the scene copy in native render-target row order (`texelSize.w = 1.0f`) so
	// `ColorGradingPass` performs the single y-down -> bottom-up flip; map the NDC-up light
	// coordinate into the scene target's texture V direction to match.
	const float lightV = conventions.yDown() ? (1.0f - settings.lightUv.y) : settings.lightUv.y;
	uniform.shaft = glm::fvec4(settings.lightUv.x, lightV,
		float(std::clamp(settings.samples, 1u, 64u)), settings.density);
	uniform.decayWeight = glm::fvec4(settings.decay, settings.weight, settings.intensity,
		settings.threshold);
	uniform.texelSize = glm::fvec4(1.0f / float(std::max<int>(width, 1)),
		1.0f / float(std::max<int>(height, 1)),
		float(width) / float(std::max<int>(height, 1)),
		1.0f);
	uniform.tint = glm::fvec4(settings.lightColour, settings.lightRadius);
}

} // namespace

GodRaysPass::GodRaysPass() = default;
GodRaysPass::~GodRaysPass() = default;
GodRaysPass::GodRaysPass(GodRaysPass&&) noexcept = default;
GodRaysPass& GodRaysPass::operator=(GodRaysPass&&) noexcept = default;

GodRaysPass GodRaysPass::create(ResourceFactory& factory, std::uint16_t width,
		std::uint16_t height, const GodRaySettings& settings, ClipSpaceConventions conventions)
{
	if (width == 0 || height == 0) {
		throw std::invalid_argument("GodRaysPass: the target extent is zero");
	}
	GodRaysPass pass;
	pass.factory_ = &factory;
	pass.settings_ = settings;
	pass.conventions_ = conventions;
	pass.sampleCount_ = std::clamp(settings.samples, 1u, 64u);
	auto layout = std::make_shared<Layout>();
	layout->binding.sampledTextures = layout->textures.data();
	layout->binding.sampledTextureCount = static_cast<std::uint32_t>(layout->textures.size());
	layout->binding.samplers = layout->samplers.data();
	layout->binding.samplerCount = static_cast<std::uint32_t>(layout->samplers.size());
	layout->binding.uniformBuffers = layout->uniforms.data();
	layout->binding.uniformBufferCount = static_cast<std::uint32_t>(layout->uniforms.size());
	layout->binding.storageImages = layout->images.data();
	layout->binding.storageImageCount = static_cast<std::uint32_t>(layout->images.size());
	layout->shader = embeddedShader("god_rays.comp").descriptor();
	factory.retain(layout);
	pass.pipeline_ = factory.createComputePipeline("LotteGodRays", &layout->shader,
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
	pass.result_ = RenderTarget::create(factory, description);
	pass.uniformData_ = std::make_shared<Uniforms>();
	writeSettings(*pass.uniformData_, settings, width, height, conventions);
	pass.uniforms_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
		Kld::BUFFER_USAGE_UNIFORM, pass.uniformData_.get(), pass.uniformData_);
	return pass;
}

void GodRaysPass::setSettings(const GodRaySettings& settings)
{
	if (!isValid() || factory_ == nullptr) {
		throw std::logic_error("GodRaysPass: the pass is invalid");
	}
	settings_ = settings;
	sampleCount_ = std::clamp(settings.samples, 1u, 64u);
	writeSettings(*uniformData_, settings_, result_.width(), result_.height(), conventions_);
	uniforms_.update(0, static_cast<std::uint32_t>(sizeof(Uniforms)), uniformData_.get());
}

void GodRaysPass::record(Kld::HandleId sceneColor)
{
	if (!isValid() || factory_ == nullptr) {
		throw std::logic_error("GodRaysPass: the pass is invalid");
	}
	if (sceneColor == 0) {
		return;
	}
	CommandBuffer& commands = factory_->commands();
	commands.push({ Kld::Opcode::BindComputePipeline,
		{ .opBindComputePipeline = { pipeline_.id() } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 0, sceneColor, Kld::TextureBindingType::Texture2D } } });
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
