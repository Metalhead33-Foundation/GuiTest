#include <Lotte/GFX/LtePostChain.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Elvavena/Util/Math/ElvInterpolation.hpp>
#include <Elvavena/Util/Math/ElvLuminance.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace Lotte {
namespace Gfx {

namespace {

/// @brief Weight of the current level in the combine walk; the accumulator takes `1 - this`.
constexpr float kCombineWeight = 0.5f;

/// @brief Rec. 709 luma of a colour; the quantity both the bright pass and the AA edge test use.
float luminance(const glm::fvec3& colour) noexcept
{
	return Elv::Util::rec709Luminance(colour);
}

/// @brief Bilinear fetch with the clamped edge rule, through the tree's one sampler.
glm::fvec3 sampleBilinear(const std::vector<glm::fvec3>& texels, std::uint32_t width,
						  std::uint32_t height, float x, float y) noexcept
{
	return Elv::Util::bilinearSample(std::span<const glm::fvec3>(texels), width, height, x, y);
}

/// @brief Area average of @p source into a @p targetWidth x @p targetHeight image.
///
/// Four bilinear taps at the corners of each target texel's footprint. For the exact 2:1 step the
/// levels use, those taps are the four source texel centres under the target pixel, so this *is*
/// the 2x2 box average the shader's four corner taps compute - the same integral-preserving
/// filter, which is the property `[bloom]` asserts.
std::vector<glm::fvec3> areaAverage(const std::vector<glm::fvec3>& source, std::uint32_t sourceWidth,
									std::uint32_t sourceHeight, std::uint32_t targetWidth,
									std::uint32_t targetHeight)
{
	std::vector<glm::fvec3> result(std::size_t(targetWidth) * targetHeight);
	const float scaleX = float(sourceWidth) / float(targetWidth);
	const float scaleY = float(sourceHeight) / float(targetHeight);
	for (std::uint32_t y = 0; y < targetHeight; ++y) {
		const float y0 = float(y) * scaleY;
		const float y1 = std::max(y0, float(y + 1) * scaleY - 1.0f);
		for (std::uint32_t x = 0; x < targetWidth; ++x) {
			const float x0 = float(x) * scaleX;
			const float x1 = std::max(x0, float(x + 1) * scaleX - 1.0f);
			result[std::size_t(y) * targetWidth + x] =
				(sampleBilinear(source, sourceWidth, sourceHeight, x0, y0) +
				 sampleBilinear(source, sourceWidth, sourceHeight, x1, y0) +
				 sampleBilinear(source, sourceWidth, sourceHeight, x0, y1) +
				 sampleBilinear(source, sourceWidth, sourceHeight, x1, y1)) *
				0.25f;
		}
	}
	return result;
}

/// @brief Normalised-tent upsample: bilinear at the target pixel centres, which sums to the source.
std::vector<glm::fvec3> tentUpsample(const std::vector<glm::fvec3>& source, std::uint32_t sourceWidth,
									 std::uint32_t sourceHeight, std::uint32_t targetWidth,
									 std::uint32_t targetHeight)
{
	std::vector<glm::fvec3> result(std::size_t(targetWidth) * targetHeight);
	const float scaleX = float(sourceWidth) / float(targetWidth);
	const float scaleY = float(sourceHeight) / float(targetHeight);
	for (std::uint32_t y = 0; y < targetHeight; ++y) {
		const float v = (float(y) + 0.5f) * scaleY - 0.5f;
		for (std::uint32_t x = 0; x < targetWidth; ++x) {
			const float u = (float(x) + 0.5f) * scaleX - 0.5f;
			result[std::size_t(y) * targetWidth + x] =
				sampleBilinear(source, sourceWidth, sourceHeight, u, v);
		}
	}
	return result;
}

/// @brief Half of @p value, floored at 1 - a level is never empty.
std::uint16_t halve(std::uint16_t value) noexcept
{
	return std::max<std::uint16_t>(1, value / 2);
}

} // namespace

glm::fvec3 bloomPrefilter(const glm::fvec3& hdr, const BloomSettings& settings) noexcept
{
	// The physical variant divides by the luminance-weighted exponent so a very bright
	// source does not dominate the bloom by its raw value; the default keeps the classic
	// thresholded soft-knee contract pinned by `[bloom]`.
	if (settings.physical) {
		const float brightness = std::max({ hdr.x, hdr.y, hdr.z });
		if (brightness <= settings.threshold) return glm::fvec3(0.0f);
		const float knee = std::max(settings.softKnee, 0.0f);
		float contribution = brightness - settings.threshold;
		if (knee > 0.0f) {
			float soft = std::clamp(brightness - settings.threshold + knee,
						0.0f, 2.0f * knee);
			soft = soft * soft / (4.0f * knee + 1e-5f);
			contribution = std::max(soft, contribution);
		}
		const float luma = std::max(Elv::Util::rec709Luminance(hdr), 1e-4f);
		return hdr * (contribution / brightness / std::sqrt(luma));
	}
	const glm::fvec3 colour = glm::max(hdr, glm::fvec3(0.0f));
	const float brightness = std::max(colour.r, std::max(colour.g, colour.b));
	if (brightness <= settings.threshold) {
		// Exactly zero, not "nearly": the test that pins the curve reads this boundary.
		return glm::fvec3(0.0f);
	}
	const float knee = std::max(settings.softKnee, 0.0f);
	float contribution = brightness - settings.threshold;
	if (knee > 0.0f) {
		// The quadratic knee: the contribution ramps from 0 at the threshold to the hard cut's
		// value at `threshold + knee`, and the wider of the two wins.
		float soft = brightness - settings.threshold + knee;
		soft = std::clamp(soft, 0.0f, 2.0f * knee);
		soft = soft * soft / (4.0f * knee + 1e-5f);
		contribution = std::max(soft, contribution);
	}
	return colour * (contribution / brightness);
}

BloomPyramid BloomPyramid::build(std::span<const glm::fvec3> hdr, std::uint32_t width,
								 std::uint32_t height, const BloomSettings& settings)
{
	BloomPyramid pyramid;
	if (width == 0 || height == 0 || hdr.size() < std::size_t(width) * height) {
		return pyramid;
	}
	pyramid.settings_ = settings;
	pyramid.width_ = width;
	pyramid.height_ = height;

	// The bright pass runs at the source resolution, then level 0's 2x2 average folds it down - the
	// same two steps the GPU takes (one prefilter fragment per half-res pixel).
	std::vector<glm::fvec3> bright(std::size_t(width) * height);
	for (std::size_t texel = 0; texel < bright.size(); ++texel) {
		bright[texel] = bloomPrefilter(hdr[texel], settings);
	}

	const std::uint32_t levels = std::clamp<std::uint32_t>(
		settings.mipCount, 1u, static_cast<std::uint32_t>(BloomSettings::MaximumLevels));
	Level first;
	first.width = std::max(1u, width / 2);
	first.height = std::max(1u, height / 2);
	first.texels = areaAverage(bright, width, height, first.width, first.height);
	pyramid.levels_.push_back(std::move(first));

	while (pyramid.levels_.size() < levels) {
		const Level& previous = pyramid.levels_.back();
		if (previous.width <= 1 && previous.height <= 1) {
			break;
		}
		Level next;
		next.width = std::max(1u, previous.width / 2);
		next.height = std::max(1u, previous.height / 2);
		next.texels = areaAverage(previous.texels, previous.width, previous.height, next.width,
								  next.height);
		pyramid.levels_.push_back(std::move(next));
	}
	return pyramid;
}

std::uint32_t BloomPyramid::levelWidth(std::uint32_t level) const noexcept
{
	return level < levels_.size() ? levels_[level].width : 0;
}

std::uint32_t BloomPyramid::levelHeight(std::uint32_t level) const noexcept
{
	return level < levels_.size() ? levels_[level].height : 0;
}

std::span<const glm::fvec3> BloomPyramid::level(std::uint32_t level) const noexcept
{
	return level < levels_.size() ? std::span<const glm::fvec3>(levels_[level].texels)
								  : std::span<const glm::fvec3>();
}


std::vector<glm::fvec3> BloomPyramid::composite() const
{
	if (levels_.empty()) {
		return {};
	}
	// The topmost level is already the most blurred image, so the accumulator starts there and each
	// step below mixes its own level with the upsampled accumulator: a convex pair, which is what
	// keeps the integral equal to the bright pass's for any level count.
	std::vector<glm::fvec3> accumulator = levels_.back().texels;
	std::uint32_t accumulatorWidth = levels_.back().width;
	std::uint32_t accumulatorHeight = levels_.back().height;
	for (std::size_t index = levels_.size() - 1; index-- > 0;) {
		const Level& current = levels_[index];
		const std::vector<glm::fvec3> upsampled = tentUpsample(
			accumulator, accumulatorWidth, accumulatorHeight, current.width, current.height);
		std::vector<glm::fvec3> combined(current.texels.size());
		for (std::size_t texel = 0; texel < combined.size(); ++texel) {
			combined[texel] = current.texels[texel] * (1.0f - kCombineWeight) +
							  upsampled[texel] * kCombineWeight;
		}
		accumulator = std::move(combined);
		accumulatorWidth = current.width;
		accumulatorHeight = current.height;
	}
	return tentUpsample(accumulator, accumulatorWidth, accumulatorHeight, width_, height_);
}

std::vector<glm::fvec3> BloomPyramid::gradedComposite() const
{
	std::vector<glm::fvec3> result = composite();
	// Intensity and tint are applied *after* the chain, so they cannot change the energy the level
	// count is supposed to preserve - only its scale.
	const glm::fvec3 scale = settings_.tint * settings_.intensity;
	for (glm::fvec3& texel : result) {
		texel *= scale;
	}
	return result;
}

float BloomPyramid::energy() const
{
	const std::vector<glm::fvec3> result = composite();
	float total = 0.0f;
	for (const glm::fvec3& texel : result) {
		total += luminance(texel);
	}
	return total;
}

glm::fvec3 smaaResolve(std::span<const glm::fvec3> ldr, std::uint32_t width, std::uint32_t height,
					   std::uint32_t x, std::uint32_t y, const SmaaSettings& settings) noexcept
{
	if (width == 0 || height == 0 || ldr.size() < std::size_t(width) * height) {
		return glm::fvec3(0.0f);
	}
	const auto at = [&](int dx, int dy) {
		const int cx = std::clamp(static_cast<int>(x) + dx, 0, static_cast<int>(width) - 1);
		const int cy = std::clamp(static_cast<int>(y) + dy, 0, static_cast<int>(height) - 1);
		return ldr[std::size_t(cy) * width + std::size_t(cx)];
	};
	const glm::fvec3 centre = at(0, 0);
	const float centreLuma = luminance(centre);

	// Four direct neighbours: left, right, up, down. A diagonal would blend across a corner, which
	// this one-pass resolve deliberately does not do.
	const glm::fvec3 neighbours[4] { at(-1, 0), at(1, 0), at(0, -1), at(0, 1) };
	float minimum = centreLuma;
	float maximum = centreLuma;
	float largestDifference = 0.0f;
	glm::fvec3 partner = centre;
	for (const glm::fvec3& neighbour : neighbours) {
		const float luma = luminance(neighbour);
		minimum = std::min(minimum, luma);
		maximum = std::max(maximum, luma);
		const float difference = std::abs(luma - centreLuma);
		if (difference > largestDifference) {
			largestDifference = difference;
			partner = neighbour;
		}
	}
	const float range = maximum - minimum;
	if (range <= settings.threshold || largestDifference <= 0.0f) {
		return centre;
	}
	const float weight = std::clamp(largestDifference / range, 0.0f, 1.0f) *
						 std::clamp(settings.maxBlend, 0.0f, 0.5f);
	return glm::mix(centre, partner, weight);
}

glm::fvec3 fxaaResolve(std::span<const glm::fvec3> ldr, std::uint32_t width, std::uint32_t height,
					   std::uint32_t x, std::uint32_t y, const FxaaSettings& settings) noexcept
{
	if (width == 0 || height == 0 || ldr.size() < std::size_t(width) * height) {
		return glm::fvec3(0.0f);
	}
	const auto at = [&](int dx, int dy) {
		const int cx = std::clamp(static_cast<int>(x) + dx, 0, static_cast<int>(width) - 1);
		const int cy = std::clamp(static_cast<int>(y) + dy, 0, static_cast<int>(height) - 1);
		return ldr[std::size_t(cy) * width + std::size_t(cx)];
	};
	const glm::fvec3 centre = at(0, 0);
	const glm::fvec3 north = at(0, -1);
	const glm::fvec3 south = at(0, 1);
	const glm::fvec3 east = at(1, 0);
	const glm::fvec3 west = at(-1, 0);
	const float lumaCentre = luminance(centre);
	const float lumaNorth = luminance(north);
	const float lumaSouth = luminance(south);
	const float lumaEast = luminance(east);
	const float lumaWest = luminance(west);
	const float minimum =
		std::min(lumaCentre, std::min(std::min(lumaNorth, lumaSouth), std::min(lumaEast, lumaWest)));
	const float maximum =
		std::max(lumaCentre, std::max(std::max(lumaNorth, lumaSouth), std::max(lumaEast, lumaWest)));
	const float range = maximum - minimum;
	if (range <= std::max(settings.thresholdMin, maximum * settings.threshold)) {
		return centre;
	}
	const float horizontalGradient = std::abs(lumaWest + lumaEast - 2.0f * lumaCentre);
	const float verticalGradient = std::abs(lumaNorth + lumaSouth - 2.0f * lumaCentre);
	glm::fvec3 partner = centre;
	float difference = 0.0f;
	if (horizontalGradient >= verticalGradient) {
		const float westDifference = std::abs(lumaWest - lumaCentre);
		const float eastDifference = std::abs(lumaEast - lumaCentre);
		if (westDifference >= eastDifference) {
			partner = west;
			difference = westDifference;
		} else {
			partner = east;
			difference = eastDifference;
		}
	} else {
		const float northDifference = std::abs(lumaNorth - lumaCentre);
		const float southDifference = std::abs(lumaSouth - lumaCentre);
		if (northDifference >= southDifference) {
			partner = north;
			difference = northDifference;
		} else {
			partner = south;
			difference = southDifference;
		}
	}
	const float weight = std::clamp(difference / range, 0.0f, 1.0f) *
						 std::clamp(settings.maxBlend, 0.0f, 0.5f);
	return glm::mix(centre, partner, weight);
}


/**
 * @brief The heap block the three create commands keep pointers into until submission.
 *
 * Two binding layouts share the arrays: the single-texture one binds a prefilter or a downsample,
 * the dual one binds a combine (the level and the accumulator). The arrays are members, so the
 * layout pointers stay valid while the pipelines exist.
 */
struct BloomPass::Layout {
	Kld::ShaderBinaryDescriptor prefilter {};
	Kld::ShaderBinaryDescriptor downsample {};
	Kld::ShaderBinaryDescriptor combine {};
	std::array<Kld::SampledTextureBindingLayout, 1> single { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
										   Kld::ShaderStage::Compute },
	} };
	std::array<Kld::SampledTextureBindingLayout, 2> dual { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
										   Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 1, Kld::TextureBindingType::Texture2D, 1,
										   Kld::ShaderStage::Compute },
	} };
	std::array<Kld::SamplerBindingLayout, 1> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::UniformBufferBindingLayout, 1> uniformBuffers { {
		Kld::UniformBufferBindingLayout { 0, static_cast<std::uint32_t>(sizeof(BloomUniforms)),
										  Kld::ShaderStage::Compute },
	} };
	std::array<Kld::StorageImageBindingLayout, 1> images { {
		Kld::StorageImageBindingLayout { 0, Kld::StorageAccess::WriteOnly,
										 Kld::ShaderStage::Compute, 1 },
	} };
	Kld::PipelineBindingLayout singleBinding {};
	Kld::PipelineBindingLayout dualBinding {};
};

