#include <Lotte/GFX/LteColorGrading.hpp>
#include <Lotte/Material/LteShading.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/GFX/LteScreenSpace.hpp>
#include <Elvavena/Util/Math/ElvDither.hpp>
#include <Elvavena/Util/Math/ElvBlueNoise.hpp>
#include <Elvavena/Util/Math/ElvLuminance.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <stdexcept>
#include <utility>

namespace Lotte {
namespace Gfx {

namespace {

/// @brief Saturation clamp, the CPU twin of the shader's `saturate`.
glm::fvec3 saturate(const glm::fvec3& colour) noexcept
{
	return glm::clamp(colour, glm::fvec3(0.0f), glm::fvec3(1.0f));
}

/// @brief Reinhard's operator, matching the shader term for term.
glm::fvec3 reinhard(const glm::fvec3& colour) noexcept
{
	return colour / (glm::fvec3(1.0f) + colour);
}

/// @brief Narkowicz's ACES fit, the same constants as `tonemapAces` in the fragment shader.
glm::fvec3 aces(const glm::fvec3& colour) noexcept
{
	const float a = 2.51f;
	const float b = 0.03f;
	const float c = 2.43f;
	const float d = 0.59f;
	const float e = 0.14f;
	return saturate((colour * (a * colour + b)) / (colour * (c * colour + d) + e));
}

/// @brief Hable's Uncharted 2 curve, white-normalised, the same constants as the shader.
glm::fvec3 hable(const glm::fvec3& colour) noexcept
{
	const float A = 0.15f;
	const float B = 0.50f;
	const float C = 0.10f;
	const float D = 0.20f;
	const float E = 0.02f;
	const float F = 0.30f;
	const auto curve = [=](const glm::fvec3& x) {
		return ((x * (A * x + C * B) + D * E) / (x * (A * x + B) + D * F)) - glm::fvec3(E / F);
	};
	const float white = 11.2f;
	return curve(colour) / curve(glm::fvec3(white));
}

/// @brief Uchimura's Gran Turismo curve (GDC 2017, "HDR theory and practice"): a power toe `T`,
///        a linear section `L` and an exponential shoulder `S`, blended by the smooth weights
///        `w0` / `w1` / `w2` the parameters define - the same three-segment form AcerolaFX's
///        `Tonemapping.shader` (MIT) lists, the only curve of that catalogue our set lacked.
///
/// The parameters are the curve's published defaults: `P` (asymptotic white) 1, `a` (linear
/// contrast) 1, `m` (where the linear section starts, middle grey) 0.22, `l` (its length) 0.4,
/// `c` (toe tightness) 1.33, `b` (pedestal) 0. With them the curve fixes 0 and 0.22 (`f(0.22) ==
/// 0.22`) and approaches 1 from below - `f(1) = 0.828` - which is what makes it a filmic toe and
/// shoulder rather than a clamp. The shader's `tonemapUchimura` transcribes it term for term.
glm::fvec3 uchimura(const glm::fvec3& colour) noexcept
{
	const float P = 1.0f;
	const float a = 1.0f;
	const float m = 0.22f;
	const float l = 0.4f;
	const float c = 1.33f;
	const float b = 0.0f;
	const float l0 = ((P - m) * l) / a;
	const float S0 = m + l0;
	const float S1 = m + a * l0;
	const float C2 = (a * P) / (P - S1);
	const float CP = -C2 / P;
	const auto smoothstepUnit = [](float edge0, float edge1, const glm::fvec3& x) {
		const float width = edge1 - edge0;
		const auto at = [width, edge0](float value) {
			const float t = std::clamp((value - edge0) / width, 0.0f, 1.0f);
			return t * t * (3.0f - 2.0f * t);
		};
		return glm::fvec3(at(x.x), at(x.y), at(x.z));
	};
	const auto stepAt = [](float edge, const glm::fvec3& x) {
		return glm::fvec3(x.x >= edge ? 1.0f : 0.0f, x.y >= edge ? 1.0f : 0.0f,
			x.z >= edge ? 1.0f : 0.0f);
	};
	const glm::fvec3 w0 = glm::fvec3(1.0f) - smoothstepUnit(0.0f, m, colour);
	const glm::fvec3 w2 = stepAt(S0, colour);
	const glm::fvec3 w1 = glm::fvec3(1.0f) - w0 - w2;
	const glm::fvec3 toe = m * glm::pow(glm::max(colour / m, glm::fvec3(0.0f)), glm::fvec3(c))
		+ glm::fvec3(b);
	const glm::fvec3 linear = m + a * (colour - m);
	const glm::fvec3 shoulder = P - (P - S1) * glm::exp(CP * (colour - S0));
	return toe * w0 + linear * w1 + shoulder * w2;
}

/// @brief Heap layout block: the pipeline op keeps pointers into it until submission.
struct LayoutBlock {
	std::array<Kld::SampledTextureBindingLayout, 3> sampled { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
										   Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 1, Kld::TextureBindingType::Texture3D, 1,
										   Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 2, Kld::TextureBindingType::Texture2D, 1,
										   Kld::ShaderStage::Compute },
	} };
	std::array<Kld::SamplerBindingLayout, 1> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::UniformBufferBindingLayout, 1> uniformBuffers { {
		Kld::UniformBufferBindingLayout { 0, 64, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::StorageImageBindingLayout, 1> images { {
		Kld::StorageImageBindingLayout { 0, Kld::StorageAccess::WriteOnly,
										 Kld::ShaderStage::Compute, 1 },
	} };
	Kld::PipelineBindingLayout binding {};
};

} // namespace

glm::fvec3 GradeSettings::shade(const glm::fvec3& hdr,
								const Euph::Media::Image::Clut* lut,
								glm::ivec2 pixel,
								std::uint32_t frame,
								std::optional<float> adaptedExposure) const
{
	const float effectiveExposure =
		exposure * (adaptedExposure ? std::max(*adaptedExposure, 0.0f) : 1.0f);
	glm::fvec3 colour = hdr * effectiveExposure;
	switch (toneMap) {
		case ToneMap::None:
			break;
		case ToneMap::Reinhard:
			colour = reinhard(colour);
			break;
		case ToneMap::Aces:
			colour = aces(colour);
			break;
		case ToneMap::Hable:
			colour = hable(colour);
			break;
		case ToneMap::Lottes:
			colour = colour * (glm::fvec3(1.0f) + colour * 0.5f) / (glm::fvec3(1.0f) + colour);
			break;
		case ToneMap::Uchimura:
			colour = uchimura(colour);
			break;
	}
	colour = saturate(colour);
	if (lutEnabled && lut != nullptr && lut->valid() && lut->size() > 1) {
		const glm::fvec4 graded = lut->sample(colour);
		colour = glm::mix(colour, glm::fvec3(graded), std::clamp(lutStrength, 0.0f, 1.0f));
	}
	if (outputSrgb) {
		colour = Lotte::Material::linearToSrgb(colour);
	}
	if (grain > 0.0f) {
		const float luminance = Elv::Util::clamp01(Elv::Util::rec709Luminance(colour));
		const float amount = grain * (1.0f - luminance);
		if (amount > 0.0f) {
			const float offset = filmGrain(glm::fvec2(pixel), frame, amount);
			colour = saturate(colour + glm::fvec3(offset));
		}
	}
	if (dither && ditherMode != DitherMode::Off) {
		const bool tenBit = ditherDepth == DitherDepth::TenBit;
		if (ditherMode == DitherMode::BlueNoise) {
			colour = Elv::Util::BlueNoiseDither::ditherUp(colour, pixel,
				Elv::Util::BlueNoiseDither::stepForBits(tenBit ? 10u : 8u));
		} else if (tenBit) {
			// The 10-bit table: the same 4x4 pattern with the 8191 denominator
			// `OrderedDither<std::uint16_t, 1023>::MAX` derives from ten bits (`ElvDither.hpp`).
			colour = Elv::Util::OrderedDither<std::uint16_t, 1023>::ditherUp(colour, pixel);
		} else {
			// The shader transcribes the same 4x4 table; `uint8_t` selects the 2047-denominator
			// scaling the pixel path expects (`ElvDither.hpp`).
			colour = Elv::Util::OrderedDither<std::uint8_t>::ditherUp(colour, pixel);
		}
	}
	return colour;
}

ColorGradingPass::ColorGradingPass() = default;
ColorGradingPass::~ColorGradingPass() = default;
ColorGradingPass::ColorGradingPass(ColorGradingPass&&) noexcept = default;
ColorGradingPass& ColorGradingPass::operator=(ColorGradingPass&&) noexcept = default;

ColorGradingPass ColorGradingPass::create(ResourceFactory& factory, ClipSpaceConventions conventions)
{
	ColorGradingPass pass;
	pass.factory_ = &factory;
	pass.conventions_ = conventions;

	const EmbeddedShader& compute = embeddedShader("grade.composite");
	auto descriptor = std::make_shared<Kld::ShaderBinaryDescriptor>(compute.descriptor());
	// The create op keeps this pointer, so the descriptor block is pinned until submission.
	factory.retain(descriptor);

	auto layouts = std::make_shared<LayoutBlock>();
	layouts->binding.sampledTextures = layouts->sampled.data();
	layouts->binding.sampledTextureCount = static_cast<std::uint32_t>(layouts->sampled.size());
	layouts->binding.samplers = layouts->samplers.data();
	layouts->binding.samplerCount = static_cast<std::uint32_t>(layouts->samplers.size());
	layouts->binding.uniformBuffers = layouts->uniformBuffers.data();
	layouts->binding.uniformBufferCount =
		static_cast<std::uint32_t>(layouts->uniformBuffers.size());
	layouts->binding.storageImages = layouts->images.data();
	layouts->binding.storageImageCount = static_cast<std::uint32_t>(layouts->images.size());
	factory.retain(layouts);

	pass.pipeline_ = factory.createComputePipeline("LotteColorGrade", descriptor.get(),
									&layouts->binding);
	pass.sampler_ = factory.createSampler(Kld::SamplerFiltering::LINEAR,
									  Kld::SamplerWrapping::CLAMP_TO_EDGE);
	return pass;
}

void ColorGradingPass::record(Kld::HandleId scene, const GradeSettings& settings,
							  Kld::HandleId destination, std::uint16_t width, std::uint16_t height,
							  Kld::HandleId lut, Kld::HandleId exposureImage)
{
	if (!isValid() || factory_ == nullptr) {
		throw std::logic_error("ColorGradingPass: the pass is invalid");
	}
	CommandBuffer& commands = factory_->commands();
	const bool autoExposure = exposureImage != 0;
	const bool changed = !hasUniforms_ || lastSettings_.exposure != settings.exposure ||
						 lastSettings_.lutStrength != settings.lutStrength ||
						 lastSettings_.toneMap != settings.toneMap ||
						 lastSettings_.lutEnabled != settings.lutEnabled ||
						 lastSettings_.outputSrgb != settings.outputSrgb ||
						 lastSettings_.dither != settings.dither ||
						 lastSettings_.ditherMode != settings.ditherMode ||
						 lastSettings_.ditherDepth != settings.ditherDepth ||
						 lastSettings_.grain != settings.grain ||
						 lastSettings_.grainFrame != settings.grainFrame ||
						 lastWidth_ != width || lastHeight_ != height ||
						 lastAutoExposure_ != autoExposure;
	if (changed) {
		uniformData_ = std::make_shared<Uniforms>();
		uniformData_->exposure = settings.exposure;
		uniformData_->lutStrength = settings.lutStrength;
		uniformData_->toneMap = static_cast<std::uint32_t>(settings.toneMap);
		uniformData_->lutEnabled = settings.lutEnabled ? 1u : 0u;
		// The composite is the last fullscreen pass that reads the HDR scene, and its polarity is
		// the y-up one: `flipV` is 1 on OpenGL and 0 on Vulkan, the same convention the
		// depth-reconstructing passes use (`LteSsao`, `LteTransmission`). The two backends render
		// the scene pixel-identically with it - an inverted value turns the 3D frame upside down
		// while the 2D interface stays upright.
		uniformData_->flipV = conventions_.yDown() ? 0.0f : 1.0f;
		uniformData_->srgbEncode = settings.outputSrgb ? 1.0f : 0.0f;
		uniformData_->dither = (settings.dither && settings.ditherMode != DitherMode::Off) ? 1.0f : 0.0f;
		uniformData_->ditherMode = settings.ditherMode == DitherMode::BlueNoise ? 1.0f : 0.0f;
		// The dither step matches the target's precision (`DitherDepth`): the 8-bit table's
		// 2047 denominator and the 255 step, or their 10-bit counterparts - the same numbers
		// `GradeSettings::shade` uses, taken from the same Elvavena constants.
		const bool tenBit = settings.ditherDepth == DitherDepth::TenBit;
		uniformData_->ditherScale = tenBit
			? Elv::Util::OrderedDither<std::uint16_t, 1023>::MAX_RECIPROCAL
			: Elv::Util::OrderedDither<std::uint8_t>::MAX_RECIPROCAL;
		uniformData_->noiseStep = Elv::Util::BlueNoiseDither::stepForBits(tenBit ? 10u : 8u);
		uniformData_->grain = std::max(settings.grain, 0.0f);
		uniformData_->grainFrame = float(settings.grainFrame);
		uniformData_->autoExposure = autoExposure ? 1.0f : 0.0f;
		uniformData_->targetRect = glm::fvec4(1.0f / float(width), 1.0f / float(height),
										 float(width), float(height));
		// The block's bytes must outlive submission; create once, then update in place.
		if (uniforms_.id() == 0u) {
			uniforms_ = factory_->createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
										  Kld::BUFFER_USAGE_UNIFORM, uniformData_.get(),
										  uniformData_);
		} else {
			factory_->retain(uniformData_);
			commands.push({ Kld::Opcode::UpdateBufferObject,
				{ .opUpdateBufferObject = { uniforms_.id(), 0u,
											static_cast<std::uint32_t>(sizeof(Uniforms)),
											uniformData_.get() } } });
		}
		lastSettings_ = settings;
		lastWidth_ = width;
		lastHeight_ = height;
		lastAutoExposure_ = autoExposure;
		hasUniforms_ = true;
	}

	// A declared sampled texture needs a descriptor even when the LUT is off, so the fetch is
	// steered by lutEnabled rather than by leaving slot 1 dangling: a 2x2x2 identity cube is
	// bound instead.
	if (lut == 0) {
		if (!fallbackLut_) {
			// The texture payload points at the cube's voxels, so the cube lives in the pass. A
			// temporary here is a use-after-free waiting for the submission.
			fallbackClut_ = Euph::Media::Image::Clut::identity(2);
			fallbackLut_.emplace(factory_->createTexture3D(fallbackClut_->format(), 2, 2, 2,
													 fallbackClut_->voxels().data()));
		}
		lut = fallbackLut_->id();
	}
	// A declared sampled texture needs a descriptor even when auto exposure is off, so slot 2 is
	// always bound: the caller's 1x1 state image, or a neutral one (exposure multiplier 1).
	if (exposureImage == 0) {
		if (!fallbackExposure_) {
			fallbackExposure_.emplace(factory_->createTexture2D(Kld::TextureFormat::RGBA32F, 1, 1,
															   fallbackExposurePixels_.data()));
		}
		exposureImage = fallbackExposure_->id();
	}

	commands.push({ Kld::Opcode::BindComputePipeline,
					{ .opBindComputePipeline = { pipeline_.id() } } });
	commands.push({ Kld::Opcode::BindTexture,
					{ .opBindTexture = { 0, scene, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
					{ .opBindTexture = { 1, lut, Kld::TextureBindingType::Texture3D } } });
	commands.push({ Kld::Opcode::BindTexture,
					{ .opBindTexture = { 2, exposureImage, Kld::TextureBindingType::Texture2D } } });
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

} // namespace Gfx
} // namespace Lotte
