#include <Lotte/GFX/LteDualKawase.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Elvavena/Util/Math/ElvInterpolation.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace Lotte {
namespace Gfx {
namespace {

/// @brief Minimum sample distance; keeps the offsets non-degenerate when a caller passes zero.
constexpr float kMinimumSampleDistance = 1e-3f;

float resolveSampleDistance(float value) noexcept
{
	if (!(value > 0.0f)) {
		return kMinimumSampleDistance;
	}
	return value;
}

/// @brief Bilinear fetch with the clamped edge rule, in UV space over a row-major image.
glm::fvec3 sampleBilinearAt(std::span<const glm::fvec3> texels, std::uint32_t width,
		std::uint32_t height, float u, float v) noexcept
{
	// `bilinearSample` numbers texel centres by integer coordinates; a UV maps to
	// `u * width - 0.5`, so a target texel centre `(x + 0.5) / targetWidth` lands on the
	// matching source position - the arithmetic the shader's clamp sampler performs.
	return Elv::Util::bilinearSample(std::span<const glm::fvec3>(texels), width, height,
			u * float(width) - 0.5f, v * float(height) - 0.5f);
}

std::vector<glm::fvec3> downLevel(std::span<const glm::fvec3> source, std::uint32_t width,
		std::uint32_t height, std::uint32_t targetWidth, std::uint32_t targetHeight,
		float distance)
{
	std::vector<glm::fvec3> result(std::size_t(targetWidth) * targetHeight, glm::fvec3(0.0f));
	if (targetWidth == 0 || targetHeight == 0) {
		return result;
	}
	const float invWidth = 1.0f / float(targetWidth);
	const float invHeight = 1.0f / float(targetHeight);
	const float dx = invWidth * distance * 0.5f;
	const float dy = invHeight * distance * 0.5f;
	for (std::uint32_t y = 0; y < targetHeight; ++y) {
		const float v = (float(y) + 0.5f) * invHeight;
		for (std::uint32_t x = 0; x < targetWidth; ++x) {
			const float u = (float(x) + 0.5f) * invWidth;
			glm::fvec3 sum = 4.0f * sampleBilinearAt(source, width, height, u, v);
			sum += sampleBilinearAt(source, width, height, u - dx, v - dy);
			sum += sampleBilinearAt(source, width, height, u + dx, v - dy);
			sum += sampleBilinearAt(source, width, height, u - dx, v + dy);
			sum += sampleBilinearAt(source, width, height, u + dx, v + dy);
			result[std::size_t(y) * targetWidth + x] = sum / 8.0f;
		}
	}
	return result;
}

std::vector<glm::fvec3> upLevel(std::span<const glm::fvec3> source, std::uint32_t width,
		std::uint32_t height, std::uint32_t targetWidth, std::uint32_t targetHeight,
		float distance)
{
	std::vector<glm::fvec3> result(std::size_t(targetWidth) * targetHeight, glm::fvec3(0.0f));
	if (targetWidth == 0 || targetHeight == 0) {
		return result;
	}
	const float invWidth = 1.0f / float(targetWidth);
	const float invHeight = 1.0f / float(targetHeight);
	const float tx = invWidth * distance;
	const float ty = invHeight * distance;
	const float hx = tx * 0.5f;
	const float hy = ty * 0.5f;
	for (std::uint32_t y = 0; y < targetHeight; ++y) {
		const float v = (float(y) + 0.5f) * invHeight;
		for (std::uint32_t x = 0; x < targetWidth; ++x) {
			const float u = (float(x) + 0.5f) * invWidth;
			glm::fvec3 sum = sampleBilinearAt(source, width, height, u - tx, v);
			sum += sampleBilinearAt(source, width, height, u - hx, v + hy) * 2.0f;
			sum += sampleBilinearAt(source, width, height, u, v + ty);
			sum += sampleBilinearAt(source, width, height, u + hx, v + hy) * 2.0f;
			sum += sampleBilinearAt(source, width, height, u + tx, v);
			sum += sampleBilinearAt(source, width, height, u + hx, v - hy) * 2.0f;
			sum += sampleBilinearAt(source, width, height, u, v - ty);
			sum += sampleBilinearAt(source, width, height, u - hx, v - hy) * 2.0f;
			result[std::size_t(y) * targetWidth + x] = sum / 12.0f;
		}
	}
	return result;
}

/// @brief True when a CPU image description is usable.
bool usableImage(std::span<const glm::fvec3> source, std::uint32_t width, std::uint32_t height)
{
	return width != 0 && height != 0 && source.size() >= std::size_t(width) * height;
}

} // namespace

std::uint32_t dualKawaseLevelCount(const DualKawaseSettings& settings) noexcept
{
	return std::clamp(settings.levels, 1u, DualKawaseSettings::MaximumLevels);
}

float dualKawaseSampleDistance(const DualKawaseSettings& settings) noexcept
{
	return resolveSampleDistance(settings.sampleDistance);
}

std::uint16_t dualKawaseLevelExtent(std::uint16_t extent, std::uint32_t level) noexcept
{
	if (extent == 0) {
		return 0;
	}
	if (level == 0) {
		return extent;
	}
	const std::uint32_t shift = std::min(level, 15u);
	const std::uint32_t divisor = 1u << shift;
	const std::uint32_t value = (std::uint32_t(extent) + divisor - 1u) / divisor;
	return static_cast<std::uint16_t>(std::max(value, 1u));
}

std::vector<glm::fvec3> dualKawaseDown(std::span<const glm::fvec3> source, std::uint32_t width,
		std::uint32_t height, float sampleDistance)
{
	if (!usableImage(source, width, height)) {
		return {};
	}
	const std::uint32_t targetWidth = std::max(1u, (width + 1u) / 2u);
	const std::uint32_t targetHeight = std::max(1u, (height + 1u) / 2u);
	return downLevel(source, width, height, targetWidth, targetHeight,
			resolveSampleDistance(sampleDistance));
}

std::vector<glm::fvec3> dualKawaseUp(std::span<const glm::fvec3> source, std::uint32_t width,
		std::uint32_t height, std::uint32_t targetWidth, std::uint32_t targetHeight,
		float sampleDistance)
{
	if (!usableImage(source, width, height) || targetWidth == 0 || targetHeight == 0) {
		return {};
	}
	return upLevel(source, width, height, targetWidth, targetHeight,
			resolveSampleDistance(sampleDistance));
}

std::vector<glm::fvec3> dualKawaseBlur(std::span<const glm::fvec3> source, std::uint32_t width,
		std::uint32_t height, const DualKawaseSettings& settings)
{
	if (!usableImage(source, width, height)) {
		return {};
	}
	const std::uint32_t levels = dualKawaseLevelCount(settings);
	const float distance = dualKawaseSampleDistance(settings);
	std::vector<glm::fvec3> current(source.begin(), source.begin() + std::ptrdiff_t(width) * height);
	std::vector<std::pair<std::uint32_t, std::uint32_t> > sizes;
	sizes.reserve(levels + 1u);
	std::uint32_t currentWidth = width;
	std::uint32_t currentHeight = height;
	sizes.emplace_back(currentWidth, currentHeight);
	for (std::uint32_t level = 0; level < levels; ++level) {
		const std::uint32_t nextWidth = std::max(1u, (currentWidth + 1u) / 2u);
		const std::uint32_t nextHeight = std::max(1u, (currentHeight + 1u) / 2u);
		current = downLevel(current, currentWidth, currentHeight, nextWidth, nextHeight, distance);
		currentWidth = nextWidth;
		currentHeight = nextHeight;
		sizes.emplace_back(currentWidth, currentHeight);
	}
	for (std::uint32_t level = levels; level-- > 0;) {
		const std::uint32_t targetWidth = sizes[level].first;
		const std::uint32_t targetHeight = sizes[level].second;
		current = upLevel(current, currentWidth, currentHeight, targetWidth, targetHeight,
				distance);
		currentWidth = targetWidth;
		currentHeight = targetHeight;
	}
	return current;
}

struct DualKawasePass::Layout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::SampledTextureBindingLayout, 1> textures { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
	} };
	std::array<Kld::SamplerBindingLayout, 1> samplers { {
		Kld::SamplerBindingLayout { 0, 1, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::StorageBufferBindingLayout, 1> buffers { {
		Kld::StorageBufferBindingLayout { 0,
			static_cast<std::uint32_t>(sizeof(DualKawasePass::Uniforms)),
			Kld::StorageAccess::ReadOnly, Kld::ShaderStage::Compute },
	} };
	std::array<Kld::StorageImageBindingLayout, 1> images { {
		Kld::StorageImageBindingLayout { 0, Kld::StorageAccess::WriteOnly,
			Kld::ShaderStage::Compute, 1 },
	} };
	Kld::PipelineBindingLayout binding {};
};

DualKawasePass::DualKawasePass() = default;
DualKawasePass::~DualKawasePass() = default;
DualKawasePass::DualKawasePass(DualKawasePass&&) noexcept = default;
DualKawasePass& DualKawasePass::operator=(DualKawasePass&&) noexcept = default;

DualKawasePass DualKawasePass::create(ResourceFactory& factory, std::uint16_t width,
		std::uint16_t height, const DualKawaseSettings& settings)
{
	if (width == 0 || height == 0) {
		throw std::invalid_argument("DualKawasePass: the source extent is zero");
	}
	DualKawasePass pass;
	pass.factory_ = &factory;
	pass.settings_.levels = dualKawaseLevelCount(settings);
	pass.settings_.sampleDistance = dualKawaseSampleDistance(settings);

	auto layout = std::make_shared<Layout>();
	const EmbeddedShader& shader = embeddedShader("dual_kawase.comp");
	layout->shader = shader.descriptor();
	layout->binding.sampledTextures = layout->textures.data();
	layout->binding.sampledTextureCount = static_cast<std::uint32_t>(layout->textures.size());
	layout->binding.samplers = layout->samplers.data();
	layout->binding.samplerCount = static_cast<std::uint32_t>(layout->samplers.size());
	layout->binding.storageBuffers = layout->buffers.data();
	layout->binding.storageBufferCount = static_cast<std::uint32_t>(layout->buffers.size());
	layout->binding.storageImages = layout->images.data();
	layout->binding.storageImageCount = static_cast<std::uint32_t>(layout->images.size());
	factory.retain(layout);
	pass.pipeline_ =
		factory.createComputePipeline("LotteDualKawase", &layout->shader, &layout->binding);
	pass.sampler_ =
		factory.createSampler(Kld::SamplerFiltering::LINEAR, Kld::SamplerWrapping::CLAMP_TO_EDGE);

	const std::uint32_t levels = pass.settings_.levels;
	pass.levels_.reserve(levels + 1u);
	for (std::uint32_t level = 0; level <= levels; ++level) {
		StorageTargetDescription description;
		description.width = dualKawaseLevelExtent(width, level);
		description.height = dualKawaseLevelExtent(height, level);
		description.format = Kld::TextureFormat::RGBA16F;
		description.mipLevels = 1;
		pass.levels_.push_back(StorageTarget::create(factory, description));
	}
	pass.downBuffers_.reserve(levels);
	pass.downData_.reserve(levels);
	for (std::uint32_t level = 1; level <= levels; ++level) {
		auto data = std::make_shared<Uniforms>();
		const std::uint16_t targetWidth = pass.levels_[level].width();
		const std::uint16_t targetHeight = pass.levels_[level].height();
		data->params = glm::fvec4(pass.settings_.sampleDistance, 0.0f, float(targetWidth),
				float(targetHeight));
		data->texelSize = glm::fvec4(1.0f / float(targetWidth), 1.0f / float(targetHeight), 0.0f,
				0.0f);
		pass.downData_.push_back(data);
		pass.downBuffers_.push_back(factory.createBuffer(
				static_cast<std::uint32_t>(sizeof(Uniforms)), Kld::BUFFER_USAGE_STORAGE,
				data.get(), data));
	}
	pass.upBuffers_.resize(levels);
	pass.upData_.resize(levels);
	for (std::uint32_t level = 0; level < levels; ++level) {
		auto data = std::make_shared<Uniforms>();
		const std::uint16_t targetWidth = pass.levels_[level].width();
		const std::uint16_t targetHeight = pass.levels_[level].height();
		data->params = glm::fvec4(pass.settings_.sampleDistance, 1.0f, float(targetWidth),
				float(targetHeight));
		data->texelSize = glm::fvec4(1.0f / float(targetWidth), 1.0f / float(targetHeight), 0.0f,
				0.0f);
		pass.upData_[level] = data;
		pass.upBuffers_[level] = factory.createBuffer(
				static_cast<std::uint32_t>(sizeof(Uniforms)), Kld::BUFFER_USAGE_STORAGE,
				data.get(), data);
	}
	return pass;
}

std::uint32_t DualKawasePass::levelCount() const noexcept
{
	return settings_.levels;
}

std::uint16_t DualKawasePass::levelWidth(std::uint32_t level) const noexcept
{
	return level < levels_.size() ? levels_[level].width() : 0;
}

std::uint16_t DualKawasePass::levelHeight(std::uint32_t level) const noexcept
{
	return level < levels_.size() ? levels_[level].height() : 0;
}

Kld::HandleId DualKawasePass::resultImage() const noexcept
{
	return levels_.empty() ? 0 : levels_.front().imageHandle();
}

void DualKawasePass::recordPass(Kld::HandleId input, const StorageTarget& destination,
		const Buffer& constants)
{
	CommandBuffer& commands = factory_->commands();
	commands.push({ Kld::Opcode::BindComputePipeline,
		{ .opBindComputePipeline = { pipeline_.id() } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 0, input, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindSampler, { .opBindSampler = { 0, sampler_.id() } } });
	destination.bindStorage(0, Kld::StorageAccess::WriteOnly);
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 0, constants.id(), 0,
			static_cast<std::uint32_t>(sizeof(Uniforms)), Kld::StorageAccess::ReadOnly } } });
	const std::uint32_t groupsX =
		std::max<std::uint32_t>((std::uint32_t(destination.width()) + 7u) / 8u, 1u);
	const std::uint32_t groupsY =
		std::max<std::uint32_t>((std::uint32_t(destination.height()) + 7u) / 8u, 1u);
	commands.push({ Kld::Opcode::DispatchCompute,
		{ .opDispatchCompute = { groupsX, groupsY, 1u } } });
	// The next pass reads this level in the compute stage and a later consumer may sample the
	// final result in the fragment stage; order both behind the write. OpenGL's dispatcher
	// already inserts a full memory barrier after a dispatch, Vulkan needs this dependency.
	recordImageBarrier(commands, destination.imageHandle(),
		Kld::ResourceState::ShaderWrite, Kld::ResourceState::ShaderRead,
		Kld::PIPELINE_STAGE_COMPUTE_SHADER,
		Kld::PIPELINE_STAGE_COMPUTE_SHADER | Kld::PIPELINE_STAGE_FRAGMENT_SHADER,
		Kld::ACCESS_SHADER_WRITE, Kld::ACCESS_SHADER_READ);
}

void DualKawasePass::record(Kld::HandleId source)
{
	if (!isValid() || factory_ == nullptr) {
		throw std::logic_error("DualKawasePass: the pass is invalid");
	}
	const std::uint32_t levels = settings_.levels;
	Kld::HandleId input = source;
	for (std::uint32_t level = 1; level <= levels; ++level) {
		recordPass(input, levels_[level], downBuffers_[level - 1]);
		input = levels_[level].imageHandle();
	}
	for (std::uint32_t level = levels; level-- > 0;) {
		recordPass(levels_[level + 1].imageHandle(), levels_[level], upBuffers_[level]);
	}
}

} // namespace Gfx
} // namespace Lotte