BloomPass::BloomPass() = default;
BloomPass::~BloomPass() = default;
BloomPass::BloomPass(BloomPass&&) noexcept = default;
BloomPass& BloomPass::operator=(BloomPass&&) noexcept = default;

BloomPass BloomPass::create(ResourceFactory& factory, std::uint16_t width, std::uint16_t height,
							const BloomSettings& settings)
{
	if (width == 0 || height == 0) {
		throw std::invalid_argument("BloomPass: the scene extent is zero");
	}
	BloomPass pass;
	pass.factory_ = &factory;

	auto layout = std::make_shared<Layout>();
	layout->singleBinding.sampledTextures = layout->single.data();
	layout->singleBinding.sampledTextureCount = 1;
	layout->singleBinding.samplers = layout->samplers.data();
	layout->singleBinding.samplerCount = 1;
	layout->singleBinding.uniformBuffers = layout->uniformBuffers.data();
	layout->singleBinding.uniformBufferCount = 1;
	layout->singleBinding.storageImages = layout->images.data();
	layout->singleBinding.storageImageCount = 1;
	layout->dualBinding = layout->singleBinding;
	layout->dualBinding.sampledTextures = layout->dual.data();
	layout->dualBinding.sampledTextureCount = 2;

	layout->prefilter = embeddedShader("bloom.prefilter").descriptor();
	layout->downsample = embeddedShader("bloom.downsample").descriptor();
	layout->combine = embeddedShader("bloom.combine").descriptor();
	factory.retain(layout);

	pass.prefilterPipeline_ = factory.createComputePipeline("LotteBloomPrefilter",
		&layout->prefilter, &layout->singleBinding);
	pass.downsamplePipeline_ = factory.createComputePipeline("LotteBloomDownsample",
		&layout->downsample, &layout->singleBinding);
	pass.combinePipeline_ = factory.createComputePipeline("LotteBloomCombine",
		&layout->combine, &layout->dualBinding);
	pass.sampler_ =
		factory.createSampler(Kld::SamplerFiltering::LINEAR, Kld::SamplerWrapping::CLAMP_TO_EDGE);

	pass.levelCount_ = std::clamp<std::uint8_t>(settings.mipCount, 1, BloomSettings::MaximumLevels);
	std::uint16_t levelWidth = width;
	std::uint16_t levelHeight = height;
	for (std::uint8_t level = 0; level < pass.levelCount_; ++level) {
		RenderTargetDescription description;
		description.width = halve(levelWidth);
		description.height = halve(levelHeight);
		description.colorFormat = Kld::TextureFormat::RGBA16F;
		// No depth attachment: a post-processing target has no geometry to sort.
		description.depth = false;
		description.mipLevels = 1;
		description.sampleable = true;
		pass.downPoly_[level] = RenderTarget::create(factory, description);
		pass.upPoly_[level] = RenderTarget::create(factory, description);

		auto block = std::make_shared<BloomUniforms>();
		// The texel size belongs to the level's *source*: the downsample samples it with offsets.
		block->texelSize = glm::fvec2(1.0f / static_cast<float>(levelWidth),
									  1.0f / static_cast<float>(levelHeight));
		block->threshold = settings.threshold;
		block->softKnee = settings.softKnee;
		block->padding[0] = settings.physical ? 1.0f : 0.0f;
		block->weight = kCombineWeight;
		block->targetRect = glm::fvec4(
			1.0f / static_cast<float>(description.width),
			1.0f / static_cast<float>(description.height),
			static_cast<float>(description.width), static_cast<float>(description.height));
		pass.bufferData_[level] = block;
		pass.buffers_[level] = factory.createBuffer(
			static_cast<std::uint32_t>(sizeof(BloomUniforms)), Kld::BUFFER_USAGE_UNIFORM,
			block.get(), block);
		levelWidth = description.width;
		levelHeight = description.height;
	}
	// The final composite is at the scene's extent, not level 0's half extent: the tonemap and AA
	// stages both expect a full-resolution image.
	RenderTargetDescription composite;
	composite.width = width;
	composite.height = height;
	composite.colorFormat = Kld::TextureFormat::RGBA16F;
	composite.depth = false;
	composite.sampleable = true;
	pass.composite_ = RenderTarget::create(factory, composite);
	pass.compositeData_ = std::make_shared<BloomUniforms>();
	pass.compositeData_->weight = std::clamp(settings.intensity, 0.0f, 1.0f);
	pass.compositeData_->targetRect = glm::fvec4(1.0f / static_cast<float>(width),
		1.0f / static_cast<float>(height), static_cast<float>(width),
		static_cast<float>(height));
	pass.compositeBuffer_ = factory.createBuffer(
		static_cast<std::uint32_t>(sizeof(BloomUniforms)), Kld::BUFFER_USAGE_UNIFORM,
		pass.compositeData_.get(), pass.compositeData_);
	return pass;
}

