#include <Lotte/GFX/LteDofPass.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace Lotte {
namespace Gfx {
namespace {

glm::fvec3 sampleClamped(std::span<const glm::fvec3> colour, std::uint32_t width,
		std::uint32_t height, int x, int y)
{
	const int cx = std::clamp(x, 0, static_cast<int>(width) - 1);
	const int cy = std::clamp(y, 0, static_cast<int>(height) - 1);
	return colour[std::size_t(cy) * width + std::size_t(cx)];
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
		Kld::UniformBufferBindingLayout { 0, 48, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::StorageImageBindingLayout, 1> images { {
		Kld::StorageImageBindingLayout { 0, Kld::StorageAccess::WriteOnly,
			Kld::ShaderStage::Compute, 1 },
	} };
	Kld::PipelineBindingLayout binding {};
};

} // namespace

glm::fvec3 dofPixel(std::span<const glm::fvec3> colour, std::span<const float> depth,
		std::uint32_t width, std::uint32_t height, std::uint32_t x, std::uint32_t y,
		const DofSettings& settings)
{
	if (width == 0 || height == 0 || colour.size() < std::size_t(width) * height
		|| depth.size() < std::size_t(width) * height)
		return glm::fvec3(0.0f);
	const std::uint32_t cx = std::min(x, width - 1u);
	const std::uint32_t cy = std::min(y, height - 1u);
	const std::size_t centreIndex = std::size_t(cy) * width + cx;
	const float radius = circleOfConfusion(depth[centreIndex], settings);
	const glm::fvec3 centre = colour[centreIndex];
	if (radius <= 1e-3f)
		return centre;
	const int taps = std::clamp(static_cast<int>(settings.maxSamples), 1, 32);
	constexpr float goldenAngle = 2.39996323f;
	glm::fvec3 sum = centre;
	for (int tap = 0; tap < taps; ++tap) {
		const float distance = radius * std::sqrt((float(tap) + 0.5f) / float(taps));
		const float angle = float(tap) * goldenAngle;
		const int sx = static_cast<int>(std::lround(float(cx) + std::cos(angle) * distance));
		const int sy = static_cast<int>(std::lround(float(cy) + std::sin(angle) * distance));
		sum += sampleClamped(colour, width, height, sx, sy);
	}
	return sum / float(taps + 1);
}

DofPass::DofPass() = default;
DofPass::~DofPass() = default;
DofPass::DofPass(DofPass&&) noexcept = default;
DofPass& DofPass::operator=(DofPass&&) noexcept = default;

DofPass DofPass::create(ResourceFactory& factory, std::uint16_t width, std::uint16_t height,
		const DofSettings& settings, ClipSpaceConventions conventions)
{
	if (width == 0 || height == 0)
		throw std::invalid_argument("DofPass: the target extent is zero");
	DofPass pass;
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
	const EmbeddedShader& compute = embeddedShader("dof.comp");
	layout->shader = compute.descriptor();
	factory.retain(layout);
	pass.pipeline_ = factory.createComputePipeline("LotteDof", &layout->shader,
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
	pass.uniformData_->lens = glm::fvec4(settings.focusDistance, settings.aperture,
		settings.focalLength, settings.maxCircleOfConfusion);
	pass.uniformData_->texelSize = glm::fvec4(1.0f / float(width), 1.0f / float(height),
		1.0f, float(settings.maxSamples));
	pass.uniforms_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
		Kld::BUFFER_USAGE_UNIFORM, pass.uniformData_.get(), pass.uniformData_);
	return pass;
}

void DofPass::record(Kld::HandleId sceneColor, Kld::HandleId sceneDepth)
{
	if (!isValid() || factory_ == nullptr)
		throw std::logic_error("DofPass: the pass is invalid");
	CommandBuffer& commands = factory_->commands();
	commands.push({ Kld::Opcode::BindComputePipeline,
		{ .opBindComputePipeline = { pipeline_.id() } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 0, sceneColor, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 1, sceneDepth, Kld::TextureBindingType::Texture2D } } });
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
