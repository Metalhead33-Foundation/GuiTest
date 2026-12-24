#include <Lotte/GFX/LteAutoExposure.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <stdexcept>
#include <utility>

namespace Lotte {
namespace Gfx {
namespace {

/// @brief Width of the histogram's log2 range, floored so the formulas never divide by zero.
float exposureLogRange(const ExposureSettings& settings) noexcept
{
	return std::max(settings.maxLogLuminance - settings.minLogLuminance, 1e-4f);
}

/// @brief Heap layout block: the create op keeps pointers into it until submission.
struct PipelineBundle {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::SampledTextureBindingLayout, 1> textures { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
	} };
	std::array<Kld::SamplerBindingLayout, 1> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::UniformBufferBindingLayout, 1> uniforms { {
		Kld::UniformBufferBindingLayout { 0, 48, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::StorageBufferBindingLayout, 1> buffers { {
		Kld::StorageBufferBindingLayout { 0, 0, Kld::StorageAccess::ReadWrite,
			Kld::ShaderStage::Compute },
	} };
	std::array<Kld::StorageImageBindingLayout, 1> images { {
		Kld::StorageImageBindingLayout { 0, Kld::StorageAccess::WriteOnly,
			Kld::ShaderStage::Compute, 1 },
	} };
	Kld::PipelineBindingLayout binding {};
};

Lotte::ComputePipeline makePipeline(ResourceFactory& factory, const char* shaderName,
		const char* debugName, std::uint32_t storageBytes, Kld::StorageAccess bufferAccess,
		bool hasStorageImage)
{
	auto bundle = std::make_shared<PipelineBundle>();
	bundle->shader = embeddedShader(shaderName).descriptor();
	bundle->buffers[0].size = storageBytes;
	bundle->buffers[0].access = bufferAccess;
	bundle->binding.sampledTextures = bundle->textures.data();
	bundle->binding.sampledTextureCount = 1;
	bundle->binding.samplers = bundle->samplers.data();
	bundle->binding.samplerCount = 1;
	bundle->binding.uniformBuffers = bundle->uniforms.data();
	bundle->binding.uniformBufferCount = 1;
	bundle->binding.storageBuffers = bundle->buffers.data();
	bundle->binding.storageBufferCount = 1;
	bundle->binding.storageImages = hasStorageImage ? bundle->images.data() : nullptr;
	bundle->binding.storageImageCount = hasStorageImage ? 1u : 0u;
	factory.retain(bundle);
	return factory.createComputePipeline(debugName, &bundle->shader, &bundle->binding);
}

} // namespace

std::uint32_t luminanceBin(const glm::fvec3& rgb, const ExposureSettings& settings) noexcept
{
	const std::uint32_t bins = exposureBinCount(settings);
	const float luma = Elv::Util::rec709Luminance(rgb);
	if (!std::isfinite(luma) || luma <= 0.0f) {
		return 0u;
	}
	const float minLog = settings.minLogLuminance;
	const float v = std::clamp(
		(std::log2(std::max(luma, 1e-6f)) - minLog) / exposureLogRange(settings), 0.0f, 1.0f);
	if (v >= 1.0f) {
		return bins - 1u;
	}
	return std::min(1u + static_cast<std::uint32_t>(v * float(bins - 2u)), bins - 1u);
}

std::vector<std::uint32_t> buildExposureHistogram(std::span<const glm::fvec3> colours,
		const ExposureSettings& settings)
{
	std::vector<std::uint32_t> histogram(exposureBinCount(settings), 0u);
	for (const glm::fvec3& colour : colours) {
		++histogram[luminanceBin(colour, settings)];
	}
	return histogram;
}

std::vector<std::uint32_t> exposureHistogramForImage(std::span<const glm::fvec3> hdr,
		std::uint32_t width, std::uint32_t height, const ExposureSettings& settings)
{
	if (width == 0 || height == 0 || hdr.size() < std::size_t(width) * height) {
		return {};
	}
	return buildExposureHistogram(hdr.first(std::size_t(width) * height), settings);
}

float weightedLogAverageLuminance(std::span<const std::uint32_t> histogram,
		const ExposureSettings& settings) noexcept
{
	const std::uint32_t bins = exposureBinCount(settings);
	if (histogram.empty()) {
		return 0.0f;
	}
	float pixels = 0.0f;
	float excluded = 0.0f;
	float weighted = 0.0f;
	for (std::uint32_t bin = 0; bin < bins; ++bin) {
		const float count = bin < histogram.size() ? float(histogram[bin]) : 0.0f;
		pixels += count;
		weighted += count * float(bin);
		if (bin == 0u) {
			excluded = count;
		}
	}
	if (!(pixels > 0.0f) || pixels <= excluded) {
		return 0.0f;
	}
	const float averageBin = weighted / std::max(pixels - excluded, 1.0f);
	const float logAverage =
		(averageBin - 1.0f) / float(bins - 2u) * exposureLogRange(settings)
		+ settings.minLogLuminance;
	return std::exp2(logAverage);
}

float adaptExposure(float previousLuminance, float newLuminance, float dtSeconds,
		float tau) noexcept
{
	const float adapted =
		Elv::Util::exponentialSmooth(previousLuminance, newLuminance, dtSeconds, tau);
	return std::max(std::isfinite(adapted) ? adapted : newLuminance, 1e-6f);
}

float exposureForLuminance(float luminance, const ExposureSettings& settings) noexcept
{
	const float target = std::max(settings.targetLuminance, 1e-6f);
	const float scale = std::max(settings.exposureScale, 0.0f);
	return scale * target / std::max(luminance, 1e-6f);
}

float ev100Luminance(float ev100) noexcept
{
	// The clamp keeps `exp2` inside the float range for absurd EV values; +-100 EV is already far
	// beyond any scene (EV 100 is 10^25 nits).
	return std::exp2(std::clamp(ev100, -100.0f, 100.0f) - 3.0f);
}

float ev100ForLuminance(float luminance) noexcept
{
	if (!std::isfinite(luminance) || luminance <= 0.0f) {
		return 0.0f;
	}
	return std::log2(luminance) + 3.0f;
}

float exposureForEv100(float ev100, const ExposureSettings& settings) noexcept
{
	return exposureForLuminance(ev100Luminance(ev100), settings);
}

float ev100HistogramRange(ExposureSettings& settings, float minEv100, float maxEv100) noexcept
{
	settings.minLogLuminance = minEv100 - 3.0f;
	settings.maxLogLuminance = maxEv100 - 3.0f;
	return settings.maxLogLuminance - settings.minLogLuminance;
}

ExposureState decodeExposureReadback(const void* data, std::uint32_t size) noexcept
{
	ExposureState state;
	if (data == nullptr || size < 2u * static_cast<std::uint32_t>(sizeof(float))) {
		return state;
	}
	const float* values = static_cast<const float*>(data);
	if (!std::isfinite(values[0]) || !std::isfinite(values[1])) {
		return state;
	}
	state.luminance = values[0];
	state.exposure = values[1];
	state.ev100 = ev100ForLuminance(values[0]);
	state.valid = true;
	return state;
}

struct AutoExposurePass::HistogramUniforms {
	/// @brief x/y one source texel, z/w source size.
	glm::fvec4 sourceRect { 1.0f, 1.0f, 1.0f, 1.0f };
	/// @brief x minLog, y maxLog, z half-res texels per thread (tileEdge / 8), w reserved.
	glm::fvec4 range { -8.0f, 4.0f, 2.0f, 0.0f };
	/// @brief x bins, y tilesX, z tilesY, w reserved.
	glm::uvec4 counts { 256u, 1u, 1u, 0u };
};

struct AutoExposurePass::AdaptUniforms {
	/// @brief x minLog, y maxLog, z delta seconds, w tau.
	glm::fvec4 range { -8.0f, 4.0f, 0.0f, 1.0f };
	/// @brief x targetLuminance, y exposureScale, z reset flag, w reserved.
	glm::fvec4 calibration { 0.18f, 1.0f, 1.0f, 0.0f };
	/// @brief x bins, y tileCount, z/w reserved.
	glm::uvec4 counts { 256u, 1u, 0u, 0u };
};

AutoExposurePass::AutoExposurePass() = default;
AutoExposurePass::~AutoExposurePass() = default;
AutoExposurePass::AutoExposurePass(AutoExposurePass&&) noexcept = default;
AutoExposurePass& AutoExposurePass::operator=(AutoExposurePass&&) noexcept = default;

AutoExposurePass AutoExposurePass::create(ResourceFactory& factory, std::uint16_t width,
		std::uint16_t height, const ExposureSettings& settings, ClipSpaceConventions conventions)
{
	if (width == 0 || height == 0) {
		throw std::invalid_argument("AutoExposurePass: the source extent is zero");
	}
	static_assert(sizeof(HistogramUniforms) == 48,
		"the histogram block must stay one 48-byte uniform block");
	static_assert(sizeof(AdaptUniforms) == 48,
		"the adapt block must stay one 48-byte uniform block");
	AutoExposurePass pass;
	pass.factory_ = &factory;
	pass.settings_ = settings;
	pass.conventions_ = conventions;
	pass.shape_ = exposureHistogramShape(width, height, settings);
	const std::uint32_t tileBytes = pass.shape_.tileBufferBytes();

	pass.histogramPipeline_ = makePipeline(factory, "exposure_histogram.comp",
		"LotteExposureHistogram", tileBytes, Kld::StorageAccess::ReadWrite, false);
	pass.adaptPipeline_ = makePipeline(factory, "exposure_adapt.comp", "LotteExposureAdapt",
		tileBytes, Kld::StorageAccess::ReadOnly, true);
	pass.sampler_ =
		factory.createSampler(Kld::SamplerFiltering::LINEAR, Kld::SamplerWrapping::CLAMP_TO_EDGE);
	pass.tileHistograms_ = factory.createBuffer(tileBytes, Kld::BUFFER_USAGE_STORAGE);

	StorageTargetDescription state;
	state.width = 1;
	state.height = 1;
	state.format = Kld::TextureFormat::RGBA32F;
	state.mipLevels = 1;
	StorageTarget first = StorageTarget::create(factory, state);
	StorageTarget second = StorageTarget::create(factory, state);
	pass.exposure_ = PingPong<StorageTarget>(std::move(first), std::move(second));

	pass.histogramData_ = std::make_shared<HistogramUniforms>();
	pass.histogramData_->sourceRect = glm::fvec4(1.0f / float(width), 1.0f / float(height),
		float(width), float(height));
	pass.histogramData_->range = glm::fvec4(settings.minLogLuminance, settings.maxLogLuminance,
		float(pass.shape_.tileEdge / 8u), 0.0f);
	pass.histogramData_->counts =
		glm::uvec4(pass.shape_.bins, pass.shape_.tilesX, pass.shape_.tilesY, 0u);
	pass.histogramUniforms_ = factory.createBuffer(
		static_cast<std::uint32_t>(sizeof(HistogramUniforms)), Kld::BUFFER_USAGE_UNIFORM,
		pass.histogramData_.get(), pass.histogramData_);

	pass.adaptData_ = std::make_shared<AdaptUniforms>();
	pass.adaptData_->range = glm::fvec4(settings.minLogLuminance, settings.maxLogLuminance,
		0.0f, settings.tau);
	pass.adaptData_->calibration =
		glm::fvec4(settings.targetLuminance, settings.exposureScale, 1.0f, 0.0f);
	pass.adaptData_->counts = glm::uvec4(pass.shape_.bins, pass.shape_.tileCount(), 0u, 0u);
	pass.adaptUniforms_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(AdaptUniforms)),
		Kld::BUFFER_USAGE_UNIFORM, pass.adaptData_.get(), pass.adaptData_);
	return pass;
}

bool AutoExposurePass::isValid() const noexcept
{
	return histogramPipeline_.id() != 0 && adaptPipeline_.id() != 0
		&& tileHistograms_.id() != 0 && exposure_.read().isValid()
		&& exposure_.write().isValid();
}

void AutoExposurePass::record(Kld::HandleId sourceImage, float deltaSeconds)
{
	if (!isValid() || factory_ == nullptr) {
		throw std::logic_error("AutoExposurePass: the pass is invalid");
	}
	const std::uint32_t tileBytes = shape_.tileBufferBytes();
	adaptData_->range = glm::fvec4(settings_.minLogLuminance, settings_.maxLogLuminance,
		std::max(deltaSeconds, 0.0f), settings_.tau);
	adaptData_->calibration = glm::fvec4(settings_.targetLuminance, settings_.exposureScale,
		resetPending_ ? 1.0f : 0.0f, 0.0f);
	adaptUniforms_.update(0, static_cast<std::uint32_t>(sizeof(AdaptUniforms)),
		adaptData_.get());

	CommandBuffer& commands = factory_->commands();
	// 1. One 8x8 group per tile writes that tile's histogram into the tile buffer.
	commands.push({ Kld::Opcode::BindComputePipeline,
		{ .opBindComputePipeline = { histogramPipeline_.id() } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 0, sourceImage, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 0, sampler_.id() } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
		{ .opBindUniformBuffer = { 0, histogramUniforms_.id(), 0,
			static_cast<std::uint32_t>(sizeof(HistogramUniforms)) } } });
	tileHistograms_.bindStorage(0, 0, tileBytes, Kld::StorageAccess::ReadWrite);
	commands.push({ Kld::Opcode::DispatchCompute,
		{ .opDispatchCompute = { std::max(shape_.tilesX, 1u), std::max(shape_.tilesY, 1u),
			1u } } });
	tileHistograms_.barrier(0, tileBytes, Kld::PIPELINE_STAGE_COMPUTE_SHADER,
		Kld::PIPELINE_STAGE_COMPUTE_SHADER, Kld::ACCESS_SHADER_WRITE,
		Kld::ACCESS_SHADER_READ);

	// 2. One 256-thread group merges the tiles, adapts the luminance and writes the 1x1 state.
	commands.push({ Kld::Opcode::BindComputePipeline,
		{ .opBindComputePipeline = { adaptPipeline_.id() } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 0, exposure_.read().imageHandle(),
			Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 0, sampler_.id() } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
		{ .opBindUniformBuffer = { 0, adaptUniforms_.id(), 0,
			static_cast<std::uint32_t>(sizeof(AdaptUniforms)) } } });
	tileHistograms_.bindStorage(0, 0, tileBytes, Kld::StorageAccess::ReadOnly);
	exposure_.write().bindStorage(0, Kld::StorageAccess::WriteOnly);
	commands.push({ Kld::Opcode::DispatchCompute,
		{ .opDispatchCompute = { 1u, 1u, 1u } } });
	recordImageBarrier(commands, exposure_.write().imageHandle(),
		Kld::ResourceState::ShaderWrite, Kld::ResourceState::ShaderRead,
		Kld::PIPELINE_STAGE_COMPUTE_SHADER,
		Kld::PIPELINE_STAGE_COMPUTE_SHADER | Kld::PIPELINE_STAGE_FRAGMENT_SHADER,
		Kld::ACCESS_SHADER_WRITE, Kld::ACCESS_SHADER_READ);
	exposure_.swap();
	resetPending_ = false;
}

void AutoExposurePass::recordReadback(CommandBuffer& commands,
		Kld::ImageReadbackCallback callback, void* userData) const
{
	if (callback == nullptr || !isValid()) {
		return;
	}
	commands.push({ Kld::Opcode::ReadImage2D, { .opReadImage2D = {
		exposure_.read().imageHandle(), 0u, 0u, 0u, 0u, 1u, 1u, callback, userData } } });
}

} // namespace Gfx
} // namespace Lotte
