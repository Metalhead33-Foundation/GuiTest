#include <Lotte/GFX/LteBokehDof.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Elvavena/Util/Math/ElvInterpolation.hpp>
#include <Elvavena/Util/Math/ElvLuminance.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <stdexcept>
#include <utility>

namespace Lotte {
namespace Gfx {
namespace {

constexpr float kGoldenAngle = 2.39996323f;
constexpr float kPi = 3.14159265358979323846f;

float polygonScale(float angle, float rotation, std::uint32_t lines) noexcept
{
	const float period = kPi / float(lines);
	float local = angle - rotation;
	local -= period * std::floor(local / period);
	return std::cos(kPi / (2.0f * float(lines)))
		/ std::max(std::cos(local - period * 0.5f), 1e-3f);
}

float luminanceOf(const glm::fvec3& colour) noexcept
{
	return std::max(Elv::Util::rec709Luminance(glm::max(colour, glm::fvec3(0.0f))), 0.0f);
}

} // namespace

std::vector<glm::fvec2> bokehKernelOffsets(const BokehSettings& settings)
{
	const std::uint32_t samples = std::min<std::uint32_t>(settings.maxSamples, 64u);
	std::vector<glm::fvec2> offsets;
	if (samples == 0) {
		return offsets;
	}
	offsets.reserve(samples);
	const float rotation = glm::radians(settings.rotationDegrees);
	if (settings.shape == BokehShape::Circle) {
		const std::uint32_t pairs = std::max(samples / 2, 1u);
		for (std::uint32_t pair = 0; pair < pairs && offsets.size() + 2 <= samples; ++pair) {
			const float angle = rotation + float(pair) * kGoldenAngle;
			const float radius = std::sqrt((float(pair) + 0.5f) / float(pairs));
			const glm::fvec2 direction(std::cos(angle), std::sin(angle));
			offsets.push_back(direction * radius);
			offsets.push_back(-direction * radius);
		}
	} else {
		std::uint32_t lines = 4;
		float baseRotation = rotation;
		switch (settings.shape) {
			case BokehShape::Square: lines = 2; break;
			case BokehShape::Diamond: lines = 2; baseRotation += glm::radians(45.0f); break;
			case BokehShape::Hexagon: lines = 3; break;
			case BokehShape::Octagon: lines = 4; break;
			case BokehShape::Star: lines = 4; break;
			case BokehShape::Circle: break;
		}
		const std::uint32_t pairs = std::max(samples / 2, 1u);
		const std::uint32_t levels = (pairs + lines - 1) / lines;
		for (std::uint32_t pair = 0; pair < pairs && offsets.size() + 2 <= samples; ++pair) {
			const std::uint32_t line = pair % lines;
			const std::uint32_t level = pair / lines;
			const float t = float(level + 1) / float(levels);
			const float lineAngle = baseRotation + float(line) * (kPi / float(lines));
			float scale = 1.0f;
			if (settings.shape == BokehShape::Hexagon || settings.shape == BokehShape::Octagon) {
				const float angle = rotation + float(line) * (kPi / float(lines));
				scale = polygonScale(angle, rotation, lines);
			} else if (settings.shape == BokehShape::Star) {
				scale = (line & 1u) != 0u ? 0.55f : 1.0f;
			}
			const glm::fvec2 direction(std::cos(lineAngle), std::sin(lineAngle));
			offsets.push_back(direction * (t * scale));
			offsets.push_back(-direction * (t * scale));
		}
	}
	if (offsets.empty()) {
		offsets.emplace_back(0.0f);
	}
	return offsets;
}

std::vector<float> bokehFill(std::span<const float> values, std::uint32_t width,
		std::uint32_t height, std::uint32_t radius)
{
	const std::size_t count = std::size_t(width) * height;
	if (width == 0 || height == 0 || values.size() < count) {
		return {};
	}
	if (radius == 0) {
		return std::vector<float>(values.begin(), values.begin() + std::ptrdiff_t(count));
	}
	std::vector<float> horizontal(count, 0.0f);
	for (std::uint32_t y = 0; y < height; ++y) {
		for (std::uint32_t x = 0; x < width; ++x) {
			float result = values[std::size_t(y) * width + x];
			for (std::uint32_t offset = 1; offset <= radius; ++offset) {
				const std::uint32_t left = x > offset ? x - offset : 0u;
				const std::uint32_t right = std::min(x + offset, width - 1);
				result = std::max(result, values[std::size_t(y) * width + left]);
				result = std::max(result, values[std::size_t(y) * width + right]);
			}
			horizontal[std::size_t(y) * width + x] = result;
		}
	}
	std::vector<float> out(count, 0.0f);
	for (std::uint32_t y = 0; y < height; ++y) {
		for (std::uint32_t x = 0; x < width; ++x) {
			float result = horizontal[std::size_t(y) * width + x];
			for (std::uint32_t offset = 1; offset <= radius; ++offset) {
				const std::uint32_t up = y > offset ? y - offset : 0u;
				const std::uint32_t down = std::min(y + offset, height - 1);
				result = std::max(result, horizontal[std::size_t(up) * width + x]);
				result = std::max(result, horizontal[std::size_t(down) * width + x]);
			}
			out[std::size_t(y) * width + x] = result;
		}
	}
	return out;
}

glm::fvec3 bokehGatherPixel(std::span<const glm::fvec3> colour, std::span<const float> depth,
		std::uint32_t width, std::uint32_t height, std::uint32_t x, std::uint32_t y,
		const BokehSettings& settings)
{
	const std::size_t count = std::size_t(width) * height;
	if (width == 0 || height == 0 || colour.size() < count || depth.size() < count) {
		return glm::fvec3(0.0f);
	}
	const std::uint32_t cx = std::min(x, width - 1);
	const std::uint32_t cy = std::min(y, height - 1);
	const std::size_t centreIndex = std::size_t(cy) * width + cx;
	const glm::fvec3 centre = colour[centreIndex];
	const float centreDepth = depth[centreIndex];
	const BokehCoc base = bokehCocSplit(centreDepth, settings, true);
	const bool nearActive = settings.nearField && base.near > 1e-4f;
	const bool farActive = settings.farField && base.far > 1e-4f;
	if (!nearActive && !farActive) {
		return centre;
	}
	const std::vector<glm::fvec2> offsets = bokehKernelOffsets(settings);
	const float maxCoc = std::max(settings.maxCircleOfConfusion, 0.0f);
	const auto gatherField = [&](bool nearField) {
		const float baseWeight = nearField ? base.near : base.far;
		const float radiusPixels = baseWeight * maxCoc;
		if (radiusPixels <= 1e-4f || offsets.empty()) {
			return centre;
		}
		glm::fvec3 sum(0.0f);
		const float centreWeight = std::max(
			std::pow(luminanceOf(centre), std::max(settings.karisExponent, 0.0f))
				+ std::max(settings.karisBias, 0.0f), 1e-5f);
		sum += centre * centreWeight;
		float weightSum = centreWeight;
		for (const glm::fvec2& offset : offsets) {
			// `bilinearSample` numbers texel centres by integer coordinates; a pixel position is
			// the centre's index, which is why the half-texel the shader samples with cancels.
			const glm::fvec2 samplePosition =
				glm::fvec2(float(cx), float(cy)) + offset * radiusPixels;
			const glm::fvec3 sampleColour = Elv::Util::bilinearSample(
				colour, width, height, samplePosition.x, samplePosition.y);
			const float sampleDepth = Elv::Util::bilinearSample(
				depth, width, height, samplePosition.x, samplePosition.y);
			const BokehCoc sampleCoc = bokehCocSplit(sampleDepth, settings, true);
			const float sampleWeight = nearField ? sampleCoc.near : sampleCoc.far;
			// The spillage rule: a sample with a smaller CoC and a nearer depth is rejected, so
			// a sharp foreground does not leak into a blurred background.
			if (sampleWeight < baseWeight && sampleDepth < centreDepth) {
				continue;
			}
			const float luminance = luminanceOf(sampleColour);
			const float weight = std::max(
				std::pow(luminance, std::max(settings.karisExponent, 0.0f))
					+ std::max(settings.karisBias, 0.0f), 1e-5f);
			sum += sampleColour * weight;
			weightSum += weight;
		}
		return weightSum > 1e-5f ? sum / weightSum : centre;
	};
	// Far composite first, near composite second: the near field wins on top of the far field.
	glm::fvec3 result = centre;
	if (settings.farField) {
		result = glm::mix(result, gatherField(false), std::clamp(base.far, 0.0f, 1.0f));
	}
	if (settings.nearField) {
		result = glm::mix(result, gatherField(true), std::clamp(base.near, 0.0f, 1.0f));
	}
	return result;
}

std::vector<glm::fvec3> bokehDofImage(std::span<const glm::fvec3> colour,
		std::span<const float> depth, std::uint32_t width, std::uint32_t height,
		const BokehSettings& settings)
{
	const std::size_t count = std::size_t(width) * height;
	if (width == 0 || height == 0 || colour.size() < count || depth.size() < count) {
		return {};
	}
	std::vector<glm::fvec3> result(count, glm::fvec3(0.0f));
	for (std::uint32_t y = 0; y < height; ++y) {
		for (std::uint32_t x = 0; x < width; ++x) {
			result[std::size_t(y) * width + x] =
				bokehGatherPixel(colour, depth, width, height, x, y, settings);
		}
	}
	return result;
}

namespace {

struct PipelineBundle {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::SampledTextureBindingLayout, 4> textures { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 1, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 2, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 3, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
	} };
	std::array<Kld::SamplerBindingLayout, 1> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::UniformBufferBindingLayout, 1> uniforms { {
		Kld::UniformBufferBindingLayout { 0, 96, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::StorageImageBindingLayout, 1> images { {
		Kld::StorageImageBindingLayout { 0, Kld::StorageAccess::WriteOnly,
			Kld::ShaderStage::Compute, 1 },
	} };
	Kld::PipelineBindingLayout binding {};
};

Lotte::ComputePipeline makePipeline(ResourceFactory& factory, const char* shaderName,
		const char* debugName, std::uint32_t textureCount)
{
	auto bundle = std::make_shared<PipelineBundle>();
	bundle->shader = embeddedShader(shaderName).descriptor();
	bundle->binding.sampledTextures = bundle->textures.data();
	bundle->binding.sampledTextureCount = textureCount;
	bundle->binding.samplers = bundle->samplers.data();
	bundle->binding.samplerCount = 1;
	bundle->binding.uniformBuffers = bundle->uniforms.data();
	bundle->binding.uniformBufferCount = 1;
	bundle->binding.storageImages = bundle->images.data();
	bundle->binding.storageImageCount = 1;
	factory.retain(bundle);
	return factory.createComputePipeline(debugName, &bundle->shader, &bundle->binding);
}

} // namespace

struct BokehDofPass::Uniforms {
	glm::fvec4 lens { 10.0f, 5.0f, 0.02f, 0.05f };
	glm::fvec4 cocLimits { 8.0f, 32.0f, 0.0f, 0.0f };
	glm::fvec4 karis { 1.0f, 0.0f, 1.0f, 1.0f };
	glm::fvec4 fill { 4.0f, 2.0f, 0.0f, 0.0f };
	glm::fvec4 fieldAndDepth { 0.0f, 0.1f, 1000.0f, 1.0f };
	glm::fvec4 targetRect { 1.0f, 1.0f, 1.0f, 1.0f };
};

BokehDofPass::BokehDofPass() = default;
BokehDofPass::~BokehDofPass() = default;
BokehDofPass::BokehDofPass(BokehDofPass&&) noexcept = default;
BokehDofPass& BokehDofPass::operator=(BokehDofPass&&) noexcept = default;

BokehDofPass BokehDofPass::create(ResourceFactory& factory, std::uint16_t width,
		std::uint16_t height, const BokehSettings& settings, ClipSpaceConventions conventions)
{
	if (width == 0 || height == 0) {
		throw std::invalid_argument("BokehDofPass: the target extent is zero");
	}
	static_assert(sizeof(Uniforms) == 96,
		"the bokeh block must stay one 96-byte uniform block");
	BokehDofPass pass;
	pass.factory_ = &factory;
	pass.settings_ = settings;
	pass.conventions_ = conventions;
	pass.width_ = width;
	pass.height_ = height;

	pass.cocPipeline_ = makePipeline(factory, "bokeh_coc.comp", "LotteBokehCoc", 1);
	pass.fillPipeline_ = makePipeline(factory, "bokeh_fill.comp", "LotteBokehFill", 1);
	pass.gatherPipeline_ = makePipeline(factory, "bokeh_gather.comp", "LotteBokehGather", 3);
	pass.compositePipeline_ =
		makePipeline(factory, "bokeh_composite.comp", "LotteBokehComposite", 4);
	pass.sampler_ =
		factory.createSampler(Kld::SamplerFiltering::LINEAR, Kld::SamplerWrapping::CLAMP_TO_EDGE);

	const auto createTarget = [&](StorageTarget& target) {
		StorageTargetDescription description;
		description.width = width;
		description.height = height;
		description.format = Kld::TextureFormat::RGBA16F;
		description.mipLevels = 1;
		target = StorageTarget::create(factory, description);
	};
	createTarget(pass.coc_);
	createTarget(pass.fillA_);
	createTarget(pass.fillB_);
	createTarget(pass.near_);
	createTarget(pass.far_);
	createTarget(pass.result_);

	const auto configure = [&](const std::shared_ptr<Uniforms>& data, float field) {
		data->lens = glm::fvec4(settings.focusDistance, settings.focusRange, settings.aperture,
			settings.focalLength);
		data->cocLimits = glm::fvec4(settings.maxCircleOfConfusion,
			float(std::clamp<std::uint32_t>(settings.maxSamples, 1u, 64u)),
			float(static_cast<int>(settings.shape)), settings.rotationDegrees);
		data->karis = glm::fvec4(settings.karisExponent, settings.karisBias,
			settings.nearField ? 1.0f : 0.0f, settings.farField ? 1.0f : 0.0f);
		data->fill = glm::fvec4(float(settings.cocFillRadius), float(settings.cocBlurRadius),
			0.0f, 0.0f);
		data->fieldAndDepth = glm::fvec4(field, 0.1f, 1000.0f, 1.0f);
		data->targetRect = glm::fvec4(1.0f / float(width), 1.0f / float(height),
			float(width), float(height));
	};
	const auto createBlock = [&](Buffer& buffer, std::shared_ptr<Uniforms>& data, float field,
			float mode, float direction) {
		data = std::make_shared<Uniforms>();
		configure(data, field);
		data->fill.z = mode;
		data->fill.w = direction;
		buffer = factory.createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
			Kld::BUFFER_USAGE_UNIFORM, data.get(), data);
	};
	createBlock(pass.cocUniforms_, pass.cocData_, 0.0f, 0.0f, 0.0f);
	createBlock(pass.compositeUniforms_, pass.compositeData_, 0.0f, 0.0f, 0.0f);
	for (std::uint32_t step = 0; step < 4u; ++step) {
		createBlock(pass.fillUniforms_[step], pass.fillData_[step], 0.0f,
			float(step / 2u), float(step % 2u));
	}
	for (std::uint32_t field = 0; field < 2u; ++field) {
		createBlock(pass.gatherUniforms_[field], pass.gatherData_[field], float(field),
			0.0f, 0.0f);
	}
	return pass;
}

void BokehDofPass::record(Kld::HandleId sceneColor, Kld::HandleId sceneDepth,
		const glm::fvec2& depthParams)
{
	if (!isValid() || factory_ == nullptr) {
		throw std::logic_error("BokehDofPass: the pass is invalid");
	}
	CommandBuffer& commands = factory_->commands();
	const float nearPlane = std::max(depthParams.x, 1e-4f);
	const float farPlane = std::max(depthParams.y, nearPlane + 1e-4f);
	cocData_->fieldAndDepth = glm::fvec4(0.0f, nearPlane, farPlane, 1.0f);
	cocUniforms_.update(0, static_cast<std::uint32_t>(sizeof(Uniforms)), cocData_.get());
	for (std::uint32_t field = 0; field < 2u; ++field) {
		gatherData_[field]->fieldAndDepth = glm::fvec4(float(field), nearPlane, farPlane, 1.0f);
		gatherUniforms_[field].update(0, static_cast<std::uint32_t>(sizeof(Uniforms)),
			gatherData_[field].get());
	}
	const auto dispatch = [&](const Lotte::ComputePipeline& pipeline,
			std::initializer_list<Kld::HandleId> textures, const Buffer& block,
			const StorageTarget& destination) {
		commands.push({ Kld::Opcode::BindComputePipeline,
			{ .opBindComputePipeline = { pipeline.id() } } });
		std::uint32_t unit = 0;
		for (const Kld::HandleId texture : textures) {
			commands.push({ Kld::Opcode::BindTexture,
				{ .opBindTexture = { unit++, texture, Kld::TextureBindingType::Texture2D } } });
		}
		commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 0, sampler_.id() } } });
		commands.push({ Kld::Opcode::BindUniformBuffer,
			{ .opBindUniformBuffer = { 0, block.id(), 0,
				static_cast<std::uint32_t>(sizeof(Uniforms)) } } });
		destination.bindStorage(0, Kld::StorageAccess::WriteOnly);
		const std::uint32_t groupsX =
			std::max<std::uint32_t>((std::uint32_t(destination.width()) + 7u) / 8u, 1u);
		const std::uint32_t groupsY =
			std::max<std::uint32_t>((std::uint32_t(destination.height()) + 7u) / 8u, 1u);
		commands.push({ Kld::Opcode::DispatchCompute,
			{ .opDispatchCompute = { groupsX, groupsY, 1u } } });
		recordImageBarrier(commands, destination.imageHandle(),
			Kld::ResourceState::ShaderWrite, Kld::ResourceState::ShaderRead,
			Kld::PIPELINE_STAGE_COMPUTE_SHADER,
			Kld::PIPELINE_STAGE_COMPUTE_SHADER | Kld::PIPELINE_STAGE_FRAGMENT_SHADER,
			Kld::ACCESS_SHADER_WRITE, Kld::ACCESS_SHADER_READ);
	};
	// 1. Signed CoC split: RG16F-equivalent RGBA16F with near in r, far in g.
	dispatch(cocPipeline_, { sceneDepth }, cocUniforms_, coc_);
	// 2. CoC dilation: separable max (x, y) then separable box blur (x, y).
	dispatch(fillPipeline_, { coc_.imageHandle() }, fillUniforms_[0], fillA_);
	dispatch(fillPipeline_, { fillA_.imageHandle() }, fillUniforms_[1], fillB_);
	dispatch(fillPipeline_, { fillB_.imageHandle() }, fillUniforms_[2], fillA_);
	dispatch(fillPipeline_, { fillA_.imageHandle() }, fillUniforms_[3], fillB_);
	// 3. Near and far gathers, each reading colour, depth and the dilated CoC.
	dispatch(gatherPipeline_, { sceneColor, sceneDepth, fillB_.imageHandle() },
		gatherUniforms_[0], near_);
	dispatch(gatherPipeline_, { sceneColor, sceneDepth, fillB_.imageHandle() },
		gatherUniforms_[1], far_);
	// 4. Composite: far first, near on top; the near field wins.
	dispatch(compositePipeline_,
		{ sceneColor, fillB_.imageHandle(), near_.imageHandle(), far_.imageHandle() },
		compositeUniforms_, result_);
}

} // namespace Gfx
} // namespace Lotte
