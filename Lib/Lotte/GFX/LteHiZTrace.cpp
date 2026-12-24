#include <Lotte/GFX/LteHiZTrace.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <algorithm>
#include <array>
#include <cstring>
#include <stdexcept>

namespace Lotte {
namespace Gfx {

namespace {

/// @brief Shared conservative box test over a depth sampler callback.
template <class SampleDepth>
std::uint8_t traceBox(const Elv::Util::Aabb& box, const glm::mat4& viewProjection,
		std::uint32_t width, std::uint32_t height, DepthPolarity polarity, bool minusOneToOne,
		SampleDepth&& sample)
{
	if (box.isEmpty())
		return 0u;
	glm::vec3 minimum(1e30f);
	glm::vec3 maximum(-1e30f);
	for (const glm::vec3& corner : box.corners()) {
		const glm::vec4 clip = viewProjection * glm::fvec4(corner, 1.0f);
		if (!(clip.w > 1e-6f))
			return 0u;
		const glm::vec3 ndc = glm::vec3(clip) / clip.w;
		minimum = glm::min(minimum, ndc);
		maximum = glm::max(maximum, ndc);
	}
	const auto window = [minusOneToOne](float z) { return minusOneToOne ? z * 0.5f + 0.5f : z; };
	const float depthA = window(minimum.z);
	const float depthB = window(maximum.z);
	const float candidate = polarity == DepthPolarity::ZeroIsFar ? std::max(depthA, depthB)
		: std::min(depthA, depthB);
	const auto clampTo = [](float value, std::uint32_t limit) {
		if (!(value > 0.0f))
			return 0u;
		if (value >= static_cast<float>(limit))
			return limit;
		return static_cast<std::uint32_t>(value);
	};
	const std::uint32_t left = clampTo(std::floor((minimum.x * 0.5f + 0.5f) * width), width);
	const std::uint32_t right = clampTo(std::ceil((maximum.x * 0.5f + 0.5f) * width), width);
	const std::uint32_t top = clampTo(std::floor((0.5f - maximum.y * 0.5f) * height), height);
	const std::uint32_t bottom = clampTo(std::ceil((0.5f - minimum.y * 0.5f) * height), height);
	if (left >= right || top >= bottom)
		return 0u;
	float farthest = polarity == DepthPolarity::ZeroIsFar ? 1.0f : 0.0f;
	for (std::uint32_t y = top; y < bottom; ++y)
		for (std::uint32_t x = left; x < right; ++x) {
			const float stored = sample(x, y);
			farthest = polarity == DepthPolarity::ZeroIsFar ? std::min(farthest, stored)
				: std::max(farthest, stored);
		}
	const bool occluded = polarity == DepthPolarity::ZeroIsFar ? candidate < farthest
		: candidate > farthest;
	return occluded ? 1u : 0u;
}

struct Layout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::StorageBufferBindingLayout, 4> storage {};
	Kld::PipelineBindingLayout binding {};
};

} // namespace

std::vector<std::uint8_t> traceHiZ(const HierarchicalDepthBuffer& depth,
		const glm::mat4& viewProjection, std::span<const Elv::Util::Aabb> bounds)
{
	std::vector<std::uint8_t> verdicts(bounds.size(), 0u);
	if (!depth.isBuilt())
		return verdicts;
	const std::uint32_t width = depth.width(0);
	const std::uint32_t height = depth.height(0);
	const bool minusOneToOne = depth.clipDepthRange() == Elv::Util::ClipDepthRange::MinusOneToOne;
	for (std::size_t index = 0; index < bounds.size(); ++index)
		verdicts[index] = traceBox(bounds[index], viewProjection, width, height, depth.polarity(),
			minusOneToOne, [&depth](std::uint32_t x, std::uint32_t y) {
				return depth.conservativeDepth(0, x, y);
			});
	return verdicts;
}

HiZTracePass::HiZTracePass() = default;
HiZTracePass::~HiZTracePass() = default;
HiZTracePass::HiZTracePass(HiZTracePass&&) noexcept = default;
HiZTracePass& HiZTracePass::operator=(HiZTracePass&&) noexcept = default;

HiZTracePass HiZTracePass::create(ResourceFactory& factory, std::uint32_t maxCandidates,
		std::uint32_t maxDepthPixels)
{
	if (maxCandidates == 0 || maxDepthPixels == 0)
		throw std::invalid_argument("HiZTracePass: capacities must be non-zero");
	HiZTracePass pass;
	pass.factory_ = &factory;
	pass.maxCandidates_ = maxCandidates;
	pass.maxDepthPixels_ = maxDepthPixels;
	auto layout = std::make_shared<Layout>();
	const EmbeddedShader& compute = embeddedShader("hiz_trace.comp");
	layout->shader = compute.descriptor();
	layout->storage[0] = Kld::StorageBufferBindingLayout { 0,
		maxDepthPixels * static_cast<std::uint32_t>(sizeof(float)), Kld::StorageAccess::ReadOnly,
		Kld::ShaderStage::Compute };
	layout->storage[1] = Kld::StorageBufferBindingLayout { 1,
		maxCandidates * static_cast<std::uint32_t>(sizeof(glm::fvec4) * 2u),
		Kld::StorageAccess::ReadOnly, Kld::ShaderStage::Compute };
	layout->storage[2] = Kld::StorageBufferBindingLayout { 2,
		static_cast<std::uint32_t>(sizeof(Settings)), Kld::StorageAccess::ReadOnly,
		Kld::ShaderStage::Compute };
	layout->storage[3] = Kld::StorageBufferBindingLayout { 3,
		maxCandidates * static_cast<std::uint32_t>(sizeof(std::uint32_t)),
		Kld::StorageAccess::ReadWrite, Kld::ShaderStage::Compute };
	layout->binding.storageBuffers = layout->storage.data();
	layout->binding.storageBufferCount = static_cast<std::uint32_t>(layout->storage.size());
	factory.retain(layout);
	pass.pipeline_ = factory.createComputePipeline("LotteHiZTrace", &layout->shader,
		&layout->binding);
	pass.depthBuffer_ = factory.createBuffer(layout->storage[0].size, Kld::BUFFER_USAGE_STORAGE);
	pass.boundsBuffer_ = factory.createBuffer(layout->storage[1].size, Kld::BUFFER_USAGE_STORAGE);
	pass.settingsBuffer_ = factory.createBuffer(layout->storage[2].size, Kld::BUFFER_USAGE_STORAGE);
	pass.verdictsBuffer_ = factory.createBuffer(layout->storage[3].size,
		Kld::BUFFER_USAGE_STORAGE | Kld::BUFFER_USAGE_READBACK);
	return pass;
}

std::uint32_t HiZTracePass::record(CommandBuffer& commands, const glm::mat4& viewProjection,
		const HierarchicalDepthBuffer& depth, std::span<const Elv::Util::Aabb> bounds)
{
	if (!isValid() || !depth.isBuilt() || bounds.empty())
		return 0u;
	const std::uint32_t width = depth.width(0);
	const std::uint32_t height = depth.height(0);
	const std::size_t pixels = std::size_t(width) * height;
	if (width == 0u || height == 0u || pixels > maxDepthPixels_)
		return 0u;
	const std::size_t count = std::min<std::size_t>(bounds.size(), maxCandidates_);
	depthData_.resize(pixels);
	for (std::uint32_t y = 0; y < height; ++y)
		for (std::uint32_t x = 0; x < width; ++x)
			depthData_[std::size_t(y) * width + x] = depth.conservativeDepth(0, x, y);
	boundsData_.assign(maxCandidates_ * 2u, glm::fvec4(0.0f));
	for (std::size_t index = 0; index < count; ++index) {
		boundsData_[index * 2u] = glm::fvec4(bounds[index].minimum, 0.0f);
		boundsData_[index * 2u + 1u] = glm::fvec4(bounds[index].maximum, 0.0f);
	}
	settingsData_.viewProjection = viewProjection;
	settingsData_.parameters = glm::uvec4(width, height,
depth.polarity() == DepthPolarity::ZeroIsFar ? 1u : 0u, static_cast<std::uint32_t>(count));
	settingsData_.flags = glm::uvec4(
depth.clipDepthRange() == Elv::Util::ClipDepthRange::MinusOneToOne ? 1u : 0u, 0u, 0u, 0u);
	const std::uint32_t depthBytes = static_cast<std::uint32_t>(pixels * sizeof(float));
	const std::uint32_t boundBytes = static_cast<std::uint32_t>(boundsData_.size() * sizeof(glm::fvec4));
	depthBuffer_.update(0, depthBytes, depthData_.data());
	boundsBuffer_.update(0, boundBytes, boundsData_.data());
	settingsBuffer_.update(0, static_cast<std::uint32_t>(sizeof(Settings)), &settingsData_);
	const std::uint32_t verdictBytes = maxCandidates_ * static_cast<std::uint32_t>(sizeof(std::uint32_t));
	commands.push({ Kld::Opcode::BindComputePipeline,
{ .opBindComputePipeline = { pipeline_.id() } } });
	commands.push({ Kld::Opcode::BindStorageBuffer, { .opBindStorageBuffer = {
0, depthBuffer_.id(), 0, depthBytes, Kld::StorageAccess::ReadOnly } } });
	commands.push({ Kld::Opcode::BindStorageBuffer, { .opBindStorageBuffer = {
1, boundsBuffer_.id(), 0, boundBytes, Kld::StorageAccess::ReadOnly } } });
	commands.push({ Kld::Opcode::BindStorageBuffer, { .opBindStorageBuffer = {
2, settingsBuffer_.id(), 0, static_cast<std::uint32_t>(sizeof(Settings)),
		Kld::StorageAccess::ReadOnly } } });
	commands.push({ Kld::Opcode::BindStorageBuffer, { .opBindStorageBuffer = {
3, verdictsBuffer_.id(), 0, verdictBytes, Kld::StorageAccess::ReadWrite } } });
	const std::uint32_t groups = (static_cast<std::uint32_t>(count) + 63u) / 64u;
	commands.push({ Kld::Opcode::DispatchCompute,
{ .opDispatchCompute = { std::max(groups, 1u), 1u, 1u } } });
	lastCount_ = static_cast<std::uint32_t>(count);
	return lastCount_;
}

void HiZTracePass::recordReadback(CommandBuffer& commands, Kld::BufferReadbackCallback callback,
		void* userData)
{
	if (!isValid() || callback == nullptr || lastCount_ == 0u)
		return;
	commands.push({ Kld::Opcode::ReadBuffer, { .opReadBuffer = { verdictsBuffer_.id(), 0,
		lastCount_ * static_cast<std::uint32_t>(sizeof(std::uint32_t)), callback, userData } } });
}

HiZOcclusionConsumer::HiZOcclusionConsumer() = default;
HiZOcclusionConsumer::~HiZOcclusionConsumer() = default;
HiZOcclusionConsumer::HiZOcclusionConsumer(HiZOcclusionConsumer&&) noexcept = default;
HiZOcclusionConsumer& HiZOcclusionConsumer::operator=(HiZOcclusionConsumer&&) noexcept = default;

HiZOcclusionConsumer HiZOcclusionConsumer::create(ResourceFactory& factory,
		std::uint32_t maxCandidates, std::uint32_t maxDepthPixels)
{
	HiZOcclusionConsumer consumer;
	consumer.trace_ = HiZTracePass::create(factory, maxCandidates, maxDepthPixels);
	consumer.verdicts_.assign(maxCandidates, 0u);
	consumer.resolved_ = 0;
	return consumer;
}

std::uint32_t HiZOcclusionConsumer::record(CommandBuffer& commands,
		const glm::mat4& viewProjection, const HierarchicalDepthBuffer& depth,
		std::span<const Elv::Util::Aabb> bounds)
{
	const std::uint32_t count = trace_.record(commands, viewProjection, depth, bounds);
	if (count == 0u) {
		clearVerdicts();
		return 0u;
	}
	trace_.recordReadback(commands, &HiZOcclusionConsumer::onReadback, this);
	return count;
}

std::size_t HiZOcclusionConsumer::applyReadback(const void* data, std::uint32_t size) noexcept
{
	if (data == nullptr || size < sizeof(std::uint32_t) || verdicts_.empty()) {
		clearVerdicts();
		return 0u;
	}
	const auto* bytes = static_cast<const std::uint8_t*>(data);
	const std::size_t count = std::min<std::size_t>(
		size / sizeof(std::uint32_t), verdicts_.size());
	for (std::size_t index = 0; index < count; ++index) {
		std::uint32_t word = 0;
		std::memcpy(&word, bytes + index * sizeof(std::uint32_t), sizeof(word));
		verdicts_[index] = word != 0u ? 1u : 0u;
	}
	std::fill(verdicts_.begin() + static_cast<std::ptrdiff_t>(count), verdicts_.end(), 0u);
	resolved_ = count;
	return count;
}

std::size_t HiZOcclusionConsumer::applyVerdicts(std::span<const std::uint8_t> verdicts) noexcept
{
	if (verdicts_.empty()) {
		resolved_ = 0;
		return 0u;
	}
	const std::size_t count = std::min(verdicts.size(), verdicts_.size());
	for (std::size_t index = 0; index < count; ++index) {
		verdicts_[index] = verdicts[index] != 0u ? 1u : 0u;
	}
	std::fill(verdicts_.begin() + static_cast<std::ptrdiff_t>(count), verdicts_.end(), 0u);
	resolved_ = count;
	return count;
}

void HiZOcclusionConsumer::clearVerdicts() noexcept
{
	std::fill(verdicts_.begin(), verdicts_.end(), 0u);
	resolved_ = 0;
}

OcclusionVerdict HiZOcclusionConsumer::verdict(std::size_t candidate) const noexcept
{
	if (candidate >= resolved_) {
		return OcclusionVerdict::Unknown;
	}
	return verdicts_[candidate] != 0u ? OcclusionVerdict::Occluded : OcclusionVerdict::Visible;
}

std::size_t HiZOcclusionConsumer::cull(const Elv::Util::Frustum& frustum,
		std::span<const Elv::Util::Aabb> boxes, std::span<std::uint32_t> visible) const noexcept
{
	return cullBoxes(frustum,
		std::span<const std::uint8_t>(verdicts_.data(), resolved_), boxes, visible);
}

void HiZOcclusionConsumer::onReadback(const void* data, std::uint32_t size, void* userData)
{
	if (userData == nullptr) {
		return;
	}
	static_cast<HiZOcclusionConsumer*>(userData)->applyReadback(data, size);
}

} // namespace Gfx
} // namespace Lotte