std::uint16_t BloomPass::levelWidth(std::uint8_t level) const noexcept
{
	return level < levelCount_ ? downPoly_[level].width() : 0;
}

std::uint16_t BloomPass::levelHeight(std::uint8_t level) const noexcept
{
	return level < levelCount_ ? downPoly_[level].height() : 0;
}


void BloomPass::recordLevel(std::uint8_t level, std::uint8_t pipeline, Kld::HandleId source0,
							Kld::HandleId source1)
{
	const bool combining = pipeline == 2;
	const RenderTarget& target = combining ? upPoly_[level] : downPoly_[level];
	CommandBuffer& commands = factory_->commands();
	const Lotte::ComputePipeline& handle =
		combining ? combinePipeline_ : (pipeline == 0 ? prefilterPipeline_ : downsamplePipeline_);
	commands.push({ Kld::Opcode::BindComputePipeline,
					{ .opBindComputePipeline = { handle.id() } } });
	commands.push({ Kld::Opcode::BindTexture,
					{ .opBindTexture = { 0, source0, Kld::TextureBindingType::Texture2D } } });
	if (combining) {
		// Only the combine pipeline declares slot 1, and a pipeline that declares a binding needs a
		// resource there - so the second fetch is bound exactly when the layout has it.
		commands.push({ Kld::Opcode::BindTexture,
						{ .opBindTexture = { 1, source1, Kld::TextureBindingType::Texture2D } } });
	}
	commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 0, sampler_.id() } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
					{ .opBindUniformBuffer = { 0, buffers_[level].id(), 0,
											   static_cast<std::uint32_t>(
												   sizeof(BloomUniforms)) } } });
	target.bindStorage(commands, 0, Kld::StorageAccess::WriteOnly);
	const std::uint32_t groupsX = (std::uint32_t(target.width()) + 7u) / 8u;
	const std::uint32_t groupsY = (std::uint32_t(target.height()) + 7u) / 8u;
	commands.push({ Kld::Opcode::DispatchCompute,
					{ .opDispatchCompute = { std::max(groupsX, 1u), std::max(groupsY, 1u), 1u } } });
	recordImageBarrier(commands, target.colorImage().id(), Kld::ResourceState::ShaderWrite,
					   Kld::ResourceState::ShaderRead, Kld::PIPELINE_STAGE_COMPUTE_SHADER,
					   Kld::PIPELINE_STAGE_COMPUTE_SHADER | Kld::PIPELINE_STAGE_FRAGMENT_SHADER,
					   Kld::ACCESS_SHADER_WRITE, Kld::ACCESS_SHADER_READ);
}

