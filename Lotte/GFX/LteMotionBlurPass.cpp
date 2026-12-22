#include <Lotte/GFX/LteMotionBlurPass.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace Lotte {
namespace Gfx {
namespace {

glm::fvec3 sampleBilinear(std::span<const glm::fvec3> colour, std::uint32_t width,
		std::uint32_t height, glm::fvec2 uv)
{
	const float x = std::clamp(uv.x, 0.0f, 1.0f) * float(width) - 0.5f;
	const float y = std::clamp(uv.y, 0.0f, 1.0f) * float(height) - 0.5f;
	const int x0 = std::clamp(static_cast<int>(std::floor(x)), 0, int(width) - 1);
	const int y0 = std::clamp(static_cast<int>(std::floor(y)), 0, int(height) - 1);
	const int x1 = std::min(x0 + 1, int(width) - 1);
	const int y1 = std::min(y0 + 1, int(height) - 1);
	const float fx = std::clamp(x - float(x0), 0.0f, 1.0f);
	const float fy = std::clamp(y - float(y0), 0.0f, 1.0f);
	const auto at = [&](int px, int py) {
		return colour[std::size_t(py) * width + std::size_t(px)];
	};
	return glm::mix(glm::mix(at(x0, y0), at(x1, y0), fx),
		glm::mix(at(x0, y1), at(x1, y1), fx), fy);
}

struct Layout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::SampledTextureBindingLayout, 2> textures { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 1, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
	} };
	std::array<Kld::SamplerBindingLayout, 1> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::UniformBufferBindingLayout, 1> uniforms { {
		Kld::UniformBufferBindingLayout { 0, 32, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::StorageImageBindingLayout, 1> images { {
		Kld::StorageImageBindingLayout { 0, Kld::StorageAccess::WriteOnly,
			Kld::ShaderStage::Compute, 1 },
	} };
	Kld::PipelineBindingLayout binding {};
};

struct VelocityLayout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::SampledTextureBindingLayout, 1> textures { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
	} };
	std::array<Kld::SamplerBindingLayout, 1> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::UniformBufferBindingLayout, 1> uniforms { {
		Kld::UniformBufferBindingLayout { 0, 144, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::StorageImageBindingLayout, 1> images { {
		Kld::StorageImageBindingLayout { 0, Kld::StorageAccess::WriteOnly,
			Kld::ShaderStage::Compute, 1 },
	} };
	Kld::PipelineBindingLayout binding {};
};

} // namespace

glm::fvec3 motionBlurPixel(std::span<const glm::fvec3> colour,
		std::span<const glm::fvec2> velocity, std::uint32_t width, std::uint32_t height,
		std::uint32_t x, std::uint32_t y, const MotionBlurSettings& settings)
{
	if (width == 0 || height == 0 || colour.size() < std::size_t(width) * height
		|| velocity.size() < std::size_t(width) * height)
		return glm::fvec3(0.0f);
	const std::uint32_t cx = std::min(x, width - 1u);
	const std::uint32_t cy = std::min(y, height - 1u);
	const std::size_t index = std::size_t(cy) * width + cx;
	glm::fvec2 pixelVelocity = velocity[index] * settings.scale * glm::fvec2(width, height);
	const float maxPixels = std::max(settings.maxVelocityPixels, 0.0f);
	const float length = glm::length(pixelVelocity);
	if (length > maxPixels && length > 1e-6f)
		pixelVelocity *= maxPixels / length;
	if (glm::dot(pixelVelocity, pixelVelocity) <= 1e-10f)
		return colour[index];
	const int taps = std::clamp(static_cast<int>(settings.samples), 1, 32);
	const glm::fvec2 origin = glm::fvec2(float(cx) + 0.5f, float(cy) + 0.5f)
		/ glm::fvec2(width, height);
	const glm::fvec2 delta = pixelVelocity / glm::fvec2(width, height);
	glm::fvec3 sum(0.0f);
	for (int tap = 0; tap < taps; ++tap) {
		const float t = taps > 1 ? float(tap) / float(taps - 1) : 0.5f;
		sum += sampleBilinear(colour, width, height, origin + delta * (t - 0.5f));
	}
	return sum / float(taps);
}

MotionBlurPass::MotionBlurPass() = default;
MotionBlurPass::~MotionBlurPass() = default;
MotionBlurPass::MotionBlurPass(MotionBlurPass&&) noexcept = default;
MotionBlurPass& MotionBlurPass::operator=(MotionBlurPass&&) noexcept = default;

MotionBlurPass MotionBlurPass::create(ResourceFactory& factory, std::uint16_t width,
		std::uint16_t height, const MotionBlurSettings& settings,
		ClipSpaceConventions conventions)
{
	if (width == 0 || height == 0)
		throw std::invalid_argument("MotionBlurPass: the target extent is zero");
	MotionBlurPass pass;
	pass.factory_ = &factory;
	pass.settings_ = settings;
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
	const EmbeddedShader& compute = embeddedShader("motion_blur.comp");
	layout->shader = compute.descriptor();
	factory.retain(layout);
	pass.pipeline_ = factory.createComputePipeline("LotteMotionBlur", &layout->shader,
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
	pass.uniformData_->parameters = glm::fvec4(settings.scale, settings.maxVelocityPixels,
		float(std::min<std::uint32_t>(settings.samples, 32u)),
		1.0f);
	pass.uniformData_->texelSize = glm::fvec4(1.0f / float(width), 1.0f / float(height),
		0.0f, 0.0f);
	pass.uniforms_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
		Kld::BUFFER_USAGE_UNIFORM, pass.uniformData_.get(), pass.uniformData_);
	return pass;
}

void MotionBlurPass::record(Kld::HandleId sceneColor, Kld::HandleId velocityTexture)
{
	if (!isValid() || factory_ == nullptr)
		throw std::logic_error("MotionBlurPass: the pass is invalid");
	CommandBuffer& commands = factory_->commands();
	commands.push({ Kld::Opcode::BindComputePipeline,
		{ .opBindComputePipeline = { pipeline_.id() } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 0, sceneColor, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 1, velocityTexture, Kld::TextureBindingType::Texture2D } } });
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

VelocityPass::VelocityPass() = default;
VelocityPass::~VelocityPass() = default;
VelocityPass::VelocityPass(VelocityPass&&) noexcept = default;
VelocityPass& VelocityPass::operator=(VelocityPass&&) noexcept = default;

VelocityPass VelocityPass::create(ResourceFactory& factory, std::uint16_t width,
		std::uint16_t height, ClipSpaceConventions conventions)
{
	if (width == 0 || height == 0)
		throw std::invalid_argument("VelocityPass: the target extent is zero");
	VelocityPass pass;
	pass.factory_ = &factory;
	pass.conventions_ = conventions;
	auto layout = std::make_shared<VelocityLayout>();
	layout->binding.sampledTextures = layout->textures.data();
	layout->binding.sampledTextureCount = static_cast<std::uint32_t>(layout->textures.size());
	layout->binding.samplers = layout->samplers.data();
	layout->binding.samplerCount = static_cast<std::uint32_t>(layout->samplers.size());
	layout->binding.uniformBuffers = layout->uniforms.data();
	layout->binding.uniformBufferCount = static_cast<std::uint32_t>(layout->uniforms.size());
	layout->binding.storageImages = layout->images.data();
	layout->binding.storageImageCount = static_cast<std::uint32_t>(layout->images.size());
	const EmbeddedShader& compute = embeddedShader("velocity.comp");
	layout->shader = compute.descriptor();
	factory.retain(layout);
	pass.pipeline_ = factory.createComputePipeline("LotteVelocity", &layout->shader,
		&layout->binding);
	pass.sampler_ = factory.createSampler(Kld::SamplerFiltering::NEAREST,
		Kld::SamplerWrapping::CLAMP_TO_EDGE);
	RenderTargetDescription description;
	description.width = width;
	description.height = height;
	description.colorFormat = Kld::TextureFormat::RG16F;
	description.depth = false;
	description.mipLevels = 1;
	description.sampleable = true;
	pass.velocity_ = RenderTarget::create(factory, description);
	pass.uniformData_ = std::make_shared<Uniforms>();
	pass.uniformData_->texelSize = glm::fvec4(1.0f / float(width), 1.0f / float(height),
		conventions.yDown() ? 0.0f : 1.0f, 0.0f);
	pass.uniforms_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
		Kld::BUFFER_USAGE_UNIFORM, pass.uniformData_.get(), pass.uniformData_);
	return pass;
}

void VelocityPass::record(Kld::HandleId sceneDepth, const glm::mat4& inverseViewProjection,
		const glm::mat4& previousViewProjection)
{
	if (!isValid() || factory_ == nullptr)
		throw std::logic_error("VelocityPass: the pass is invalid");
	uniformData_->inverseViewProjection = inverseViewProjection;
	uniformData_->previousViewProjection = previousViewProjection;
	uniforms_.update(0, static_cast<std::uint32_t>(sizeof(Uniforms)), uniformData_.get());
	CommandBuffer& commands = factory_->commands();
	commands.push({ Kld::Opcode::BindComputePipeline,
		{ .opBindComputePipeline = { pipeline_.id() } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 0, sceneDepth, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 0, sampler_.id() } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
		{ .opBindUniformBuffer = { 0, uniforms_.id(), 0,
			static_cast<std::uint32_t>(sizeof(Uniforms)) } } });
	velocity_.bindStorage(commands, 0, Kld::StorageAccess::WriteOnly);
	const std::uint32_t groupsX = (std::uint32_t(velocity_.width()) + 7u) / 8u;
	const std::uint32_t groupsY = (std::uint32_t(velocity_.height()) + 7u) / 8u;
	commands.push({ Kld::Opcode::DispatchCompute,
		{ .opDispatchCompute = { std::max(groupsX, 1u), std::max(groupsY, 1u), 1u } } });
	recordImageBarrier(commands, velocity_.colorImage().id(),
		Kld::ResourceState::ShaderWrite, Kld::ResourceState::ShaderRead,
		Kld::PIPELINE_STAGE_COMPUTE_SHADER,
		Kld::PIPELINE_STAGE_COMPUTE_SHADER | Kld::PIPELINE_STAGE_FRAGMENT_SHADER,
		Kld::ACCESS_SHADER_WRITE, Kld::ACCESS_SHADER_READ);
}

} // namespace Gfx
} // namespace Lotte
