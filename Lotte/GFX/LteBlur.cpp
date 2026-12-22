#include <Lotte/GFX/LteBlur.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/LteKld.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <stdexcept>

namespace Lotte {
namespace Gfx {
namespace {

int tapRadiusOf(const BlurSettings& settings) noexcept
{
	return std::clamp(static_cast<int>(std::lround(settings.radius)), 0, 15);
}

float effectiveSigma(const BlurSettings& settings) noexcept
{
	if (settings.sigma > 0.0f)
		return settings.sigma;
	return std::max(settings.radius * 0.5f, 0.5f);
}

float weightOf(const BlurSettings& settings, int offset) noexcept
{
	if (settings.kind == BlurKind::Box)
		return 1.0f;
	const float sigma = effectiveSigma(settings);
	return std::exp(-static_cast<float>(offset * offset) / (2.0f * sigma * sigma));
}

std::vector<glm::fvec3> separablePass(std::span<const glm::fvec3> source, std::uint32_t width,
									  std::uint32_t height, const BlurSettings& settings,
									  bool vertical)
{
	std::vector<glm::fvec3> result(source.size(), glm::fvec3(0.0f));
	const int radius = tapRadiusOf(settings);
	if (radius <= 0 || width == 0 || height == 0)
		return result;
	float weightSum = 0.0f;
	for (int offset = -radius; offset <= radius; ++offset)
		weightSum += weightOf(settings, offset);
	if (weightSum <= 0.0f)
		return result;
	for (std::uint32_t y = 0; y < height; ++y) {
		for (std::uint32_t x = 0; x < width; ++x) {
			glm::fvec3 sum(0.0f);
			for (int offset = -radius; offset <= radius; ++offset) {
				const int sx = vertical ? static_cast<int>(x)
					: std::clamp(static_cast<int>(x) + offset, 0, static_cast<int>(width) - 1);
				const int sy = vertical ? std::clamp(static_cast<int>(y) + offset, 0,
					static_cast<int>(height) - 1)
					: static_cast<int>(y);
				sum += source[static_cast<std::size_t>(sy) * width + static_cast<std::size_t>(sx)]
					* weightOf(settings, offset);
			}
			result[static_cast<std::size_t>(y) * width + x] = sum / weightSum;
		}
	}
	return result;
}

} // namespace

float effectiveBlurSigma(const BlurSettings& settings) noexcept
{
	return effectiveSigma(settings);
}

std::vector<glm::fvec3> blurImage(std::span<const glm::fvec3> source, std::uint32_t width,
								  std::uint32_t height, const BlurSettings& settings)
{
	if (width == 0 || height == 0 || source.size() < static_cast<std::size_t>(width) * height)
		return {};
	const std::vector<glm::fvec3> horizontal = separablePass(source, width, height, settings,
															  false);
	return separablePass(horizontal, width, height, settings, true);
}

BlurPass::BlurPass() = default;
BlurPass::~BlurPass() = default;
BlurPass::BlurPass(BlurPass&&) noexcept = default;
BlurPass& BlurPass::operator=(BlurPass&&) noexcept = default;

BlurPass BlurPass::create(ResourceFactory& factory, std::uint16_t width, std::uint16_t height,
						  const BlurSettings& settings, ClipSpaceConventions conventions)
{
	if (width == 0 || height == 0)
		throw std::invalid_argument("BlurPass: the target extent is zero");
	BlurPass pass;
	pass.factory_ = &factory;
	pass.settings_ = settings;
	pass.conventions_ = conventions;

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
			Kld::UniformBufferBindingLayout { 0, 32, Kld::ShaderStage::Compute },
		} };
		std::array<Kld::StorageImageBindingLayout, 1> images { {
			Kld::StorageImageBindingLayout { 0, Kld::StorageAccess::WriteOnly,
				Kld::ShaderStage::Compute, 1 },
		} };
		Kld::PipelineBindingLayout binding {};
	};
	auto layout = std::make_shared<Layout>();
	layout->binding.sampledTextures = layout->textures.data();
	layout->binding.sampledTextureCount = 1;
	layout->binding.samplers = layout->samplers.data();
	layout->binding.samplerCount = 1;
	layout->binding.uniformBuffers = layout->uniforms.data();
	layout->binding.uniformBufferCount = 1;
	layout->binding.storageImages = layout->images.data();
	layout->binding.storageImageCount = 1;
	const EmbeddedShader& compute = embeddedShader("blur.comp");
	layout->shader = compute.descriptor();
	factory.retain(layout);
	pass.pipeline_ = factory.createComputePipeline("LotteBlur", &layout->shader,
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

	pass.horizontalData_ = std::make_shared<Uniforms>();
	pass.horizontalData_->texelSize = glm::fvec2(1.0f / float(width), 1.0f / float(height));
	pass.horizontalData_->radius = settings.radius;
	pass.horizontalData_->sigma = effectiveSigma(settings);
	pass.horizontalData_->kind = settings.kind == BlurKind::Gaussian ? 1.0f : 0.0f;
	pass.horizontalData_->direction = 0.0f;
	pass.horizontalData_->flipV = 1.0f;
	pass.verticalData_ = std::make_shared<Uniforms>(*pass.horizontalData_);
	pass.verticalData_->direction = 1.0f;
	pass.horizontalUniforms_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
		Kld::BUFFER_USAGE_UNIFORM, pass.horizontalData_.get(), pass.horizontalData_);
	pass.verticalUniforms_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
		Kld::BUFFER_USAGE_UNIFORM, pass.verticalData_.get(), pass.verticalData_);
	return pass;
}

void BlurPass::record(Kld::HandleId source)
{
	if (!isValid() || factory_ == nullptr)
		throw std::logic_error("BlurPass: the pass is invalid");
	auto recordOne = [&](const RenderTarget& target, Kld::HandleId input, const Buffer& uniforms) {
		CommandBuffer& commands = factory_->commands();
		commands.push({ Kld::Opcode::BindComputePipeline,
			{ .opBindComputePipeline = { pipeline_.id() } } });
		commands.push({ Kld::Opcode::BindTexture,
			{ .opBindTexture = { 0, input, Kld::TextureBindingType::Texture2D } } });
		commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 0, sampler_.id() } } });
		commands.push({ Kld::Opcode::BindUniformBuffer,
			{ .opBindUniformBuffer = { 0, uniforms.id(), 0,
				static_cast<std::uint32_t>(sizeof(Uniforms)) } } });
		target.bindStorage(commands, 0, Kld::StorageAccess::WriteOnly);
		const std::uint32_t groupsX = (std::uint32_t(target.width()) + 7u) / 8u;
		const std::uint32_t groupsY = (std::uint32_t(target.height()) + 7u) / 8u;
		commands.push({ Kld::Opcode::DispatchCompute,
			{ .opDispatchCompute = { std::max(groupsX, 1u), std::max(groupsY, 1u), 1u } } });
		recordImageBarrier(commands, target.colorImage().id(),
			Kld::ResourceState::ShaderWrite, Kld::ResourceState::ShaderRead,
			Kld::PIPELINE_STAGE_COMPUTE_SHADER,
			Kld::PIPELINE_STAGE_COMPUTE_SHADER | Kld::PIPELINE_STAGE_FRAGMENT_SHADER,
			Kld::ACCESS_SHADER_WRITE, Kld::ACCESS_SHADER_READ);
	};
	recordOne(targets_.write(), source, horizontalUniforms_);
	targets_.swap();
	recordOne(targets_.write(), targets_.read().colorImage().id(), verticalUniforms_);
	targets_.swap();
}

} // namespace Gfx
} // namespace Lotte