Kld::HandleId BloomPass::record(Kld::HandleId scene)
{
	if (!isValid() || factory_ == nullptr) {
		throw std::logic_error("BloomPass: the pass is invalid");
	}
	if (levelCount_ == 0) {
		return 0;
	}
	// Down: the bright pass writes level 0 from the scene, then each level halves the previous one.
	for (std::uint8_t level = 0; level < levelCount_; ++level) {
		const Kld::HandleId source =
			level == 0 ? scene : downPoly_[level - 1].colorImage().id();
		recordLevel(level, level == 0 ? 0 : 1, source, 0);
	}
	// Up: the topmost level is already accumulated; each step below mixes its own level with the
	// upsampled accumulator, which is the same convex pair the CPU reference walks.
	Kld::HandleId accumulator = downPoly_[levelCount_ - 1].colorImage().id();
	for (std::uint8_t level = levelCount_; level-- > 1;) {
		recordLevel(level - 1, 2, accumulator, downPoly_[level - 1].colorImage().id());
		accumulator = upPoly_[level - 1].colorImage().id();
	}
	// The mip chain is the bright contribution only. Add it back to the scene at the configured
	// intensity, in a full-resolution target, so the tonemap sees the complete radiance image.
	{
		CommandBuffer& commands = factory_->commands();
		commands.push({ Kld::Opcode::BindComputePipeline,
			{ .opBindComputePipeline = { combinePipeline_.id() } } });
		commands.push({ Kld::Opcode::BindTexture,
			{ .opBindTexture = { 0, scene, Kld::TextureBindingType::Texture2D } } });
		commands.push({ Kld::Opcode::BindTexture,
			{ .opBindTexture = { 1, accumulator, Kld::TextureBindingType::Texture2D } } });
		commands.push({ Kld::Opcode::BindSampler,
			{ .opBindSampler = { 0, sampler_.id() } } });
		commands.push({ Kld::Opcode::BindUniformBuffer,
			{ .opBindUniformBuffer = { 0, compositeBuffer_.id(), 0,
				static_cast<std::uint32_t>(sizeof(BloomUniforms)) } } });
		composite_.bindStorage(commands, 0, Kld::StorageAccess::WriteOnly);
		const std::uint32_t groupsX = (std::uint32_t(composite_.width()) + 7u) / 8u;
		const std::uint32_t groupsY = (std::uint32_t(composite_.height()) + 7u) / 8u;
		commands.push({ Kld::Opcode::DispatchCompute,
			{ .opDispatchCompute = { std::max(groupsX, 1u), std::max(groupsY, 1u), 1u } } });
		recordImageBarrier(commands, composite_.colorImage().id(),
			Kld::ResourceState::ShaderWrite, Kld::ResourceState::ShaderRead,
			Kld::PIPELINE_STAGE_COMPUTE_SHADER,
			Kld::PIPELINE_STAGE_COMPUTE_SHADER | Kld::PIPELINE_STAGE_FRAGMENT_SHADER,
			Kld::ACCESS_SHADER_WRITE, Kld::ACCESS_SHADER_READ);
	}
	bloomTexture_ = composite_.colorImage().id();
	return bloomTexture_;
}

namespace {

/// @brief The heap block `SmaaPass`'s create command keeps pointers into until submission.
struct AntiAliasLayout {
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

} // namespace

SmaaPass::SmaaPass() = default;
SmaaPass::~SmaaPass() = default;
SmaaPass::SmaaPass(SmaaPass&&) noexcept = default;
SmaaPass& SmaaPass::operator=(SmaaPass&&) noexcept = default;

SmaaPass SmaaPass::create(ResourceFactory& factory, std::uint16_t width, std::uint16_t height,
						  const SmaaSettings& settings, ClipSpaceConventions conventions)
{
	if (width == 0 || height == 0) {
		throw std::invalid_argument("SmaaPass: the source extent is zero");
	}
	SmaaPass pass;
	pass.factory_ = &factory;
	pass.settings_ = settings;
	pass.conventions_ = conventions;
	pass.width_ = width;
	pass.height_ = height;

	auto layout = std::make_shared<AntiAliasLayout>();
	layout->binding.sampledTextures = layout->textures.data();
	layout->binding.sampledTextureCount = 1;
	layout->binding.samplers = layout->samplers.data();
	layout->binding.samplerCount = 1;
	layout->binding.uniformBuffers = layout->uniforms.data();
	layout->binding.uniformBufferCount = 1;
	layout->binding.storageImages = layout->images.data();
	layout->binding.storageImageCount = 1;

	const EmbeddedShader& compute = embeddedShader("smaa.resolve");
	layout->shader = compute.descriptor();
	factory.retain(layout);

	pass.pipeline_ = factory.createComputePipeline("LotteSmaaResolve", &layout->shader,
												&layout->binding);
	pass.sampler_ =
		factory.createSampler(Kld::SamplerFiltering::LINEAR, Kld::SamplerWrapping::CLAMP_TO_EDGE);

	pass.uniformData_ = std::make_shared<Uniforms>();
	pass.uniformData_->texelSize =
		glm::fvec2(1.0f / static_cast<float>(width), 1.0f / static_cast<float>(height));
	pass.uniformData_->threshold = settings.threshold;
	pass.uniformData_->maxBlend = std::clamp(settings.maxBlend, 0.0f, 0.5f);
	pass.uniformData_->flipV = 1.0f;
	pass.uniforms_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
										  Kld::BUFFER_USAGE_UNIFORM, pass.uniformData_.get(),
										  pass.uniformData_);
	return pass;
}

