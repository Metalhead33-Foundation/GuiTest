#include <Lotte/GFX/LteDofPass.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <algorithm>
#include <array>
#include <cmath>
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

glm::fvec3 sampleClamped(std::span<const glm::fvec3> colour, std::uint32_t width,
		std::uint32_t height, int x, int y)
{
	const int cx = std::clamp(x, 0, static_cast<int>(width) - 1);
	const int cy = std::clamp(y, 0, static_cast<int>(height) - 1);
	return colour[std::size_t(cy) * width + std::size_t(cx)];
}

struct Layout {
	std::array<Kld::SampledTextureBindingLayout, 2> textures { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Fragment },
		Kld::SampledTextureBindingLayout { 1, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Fragment },
	} };
	std::array<Kld::SamplerBindingLayout, 1> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Fragment },
	} };
	std::array<Kld::UniformBufferBindingLayout, 1> uniforms { {
		Kld::UniformBufferBindingLayout { 0, 48, Kld::ShaderStage::Fragment },
	} };
	Kld::PipelineBindingLayout binding {};
	std::array<Kld::ShaderBinaryDescriptor, 2> binaries {};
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
	const EmbeddedShader& vertex = embeddedShader("grade.fullscreen");
	const EmbeddedShader& fragment = embeddedShader("dof.frag");
	layout->binaries[0] = Kld::ShaderBinaryDescriptor { vertex.stage, vertex.words, vertex.wordCount };
	layout->binaries[1] = Kld::ShaderBinaryDescriptor { fragment.stage, fragment.words,
		fragment.wordCount };
	factory.retain(layout);
	pass.pipeline_ = factory.createPipeline("LotteDof", layout->binaries.data(), 2, nullptr,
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
		conventions.yDown() ? 1.0f : 0.0f, float(settings.maxSamples));
	pass.uniforms_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
		Kld::BUFFER_USAGE_UNIFORM, pass.uniformData_.get(), pass.uniformData_);
	return pass;
}

void DofPass::record(Kld::HandleId sceneColor, Kld::HandleId sceneDepth)
{
	if (!isValid() || factory_ == nullptr)
		throw std::logic_error("DofPass: the pass is invalid");
	CommandBuffer& commands = factory_->commands();
	RenderPassScope scope = result_.beginPass(commands);
	setTargetViewport(commands, result_, conventions_);
	commands.push({ Kld::Opcode::BindPipeline, { .opBindPipeline = { pipeline_.id() } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 0, sceneColor, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 1, sceneDepth, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 0, sampler_.id() } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
		{ .opBindUniformBuffer = { 0, uniforms_.id(), 0,
			static_cast<std::uint32_t>(sizeof(Uniforms)) } } });
	commands.push({ Kld::Opcode::DrawTriangles, { .opDrawTriangles = { 0, 3 } } });
}

} // namespace Gfx
} // namespace Lotte