void SmaaPass::record(Kld::HandleId source, Kld::HandleId destination)
{
	if (!isValid() || factory_ == nullptr) {
		throw std::logic_error("SmaaPass: the pass is invalid");
	}
	CommandBuffer& commands = factory_->commands();
	commands.push({ Kld::Opcode::BindComputePipeline,
					{ .opBindComputePipeline = { pipeline_.id() } } });
	commands.push({ Kld::Opcode::BindTexture,
					{ .opBindTexture = { 0, source, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 0, sampler_.id() } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
					{ .opBindUniformBuffer = { 0, uniforms_.id(), 0,
											   static_cast<std::uint32_t>(sizeof(Uniforms)) } } });
	recordBindStorageImage(commands, destination, 0, Kld::StorageAccess::WriteOnly);
	const std::uint32_t groupsX = (width_ + 7u) / 8u;
	const std::uint32_t groupsY = (height_ + 7u) / 8u;
	commands.push({ Kld::Opcode::DispatchCompute,
					{ .opDispatchCompute = { std::max(groupsX, 1u), std::max(groupsY, 1u), 1u } } });
	recordImageBarrier(commands, destination, Kld::ResourceState::ShaderWrite,
					   Kld::ResourceState::ShaderRead, Kld::PIPELINE_STAGE_COMPUTE_SHADER,
					   Kld::PIPELINE_STAGE_COMPUTE_SHADER | Kld::PIPELINE_STAGE_FRAGMENT_SHADER,
					   Kld::ACCESS_SHADER_WRITE, Kld::ACCESS_SHADER_READ);
}

FxaaPass::FxaaPass() = default;
FxaaPass::~FxaaPass() = default;
FxaaPass::FxaaPass(FxaaPass&&) noexcept = default;
FxaaPass& FxaaPass::operator=(FxaaPass&&) noexcept = default;

FxaaPass FxaaPass::create(ResourceFactory& factory, std::uint16_t width, std::uint16_t height,
						  const FxaaSettings& settings, ClipSpaceConventions conventions)
{
	if (width == 0 || height == 0) {
		throw std::invalid_argument("FxaaPass: the source extent is zero");
	}
	FxaaPass pass;
	pass.factory_ = &factory;
	pass.settings_ = settings;
	pass.conventions_ = conventions;
	pass.width_ = width;
	pass.height_ = height;

	auto layout = std::make_shared<AntiAliasLayout>();
	layout->binding.sampledTextures = layout->textures.data();
	layout->binding.sampledTextureCount = 1;
	layout->binding.samplers = layout->samplers.data();
	layout->binding.samplerCount = 1;
	layout->binding.uniformBuffers = layout->uniforms.data();
	layout->binding.uniformBufferCount = 1;
	layout->binding.storageImages = layout->images.data();
	layout->binding.storageImageCount = 1;

	const EmbeddedShader& compute = embeddedShader("fxaa.resolve");
	layout->shader = compute.descriptor();
	factory.retain(layout);

	pass.pipeline_ = factory.createComputePipeline("LotteFxaaResolve", &layout->shader,
												&layout->binding);
	pass.sampler_ =
		factory.createSampler(Kld::SamplerFiltering::LINEAR, Kld::SamplerWrapping::CLAMP_TO_EDGE);

	pass.uniformData_ = std::make_shared<Uniforms>();
	pass.uniformData_->texelSize =
		glm::fvec2(1.0f / static_cast<float>(width), 1.0f / static_cast<float>(height));
	pass.uniformData_->threshold = settings.threshold;
	pass.uniformData_->thresholdMin = settings.thresholdMin;
	pass.uniformData_->maxBlend = std::clamp(settings.maxBlend, 0.0f, 0.5f);
	pass.uniformData_->flipV = 1.0f;
	pass.uniforms_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(Uniforms)),
										  Kld::BUFFER_USAGE_UNIFORM, pass.uniformData_.get(),
										  pass.uniformData_);
	return pass;
}

void FxaaPass::record(Kld::HandleId source, Kld::HandleId destination)
{
	if (!isValid() || factory_ == nullptr) {
		throw std::logic_error("FxaaPass: the pass is invalid");
	}
	CommandBuffer& commands = factory_->commands();
	commands.push({ Kld::Opcode::BindComputePipeline,
					{ .opBindComputePipeline = { pipeline_.id() } } });
	commands.push({ Kld::Opcode::BindTexture,
					{ .opBindTexture = { 0, source, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 0, sampler_.id() } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
					{ .opBindUniformBuffer = { 0, uniforms_.id(), 0,
											   static_cast<std::uint32_t>(sizeof(Uniforms)) } } });
	recordBindStorageImage(commands, destination, 0, Kld::StorageAccess::WriteOnly);
	const std::uint32_t groupsX = (width_ + 7u) / 8u;
	const std::uint32_t groupsY = (height_ + 7u) / 8u;
	commands.push({ Kld::Opcode::DispatchCompute,
					{ .opDispatchCompute = { std::max(groupsX, 1u), std::max(groupsY, 1u), 1u } } });
	recordImageBarrier(commands, destination, Kld::ResourceState::ShaderWrite,
					   Kld::ResourceState::ShaderRead, Kld::PIPELINE_STAGE_COMPUTE_SHADER,
					   Kld::PIPELINE_STAGE_COMPUTE_SHADER | Kld::PIPELINE_STAGE_FRAGMENT_SHADER,
					   Kld::ACCESS_SHADER_WRITE, Kld::ACCESS_SHADER_READ);
}

HdrChain::HdrChain() = default;
HdrChain::~HdrChain() = default;
HdrChain::HdrChain(HdrChain&&) noexcept = default;
HdrChain& HdrChain::operator=(HdrChain&&) noexcept = default;

HdrChain HdrChain::create(ResourceFactory& factory, const HdrChainDescription& description)
{
	if (description.width == 0 || description.height == 0) {
		throw std::invalid_argument("HdrChain: the scene extent is zero");
	}
	HdrChain chain;
	chain.factory_ = &factory;
	chain.description_ = description;
	chain.conventions_ = factory.conventions();

	// The scene keeps radiance linear and above 1: that is the whole point of the HDR target, and
	// `RGBA16F` is a format every Kaldi backend already accepts (§5.7).
	RenderTargetDescription scene;
	scene.width = description.width;
	scene.height = description.height;
	scene.colorFormat = Kld::TextureFormat::RGBA16F;
	scene.depth = true;
	scene.depthFormat = Kld::TextureFormat::DEPTH_COMPONENT24;
	scene.sampleable = true;
	// Attachment 0 is colour, 1 geometric normal, 2 ambient-only, 3 the transmission record and 4
	// the volume attenuation record. The AO and transmission stages are optional but the MRT layout
	// is fixed so the forward shader has one variant.
	scene.extraColorFormats = { Kld::TextureFormat::RGBA16F, Kld::TextureFormat::RGBA16F,
		Kld::TextureFormat::RGBA16F, Kld::TextureFormat::RGBA16F };
	scene.extraClearColors = { glm::fvec4(0.0f), glm::fvec4(0.0f), glm::fvec4(0.0f),
		glm::fvec4(0.0f) };
	chain.scene_ = RenderTarget::create(factory, scene);
	if (description.aoEnabled) {
		RenderTargetDescription ao;
		ao.width = description.width;
		ao.height = description.height;
		ao.colorFormat = Kld::TextureFormat::RGBA16F;
		ao.depth = false;
		ao.sampleable = true;
		chain.ssaoTarget_ = RenderTarget::create(factory, ao);
		chain.ssao_ = SsaoPass::create(factory, chain.conventions_);
	}
	if (description.transmissionEnabled) {
		RenderTargetDescription transmissionSurface;
		transmissionSurface.width = description.width;
		transmissionSurface.height = description.height;
		transmissionSurface.colorFormat = Kld::TextureFormat::RGBA16F;
		transmissionSurface.depth = true;
		transmissionSurface.depthFormat = Kld::TextureFormat::DEPTH_COMPONENT24;
		transmissionSurface.sampleable = true;
		transmissionSurface.extraColorFormats = { Kld::TextureFormat::RGBA16F,
			Kld::TextureFormat::RGBA16F, Kld::TextureFormat::RGBA16F,
			Kld::TextureFormat::RGBA16F };
		transmissionSurface.extraClearColors = { glm::fvec4(0.0f), glm::fvec4(0.0f),
			glm::fvec4(0.0f), glm::fvec4(0.0f) };
		chain.transmissionSurface_ = RenderTarget::create(factory, transmissionSurface);
		RenderTargetDescription transmission;
		transmission.width = description.width;
		transmission.height = description.height;
		transmission.colorFormat = Kld::TextureFormat::RGBA16F;
		transmission.depth = false;
		transmission.sampleable = true;
		chain.transmissionTarget_ = RenderTarget::create(factory, transmission);
		chain.transmission_ = TransmissionPass::create(factory, chain.conventions_);
		// The scene's two-channel Hi-Z chain: recorded once per frame by `recordDepthHierarchy`
		// (a caller with a pre-resolve consumer) or by `resolve` itself before the transmission
		// pass, whose march skips with the farthest channel.
		chain.depthHierarchy_ = DepthHierarchyPass::create(factory, description.width,
			description.height);
	}

	// The display-referred intermediate exists only so the AA pass has a full-resolution, LDR image
	// to read: the tonemap writes it, the resolve samples it, and nothing else touches it.
	RenderTargetDescription ldr;
	ldr.width = description.width;
	ldr.height = description.height;
	ldr.colorFormat = description.outputFormat;
	ldr.depth = false;
	ldr.sampleable = true;
	chain.ldr_ = RenderTarget::create(factory, ldr);

	if (description.fog.enabled) {
		RenderTargetDescription fog;
		fog.width = description.width;
		fog.height = description.height;
		fog.colorFormat = Kld::TextureFormat::RGBA16F;
		fog.depth = false;
		fog.sampleable = true;
		chain.fogTarget_ = RenderTarget::create(factory, fog);
		chain.fog_ = FroxelFogPass::create(factory, chain.conventions_);
	}
	if (description.taa.enabled) {
		chain.taa_ = TaaPass::create(factory, description.width, description.height,
			description.taa, chain.conventions_);
	}
	if (description.wboitEnabled) {
		// The emit targets share the scene depth: a transparent fragment behind opaque geometry
		// is rejected by the hardware depth test with the opaque pass's own projection.
		chain.wboit_ = WboitPass::create(factory, description.width, description.height,
			chain.conventions_, description.wboitLayers,
			chain.scene_.depthImage().id());
	}
	if (description.outlineEnabled) {
		// The selection mask shares the scene depth too, so an occluded part of the selection is
		// not marked and the outline follows only the visible silhouette.
		chain.outline_ = OutlinePass::create(factory, description.width, description.height,
			chain.conventions_, chain.scene_.depthImage().id());
	}
	if (description.dofEnabled) {
		chain.dof_ = DofPass::create(factory, description.width, description.height,
			description.dof, chain.conventions_);
	}
	if (description.bokehEnabled) {
		chain.bokeh_ = BokehDofPass::create(factory, description.width, description.height,
			description.bokeh, chain.conventions_);
	}
	if (description.autoExposure.enabled) {
		chain.autoExposure_ = AutoExposurePass::create(factory, description.width,
			description.height, description.autoExposure, chain.conventions_);
	}
	if (description.motionBlurEnabled) {
		chain.velocity_ = VelocityPass::create(factory, description.width, description.height,
			chain.conventions_);
		chain.motionBlur_ = MotionBlurPass::create(factory, description.width, description.height,
			description.motionBlur, chain.conventions_);
	}
	if (description.lensFlareEnabled) {
		chain.lensFlare_ = LensFlarePass::create(factory, description.width, description.height,
			description.lensFlare, chain.conventions_);
	}
	chain.bloom_ = BloomPass::create(factory, description.width, description.height,
									 description.bloom);
	chain.grade_ = ColorGradingPass::create(factory, chain.conventions_);
	chain.smaa_ = SmaaPass::create(factory, description.width, description.height,
								   description.smaa, chain.conventions_);
	chain.fxaa_ = FxaaPass::create(factory, description.width, description.height,
								   description.fxaa, chain.conventions_);
	return chain;
}

void HdrChain::resolve(const GradeSettings& grade, const RenderTarget& output, Kld::HandleId lut,
	const glm::mat4& inverseViewProjection, const glm::vec3& cameraPosition,
	const glm::mat4& previousViewProjection, Kld::HandleId velocityTexture, float deltaSeconds,
	std::span<const ScreenFlare> screenFlares)
{
	if (!isValid() || factory_ == nullptr) {
		throw std::logic_error("HdrChain: the chain is invalid");
	}
	if (!output.isValid()) {
		throw std::logic_error("HdrChain: the output target is invalid");
	}

	// 0. Optional depth-only AO. Its output is the colour the rest of the chain consumes; the
	// scene target itself stays untouched because a pass may not sample the image it writes.
	Kld::HandleId sceneColour = scene_.colorImage().id();
	if (description_.aoEnabled && ssao_.isValid() && ssaoTarget_.isValid()
		&& inverseViewProjection != glm::mat4(1.0f)) {
		ssao_.record(scene_.colorImage().id(), scene_.depthImage().id(),
			scene_.colorImage(1).id(), scene_.colorImage(2).id(), inverseViewProjection,
			description_.ao, ssaoTarget_.width(), ssaoTarget_.height(),
			ssaoTarget_.colorImage().id());
		sceneColour = ssaoTarget_.colorImage().id();
	}

	// 0b. Optional bounded screen-space transmission/refraction resolve. It reads the scene
	// colour, depth, geometric normal and the two forward MRT records and writes a separate
	// resolved scene-colour target (a pass may not sample the image it writes).
	if (description_.transmissionEnabled && transmission_.isValid() && transmissionTarget_.isValid()) {
		// The Hi-Z chain: a caller that recorded it early (`recordDepthHierarchy`, for a pass
		// ahead of this resolve) has already published it; otherwise build it from the scene
		// depth now. Either way the transmission pass reads the farthest channel.
		if (depthHierarchy_.isValid() && !depthHierarchyRecorded_) {
			depthHierarchy_.record(scene_.depthImage().id());
		}
		const Kld::HandleId hierarchy =
			depthHierarchy_.isValid() ? depthHierarchy_.farthestImageHandle() : 0u;
		const std::uint32_t hierarchyLevels =
			depthHierarchy_.isValid() ? depthHierarchy_.levelCount() : 0u;
		transmission_.record(scene_.colorImage().id(), scene_.depthImage().id(),
			transmissionSurface_.colorImage().id(),
			transmissionSurface_.depthImage().id(),
			transmissionSurface_.colorImage(1).id(),
			transmissionSurface_.colorImage(3).id(),
			transmissionSurface_.colorImage(4).id(),
			inverseViewProjection, cameraPosition,
			description_.transmission, transmissionTarget_.width(),
			transmissionTarget_.height(), transmissionTarget_.colorImage().id(),
			hierarchy, hierarchyLevels);
		depthHierarchyRecorded_ = false;
		sceneColour = transmissionTarget_.colorImage().id();
	}

	// 0b1. Optional weighted-blended OIT resolve. The caller fills the pass-owned accumulation
	// and revealage targets with transparent draws; this composites them over the opaque scene.
	if (description_.wboitEnabled && wboit_.isValid()) {
		wboit_.record(sceneColour);
		sceneColour = wboit_.resultImage();
	}

	// 0b2. Optional bounded fog composite. It writes a separate scene target so the pass never
	// samples the image it writes; the fogged colour feeds TAA and bloom.
	if (description_.fog.enabled && fog_.isValid() && fogTarget_.isValid()) {
		fog_.record(sceneColour, scene_.depthImage().id(), inverseViewProjection,
			cameraPosition, description_.fog, fogTarget_.width(), fogTarget_.height(),
			fogTarget_.colorImage().id());
		sceneColour = fogTarget_.colorImage().id();
	}

	// 0c. Optional temporal resolve. It sits before bloom so hashed-alpha and stochastic
	// screen-space noise are filtered before the bright pass sees them.
	if (description_.taa.enabled && taa_.isValid()) {
		taa_.record(sceneColour, scene_.depthImage().id(), inverseViewProjection,
			previousViewProjection);
		sceneColour = taa_.resultImage();
	}
	if (description_.dofEnabled && dof_.isValid()) {
		dof_.record(sceneColour, scene_.depthImage().id());
		sceneColour = dof_.resultImage();
	}
	if (description_.bokehEnabled && bokeh_.isValid()) {
		bokeh_.record(sceneColour, scene_.depthImage().id());
		sceneColour = bokeh_.resultImage();
	}
	// 0c1. Optional motion blur. The velocity texture is the caller's when one is supplied;
	//      otherwise the chain produces it from the scene depth and the previous view-projection
	//      (`VelocityPass`), and skips the stage on a first frame (identity previous projection)
	//      rather than reprojecting through it.
	Kld::HandleId velocityImage = velocityTexture;
	if (description_.motionBlurEnabled && velocityImage == 0 && velocity_.isValid()
			&& previousViewProjection != glm::mat4(1.0f)) {
		velocity_.record(scene_.depthImage().id(), inverseViewProjection, previousViewProjection);
		velocityImage = velocity_.resultImage();
	}
	if (description_.motionBlurEnabled && motionBlur_.isValid() && velocityImage != 0) {
		motionBlur_.record(sceneColour, velocityImage);
		sceneColour = motionBlur_.resultImage();
	}

	// 0d. Optional histogram auto exposure. It measures the final pre-bloom colour and the grading
	//     pass multiplies the derived exposure into `GradeSettings::exposure`; the scene image
	//     itself is untouched.
	if (description_.autoExposure.enabled && autoExposure_.isValid()) {
		autoExposure_.record(sceneColour, deltaSeconds);
	}
	const Kld::HandleId exposureImage =
		description_.autoExposure.enabled && autoExposure_.isValid()
		? autoExposure_.exposureImage()
		: Kld::HandleId(0);

	// 0d0. Optional selection outline. The mask pass depth-tested the selected geometry against
	//      the scene depth, so the mask holds only its visible fragments; the composite tints the
	//      mask's inner silhouette boundary over the scene colour. It runs after the exposure
	//      measurement, so selecting an object never moves the exposure adaptation.
	if (description_.outlineEnabled && outline_.isValid()) {
		outline_.record(sceneColour, description_.outline);
		sceneColour = outline_.resultImage();
	}

	// 0d1. Optional image-space lens flare. It runs after the exposure measurement - a flare is an
	//      optical artifact and must not move the exposure - and before bloom, so the bright pass
	//      sees the flare layer like any other radiance.
	if (description_.lensFlareEnabled && lensFlare_.isValid() && !screenFlares.empty()) {
		lensFlare_.setFlares(screenFlares);
		lensFlare_.record(sceneColour);
		sceneColour = lensFlare_.resultImage();
	}

	// 1. Bloom, from the (possibly AO-modulated, transmission-resolved and temporally resolved)
	//    scene colour image.
	//    Every level is its own pass, so the chain is a graph of passes rather than one shader -
	//    which is what `buildPlan` describes.
	const Kld::HandleId bloom = bloom_.record(sceneColour);

	// 2. Tonemap + exposure + the CLUT as a compute dispatch. With no AA selected the composite
	//    writes the caller's target directly; otherwise it writes the LDR intermediate.
	if (description_.antialias == AntialiasMode::None) {
		grade_.record(bloom, grade, output.colorImage().id(), output.width(), output.height(),
				lut, exposureImage);
		return;
	}
	grade_.record(bloom, grade, ldr_.colorImage().id(), ldr_.width(), ldr_.height(), lut,
			exposureImage);

	// 3. The selected AA resolve, dispatched into the caller's target.
	if (description_.antialias == AntialiasMode::Fxaa)
		fxaa_.record(ldr_.colorImage().id(), output.colorImage().id());
	else
		smaa_.record(ldr_.colorImage().id(), output.colorImage().id());
}

void HdrChain::recordDepthHierarchy(Kld::HandleId sceneDepth)
{
	if (!depthHierarchy_.isValid() || sceneDepth == 0u) {
		return;
	}
	depthHierarchy_.record(sceneDepth);
	depthHierarchyRecorded_ = true;
}

void HdrChain::recordExposureReadback(CommandBuffer& commands, Kld::ImageReadbackCallback callback,
		void* userData) const
{
	if (callback == nullptr || !description_.autoExposure.enabled || !autoExposure_.isValid()) {
		return;
	}
	autoExposure_.recordReadback(commands, callback, userData);
}

void HdrChain::buildPlan(LinearFrameGraph& graph) const
{
	graph.reset();
	const std::uint32_t bytesPerRGBA16 = 8;
	const std::uint32_t bytesPerRGBA8 = 4;
	const std::uint32_t sceneBytes =
		std::uint32_t(description_.width) * description_.height * bytesPerRGBA16;
	const std::uint32_t levelBytes = std::uint32_t(std::max<std::uint16_t>(1, description_.width / 2))
									 * std::max<std::uint16_t>(1, description_.height / 2)
									 * bytesPerRGBA16;
	const std::uint32_t ldrBytes =
		std::uint32_t(description_.width) * description_.height * bytesPerRGBA8;

	FrameGraphResourceDesc scene;
	scene.name = "scene";
	scene.kind = FrameGraphResourceKind::RenderTarget;
	scene.bytes = sceneBytes;
	const FrameGraphResourceId sceneId = graph.declareResource(scene);

	FrameGraphResourceDesc bloomResource;
	bloomResource.name = "bloom";
	bloomResource.kind = FrameGraphResourceKind::Texture;
	bloomResource.bytes = levelBytes;
	const FrameGraphResourceId bloomId = graph.declareResource(bloomResource);

	const bool hasAntialias = description_.antialias != AntialiasMode::None;
	FrameGraphResourceId ldrId {};
	if (hasAntialias) {
		FrameGraphResourceDesc ldr;
		ldr.name = "ldr";
		ldr.kind = FrameGraphResourceKind::RenderTarget;
		ldr.bytes = ldrBytes;
		ldrId = graph.declareResource(ldr);
	}

	FrameGraphResourceDesc output;
	output.name = "output";
	output.kind = FrameGraphResourceKind::RenderTarget;
	output.bytes = ldrBytes;
	output.external = true;
	const FrameGraphResourceId outputId = graph.declareResource(output);

	FrameGraphPassDesc scenePass;
	scenePass.name = "scene";
	scenePass.writes = { sceneId };
	graph.addPass(scenePass);

	FrameGraphResourceId transmissionId = sceneId;
	if (description_.transmissionEnabled) {
		// The scene's two-channel Hi-Z chain: the transmission march skips with its farthest
		// channel (bytes: the two R32F chains at level 0, one per channel).
		FrameGraphResourceDesc hierarchy;
		hierarchy.name = "depthHierarchy";
		hierarchy.kind = FrameGraphResourceKind::Texture;
		hierarchy.bytes = std::uint32_t(description_.width) * description_.height * 4u * 2u;
		const FrameGraphResourceId hierarchyId = graph.declareResource(hierarchy);
		FrameGraphPassDesc hierarchyPass;
		hierarchyPass.name = "depthHierarchy";
		hierarchyPass.reads = { sceneId };
		hierarchyPass.writes = { hierarchyId };
		hierarchyPass.queue = FrameGraphQueue::Compute;
		graph.addPass(hierarchyPass);
		FrameGraphResourceDesc transmission;
		transmission.name = "transmission";
		transmission.kind = FrameGraphResourceKind::RenderTarget;
		transmission.bytes = sceneBytes;
		transmissionId = graph.declareResource(transmission);
		FrameGraphPassDesc transmissionPass;
		transmissionPass.name = "transmission";
		transmissionPass.reads = { sceneId, hierarchyId };
		transmissionPass.writes = { transmissionId };
		graph.addPass(transmissionPass);
	}

	FrameGraphResourceId sceneColourId = transmissionId;
	if (description_.wboitEnabled) {
		FrameGraphResourceDesc wboit;
		wboit.name = "wboit";
		wboit.kind = FrameGraphResourceKind::RenderTarget;
		wboit.bytes = sceneBytes;
		const FrameGraphResourceId wboitId = graph.declareResource(wboit);
		FrameGraphPassDesc wboitPass;
		wboitPass.name = "wboit";
		wboitPass.reads = { sceneColourId };
		wboitPass.writes = { wboitId };
		graph.addPass(wboitPass);
		sceneColourId = wboitId;
	}
	if (description_.fog.enabled) {
		FrameGraphResourceDesc fog;
		fog.name = "fog";
		fog.kind = FrameGraphResourceKind::RenderTarget;
		fog.bytes = sceneBytes;
		const FrameGraphResourceId fogId = graph.declareResource(fog);
		FrameGraphPassDesc fogPass;
		fogPass.name = "fog";
		fogPass.reads = { sceneColourId };
		fogPass.writes = { fogId };
		graph.addPass(fogPass);
		sceneColourId = fogId;
	}

	FrameGraphResourceId bloomInputId = sceneColourId;
	if (description_.taa.enabled) {
		FrameGraphResourceDesc taa;
		taa.name = "taa";
		taa.kind = FrameGraphResourceKind::RenderTarget;
		taa.bytes = sceneBytes;
		const FrameGraphResourceId taaId = graph.declareResource(taa);
		FrameGraphPassDesc taaPass;
		taaPass.name = "taa";
		taaPass.reads = { sceneColourId };
		taaPass.writes = { taaId };
		graph.addPass(taaPass);
		bloomInputId = taaId;
	}
	if (description_.dofEnabled) {
		FrameGraphResourceDesc dof;
		dof.name = "dof";
		dof.kind = FrameGraphResourceKind::RenderTarget;
		dof.bytes = sceneBytes;
		const FrameGraphResourceId dofId = graph.declareResource(dof);
		FrameGraphPassDesc dofPass;
		dofPass.name = "dof";
		dofPass.reads = { bloomInputId };
		dofPass.writes = { dofId };
		graph.addPass(dofPass);
		bloomInputId = dofId;
	}
	if (description_.bokehEnabled) {
		FrameGraphResourceDesc bokeh;
		bokeh.name = "bokeh";
		bokeh.kind = FrameGraphResourceKind::RenderTarget;
		bokeh.bytes = sceneBytes;
		const FrameGraphResourceId bokehId = graph.declareResource(bokeh);
		FrameGraphPassDesc bokehPass;
		bokehPass.name = "bokeh";
		bokehPass.reads = { bloomInputId };
		bokehPass.writes = { bokehId };
		graph.addPass(bokehPass);
		bloomInputId = bokehId;
	}
	if (description_.motionBlurEnabled) {
		FrameGraphResourceDesc velocity;
		velocity.name = "velocity";
		velocity.kind = FrameGraphResourceKind::RenderTarget;
		velocity.bytes = std::uint32_t(description_.width) * description_.height * 4u;
		const FrameGraphResourceId velocityId = graph.declareResource(velocity);
		FrameGraphPassDesc velocityPass;
		velocityPass.name = "velocity";
		velocityPass.queue = FrameGraphQueue::Compute;
		velocityPass.reads = { sceneId };
		velocityPass.writes = { velocityId };
		graph.addPass(velocityPass);
		FrameGraphResourceDesc motionBlur;
		motionBlur.name = "motionblur";
		motionBlur.kind = FrameGraphResourceKind::RenderTarget;
		motionBlur.bytes = sceneBytes;
		const FrameGraphResourceId motionBlurId = graph.declareResource(motionBlur);
		FrameGraphPassDesc motionBlurPass;
		motionBlurPass.name = "motionblur";
		motionBlurPass.reads = { bloomInputId };
		motionBlurPass.writes = { motionBlurId };
		graph.addPass(motionBlurPass);
		bloomInputId = motionBlurId;
	}

	FrameGraphResourceId exposureId {};
	if (description_.autoExposure.enabled) {
		const ExposureHistogramShape histogramShape = exposureHistogramShape(
			description_.width, description_.height, description_.autoExposure);
		FrameGraphResourceDesc histogram;
		histogram.name = "exposureHistogram";
		histogram.kind = FrameGraphResourceKind::Buffer;
		histogram.bytes = histogramShape.tileBufferBytes();
		const FrameGraphResourceId histogramId = graph.declareResource(histogram);
		FrameGraphResourceDesc exposure;
		exposure.name = "exposure";
		exposure.kind = FrameGraphResourceKind::Texture;
		exposure.bytes = 16;
		exposureId = graph.declareResource(exposure);
		FrameGraphPassDesc histogramPass;
		histogramPass.name = "exposure.histogram";
		histogramPass.queue = FrameGraphQueue::Compute;
		histogramPass.reads = { bloomInputId };
		histogramPass.writes = { histogramId };
		graph.addPass(histogramPass);
		FrameGraphPassDesc adaptPass;
		adaptPass.name = "exposure.adapt";
		adaptPass.queue = FrameGraphQueue::Compute;
		adaptPass.reads = { histogramId };
		adaptPass.writes = { exposureId };
		graph.addPass(adaptPass);
	}

	if (description_.outlineEnabled) {
		FrameGraphResourceDesc outline;
		outline.name = "outline";
		outline.kind = FrameGraphResourceKind::RenderTarget;
		outline.bytes = sceneBytes;
		const FrameGraphResourceId outlineId = graph.declareResource(outline);
		FrameGraphPassDesc outlinePass;
		outlinePass.name = "outline";
		outlinePass.reads = { bloomInputId };
		outlinePass.writes = { outlineId };
		graph.addPass(outlinePass);
		bloomInputId = outlineId;
	}

	if (description_.lensFlareEnabled) {
		FrameGraphResourceDesc lensFlare;
		lensFlare.name = "lensflare";
		lensFlare.kind = FrameGraphResourceKind::RenderTarget;
		lensFlare.bytes = sceneBytes;
		const FrameGraphResourceId lensFlareId = graph.declareResource(lensFlare);
		FrameGraphPassDesc lensFlarePass;
		lensFlarePass.name = "lensflare";
		lensFlarePass.reads = { bloomInputId };
		lensFlarePass.writes = { lensFlareId };
		graph.addPass(lensFlarePass);
		bloomInputId = lensFlareId;
	}

	FrameGraphPassDesc bloomPass;
	bloomPass.name = "bloom";
	bloomPass.reads = { bloomInputId };
	bloomPass.writes = { bloomId };
	graph.addPass(bloomPass);

	FrameGraphPassDesc tonemapPass;
	tonemapPass.name = "tonemap";
	tonemapPass.reads = { bloomId };
	if (description_.autoExposure.enabled) {
		tonemapPass.reads.push_back(exposureId);
	}
	tonemapPass.writes = { hasAntialias ? ldrId : outputId };
	if (!hasAntialias)
		tonemapPass.sideEffects = true;
	graph.addPass(tonemapPass);

	if (hasAntialias) {
		FrameGraphPassDesc aaPass;
		aaPass.name = description_.antialias == AntialiasMode::Fxaa ? "fxaa" : "smaa";
		aaPass.reads = { ldrId };
		aaPass.writes = { outputId };
		// The resolve writes what is presented, so it is a cull root even before the caller names
		// an external resource it does not own.
		aaPass.sideEffects = true;
		graph.addPass(aaPass);
	}

	graph.compile();
}

} // namespace Gfx
} // namespace Lotte

