#include <Lotte/GFX/LteHiZTrace.hpp>
#include <Lotte/GFX/LteDepthHierarchy.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <algorithm>
#include <array>
#include <cstring>
#include <stdexcept>

namespace Lotte {
namespace Gfx {

namespace {

/// @brief Selects the coarsest mip level fitting inside a screen rectangle.
std::uint32_t chooseHiZLevel(std::uint32_t rectW, std::uint32_t rectH,
		std::uint32_t maxLevels) noexcept
{
	std::uint32_t level = 0u;
	const std::uint32_t levels = std::max(1u, maxLevels);
	while (level + 1u < levels && ((rectW >> (level + 1u)) >= 1u)
			&& ((rectH >> (level + 1u)) >= 1u)) {
		++level;
	}
	return level;
}

/// @brief Shared conservative mip-level box test over a pyramid sampler callback.
template <class SampleMipDepth>
std::uint8_t traceBox(const Elv::Util::Aabb& box, const glm::mat4& viewProjection,
		std::uint32_t width, std::uint32_t height, std::uint32_t levelCount,
		DepthPolarity polarity, bool minusOneToOne, SampleMipDepth&& sample)
{
	if (box.isEmpty() || width == 0u || height == 0u || levelCount == 0u)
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
	const std::uint32_t level = chooseHiZLevel(right - left, bottom - top, levelCount);
	const std::uint32_t levelW = std::max(1u, width >> level);
	const std::uint32_t levelH = std::max(1u, height >> level);
	const std::uint32_t scale = 1u << level;
	const std::uint32_t tx0 = left >> level;
	const std::uint32_t tx1 = std::min(levelW, (right + scale - 1u) >> level);
	const std::uint32_t ty0 = top >> level;
	const std::uint32_t ty1 = std::min(levelH, (bottom + scale - 1u) >> level);
	if (tx0 >= tx1 || ty0 >= ty1)
		return 0u;
	float farthest = polarity == DepthPolarity::ZeroIsFar ? 1.0f : 0.0f;
	for (std::uint32_t y = ty0; y < ty1; ++y)
		for (std::uint32_t x = tx0; x < tx1; ++x) {
			const float stored = sample(level, x, y);
			farthest = polarity == DepthPolarity::ZeroIsFar ? std::min(farthest, stored)
				: std::max(farthest, stored);
		}
	const bool occluded = polarity == DepthPolarity::ZeroIsFar ? candidate < farthest
		: candidate > farthest;
	return occluded ? 1u : 0u;
}

struct PackedLayout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::StorageBufferBindingLayout, 4> storage {};
	Kld::PipelineBindingLayout binding {};
};

struct MipLayout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::SampledTextureBindingLayout, 1> textures {};
	std::array<Kld::StorageBufferBindingLayout, 3> storage {};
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
	const std::uint32_t levels = depth.levelCount();
	const bool minusOneToOne = depth.clipDepthRange() == Elv::Util::ClipDepthRange::MinusOneToOne;
	for (std::size_t index = 0; index < bounds.size(); ++index)
		verdicts[index] = traceBox(bounds[index], viewProjection, width, height, levels,
			depth.polarity(), minusOneToOne,
			[&depth](std::uint32_t level, std::uint32_t x, std::uint32_t y) {
				return depth.conservativeDepth(level, x, y);
			});
	return verdicts;
}

HiZTracePass::HiZTracePass() = default;
HiZTracePass::~HiZTracePass() = default;
HiZTracePass::HiZTracePass(HiZTracePass&&) noexcept = default;
HiZTracePass& HiZTracePass::operator=(HiZTracePass&&) noexcept = default;

HiZTracePass HiZTracePass::create(ResourceFactory& factory, std::uint32_t maxCandidates,
		std::uint32_t maxDepthPixels, std::uint32_t framesInFlight)
{
	if (maxCandidates == 0 || maxDepthPixels == 0)
		throw std::invalid_argument("HiZTracePass: capacities must be non-zero");
	HiZTracePass pass;
	pass.factory_ = &factory;
	pass.maxCandidates_ = maxCandidates;
	pass.maxDepthPixels_ = maxDepthPixels;
	pass.frameRingSize_ = std::max(1u, framesInFlight);
	pass.currentSlot_ = 0u;

	const std::uint32_t depthBytes = maxDepthPixels * static_cast<std::uint32_t>(sizeof(float));
	const std::uint32_t boundsBytes = maxCandidates * static_cast<std::uint32_t>(sizeof(glm::fvec4) * 2u);
	const std::uint32_t settingsBytes = static_cast<std::uint32_t>(sizeof(Settings));
	const std::uint32_t verdictBytes = maxCandidates * static_cast<std::uint32_t>(sizeof(std::uint32_t));

	auto packedLayout = std::make_shared<PackedLayout>();
	const EmbeddedShader& packedCompute = embeddedShader("hiz_trace.comp");
	packedLayout->shader = packedCompute.descriptor();
	packedLayout->storage[0] = Kld::StorageBufferBindingLayout { 0, depthBytes,
		Kld::StorageAccess::ReadOnly, Kld::ShaderStage::Compute };
	packedLayout->storage[1] = Kld::StorageBufferBindingLayout { 1, boundsBytes,
		Kld::StorageAccess::ReadOnly, Kld::ShaderStage::Compute };
	packedLayout->storage[2] = Kld::StorageBufferBindingLayout { 2, settingsBytes,
		Kld::StorageAccess::ReadOnly, Kld::ShaderStage::Compute };
	packedLayout->storage[3] = Kld::StorageBufferBindingLayout { 3, verdictBytes,
		Kld::StorageAccess::ReadWrite, Kld::ShaderStage::Compute };
	packedLayout->binding.storageBuffers = packedLayout->storage.data();
	packedLayout->binding.storageBufferCount = static_cast<std::uint32_t>(packedLayout->storage.size());
	factory.retain(packedLayout);
	pass.pipeline_ = factory.createComputePipeline("LotteHiZTrace", &packedLayout->shader,
		&packedLayout->binding);

	auto mipLayout = std::make_shared<MipLayout>();
	const EmbeddedShader& mipCompute = embeddedShader("hiz_trace_mip.comp");
	mipLayout->shader = mipCompute.descriptor();
	mipLayout->textures[0] = Kld::SampledTextureBindingLayout { 0,
		Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Compute };
	mipLayout->storage[0] = Kld::StorageBufferBindingLayout { 0, boundsBytes,
		Kld::StorageAccess::ReadOnly, Kld::ShaderStage::Compute };
	mipLayout->storage[1] = Kld::StorageBufferBindingLayout { 1, settingsBytes,
		Kld::StorageAccess::ReadOnly, Kld::ShaderStage::Compute };
	mipLayout->storage[2] = Kld::StorageBufferBindingLayout { 2, verdictBytes,
		Kld::StorageAccess::ReadWrite, Kld::ShaderStage::Compute };
	mipLayout->binding.sampledTextures = mipLayout->textures.data();
	mipLayout->binding.sampledTextureCount = static_cast<std::uint32_t>(mipLayout->textures.size());
	mipLayout->binding.storageBuffers = mipLayout->storage.data();
	mipLayout->binding.storageBufferCount = static_cast<std::uint32_t>(mipLayout->storage.size());
	factory.retain(mipLayout);
	pass.mipPipeline_ = factory.createComputePipeline("LotteHiZTraceMip", &mipLayout->shader,
		&mipLayout->binding);

	pass.depthBuffer_ = factory.createBuffer(depthBytes, Kld::BUFFER_USAGE_STORAGE);
	pass.boundsBuffer_ = factory.createBuffer(boundsBytes, Kld::BUFFER_USAGE_STORAGE);
	pass.settingsBuffer_ = factory.createBuffer(settingsBytes, Kld::BUFFER_USAGE_STORAGE);
	pass.verdictsBuffers_.reserve(pass.frameRingSize_);
	for (std::uint32_t slot = 0u; slot < pass.frameRingSize_; ++slot) {
		pass.verdictsBuffers_.push_back(factory.createBuffer(verdictBytes,
			Kld::BUFFER_USAGE_STORAGE | Kld::BUFFER_USAGE_READBACK));
	}
	return pass;
}

std::uint32_t HiZTracePass::record(CommandBuffer& commands, const glm::mat4& viewProjection,
		const HierarchicalDepthBuffer& depth, std::span<const Elv::Util::Aabb> bounds)
{
	if (!isValid() || !depth.isBuilt() || bounds.empty() || verdictsBuffers_.empty())
		return 0u;
	const std::uint32_t width = depth.width(0);
	const std::uint32_t height = depth.height(0);
	const std::size_t basePixels = std::size_t(width) * height;
	if (width == 0u || height == 0u || basePixels > maxDepthPixels_)
		return 0u;

	std::size_t totalMipPixels = 0u;
	const std::uint32_t fullLevels = depth.levelCount();
	for (std::uint32_t l = 0u; l < fullLevels; ++l)
		totalMipPixels += std::size_t(depth.width(l)) * depth.height(l);
	const bool packFullChain = totalMipPixels <= maxDepthPixels_;
	const std::uint32_t packedLevels = packFullChain ? fullLevels : 1u;
	const std::size_t packedPixels = packFullChain ? totalMipPixels : basePixels;

	depthData_.resize(packedPixels);
	std::size_t cursor = 0u;
	for (std::uint32_t l = 0u; l < packedLevels; ++l) {
		const std::uint32_t lw = depth.width(l);
		const std::uint32_t lh = depth.height(l);
		for (std::uint32_t y = 0; y < lh; ++y)
			for (std::uint32_t x = 0; x < lw; ++x)
				depthData_[cursor++] = depth.conservativeDepth(l, x, y);
	}

	const std::size_t count = std::min<std::size_t>(bounds.size(), maxCandidates_);
	boundsData_.assign(maxCandidates_ * 2u, glm::fvec4(0.0f));
	for (std::size_t index = 0; index < count; ++index) {
		boundsData_[index * 2u] = glm::fvec4(bounds[index].minimum, 0.0f);
		boundsData_[index * 2u + 1u] = glm::fvec4(bounds[index].maximum, 0.0f);
	}
	settingsData_.viewProjection = viewProjection;
	settingsData_.parameters = glm::uvec4(width, height,
		depth.polarity() == DepthPolarity::ZeroIsFar ? 1u : 0u, static_cast<std::uint32_t>(count));
	settingsData_.flags = glm::uvec4(
		depth.clipDepthRange() == Elv::Util::ClipDepthRange::MinusOneToOne ? 1u : 0u,
		packedLevels, 0u, 0u);
	const std::uint32_t depthBytes = static_cast<std::uint32_t>(packedPixels * sizeof(float));
	const std::uint32_t boundBytes = static_cast<std::uint32_t>(boundsData_.size() * sizeof(glm::fvec4));
	depthBuffer_.update(0, depthBytes, depthData_.data());
	boundsBuffer_.update(0, boundBytes, boundsData_.data());
	settingsBuffer_.update(0, static_cast<std::uint32_t>(sizeof(Settings)), &settingsData_);
	const std::uint32_t verdictBytes = maxCandidates_ * static_cast<std::uint32_t>(sizeof(std::uint32_t));
	const Buffer& verdictBuffer = verdictsBuffers_[currentSlot_ % verdictsBuffers_.size()];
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
		3, verdictBuffer.id(), 0, verdictBytes, Kld::StorageAccess::ReadWrite } } });
	const std::uint32_t groups = (static_cast<std::uint32_t>(count) + 63u) / 64u;
	commands.push({ Kld::Opcode::DispatchCompute,
		{ .opDispatchCompute = { std::max(groups, 1u), 1u, 1u } } });
	lastCount_ = static_cast<std::uint32_t>(count);
	return lastCount_;
}

std::uint32_t HiZTracePass::recordHierarchy(CommandBuffer& commands,
		const glm::mat4& viewProjection, Kld::HandleId farthestHierarchyImage,
		std::uint32_t baseWidth, std::uint32_t baseHeight, std::uint32_t levelCount,
		std::span<const Elv::Util::Aabb> bounds, DepthPolarity polarity,
		Elv::Util::ClipDepthRange clipDepth, bool flipV)
{
	if (!isValid() || farthestHierarchyImage == 0u || baseWidth == 0u || baseHeight == 0u
			|| levelCount == 0u || bounds.empty() || verdictsBuffers_.empty())
		return 0u;
	const std::size_t count = std::min<std::size_t>(bounds.size(), maxCandidates_);
	boundsData_.assign(maxCandidates_ * 2u, glm::fvec4(0.0f));
	for (std::size_t index = 0; index < count; ++index) {
		boundsData_[index * 2u] = glm::fvec4(bounds[index].minimum, 0.0f);
		boundsData_[index * 2u + 1u] = glm::fvec4(bounds[index].maximum, 0.0f);
	}
	settingsData_.viewProjection = viewProjection;
	settingsData_.parameters = glm::uvec4(baseWidth, baseHeight,
		polarity == DepthPolarity::ZeroIsFar ? 1u : 0u, static_cast<std::uint32_t>(count));
	settingsData_.flags = glm::uvec4(
		clipDepth == Elv::Util::ClipDepthRange::MinusOneToOne ? 1u : 0u,
		levelCount, flipV ? 1u : 0u, 0u);
	const std::uint32_t boundBytes = static_cast<std::uint32_t>(boundsData_.size() * sizeof(glm::fvec4));
	boundsBuffer_.update(0, boundBytes, boundsData_.data());
	settingsBuffer_.update(0, static_cast<std::uint32_t>(sizeof(Settings)), &settingsData_);
	const std::uint32_t verdictBytes = maxCandidates_ * static_cast<std::uint32_t>(sizeof(std::uint32_t));
	const Buffer& verdictBuffer = verdictsBuffers_[currentSlot_ % verdictsBuffers_.size()];
	commands.push({ Kld::Opcode::BindComputePipeline,
		{ .opBindComputePipeline = { mipPipeline_.id() } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 0, farthestHierarchyImage, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindStorageBuffer, { .opBindStorageBuffer = {
		0, boundsBuffer_.id(), 0, boundBytes, Kld::StorageAccess::ReadOnly } } });
	commands.push({ Kld::Opcode::BindStorageBuffer, { .opBindStorageBuffer = {
		1, settingsBuffer_.id(), 0, static_cast<std::uint32_t>(sizeof(Settings)),
		Kld::StorageAccess::ReadOnly } } });
	commands.push({ Kld::Opcode::BindStorageBuffer, { .opBindStorageBuffer = {
		2, verdictBuffer.id(), 0, verdictBytes, Kld::StorageAccess::ReadWrite } } });
	const std::uint32_t groups = (static_cast<std::uint32_t>(count) + 63u) / 64u;
	commands.push({ Kld::Opcode::DispatchCompute,
		{ .opDispatchCompute = { std::max(groups, 1u), 1u, 1u } } });
	lastCount_ = static_cast<std::uint32_t>(count);
	return lastCount_;
}

void HiZTracePass::recordReadback(CommandBuffer& commands, Kld::BufferReadbackCallback callback,
		void* userData)
{
	if (!isValid() || callback == nullptr || lastCount_ == 0u || verdictsBuffers_.empty())
		return;
	const Buffer& verdictBuffer = verdictsBuffers_[currentSlot_ % verdictsBuffers_.size()];
	commands.push({ Kld::Opcode::ReadBuffer, { .opReadBuffer = { verdictBuffer.id(), 0,
		lastCount_ * static_cast<std::uint32_t>(sizeof(std::uint32_t)), callback, userData } } });
}

void HiZTracePass::advanceSlot() noexcept
{
	if (frameRingSize_ == 0u)
		return;
	currentSlot_ = (currentSlot_ + 1u) % frameRingSize_;
}

HiZOcclusionConsumer::HiZOcclusionConsumer() = default;
HiZOcclusionConsumer::~HiZOcclusionConsumer() = default;

HiZOcclusionConsumer::HiZOcclusionConsumer(HiZOcclusionConsumer&& other) noexcept
	: trace_(std::move(other.trace_))
	, verdicts_(std::move(other.verdicts_))
	, resolved_(other.resolved_)
	, history_(std::move(other.history_))
	, historyHead_(other.historyHead_)
	, historyCount_(other.historyCount_)
	, historyStamp_(other.historyStamp_)
	, readbackTags_(std::move(other.readbackTags_))
{
	other.resolved_ = 0;
	other.historyHead_ = 0;
	other.historyCount_ = 0;
	other.historyStamp_ = 0;
	rebindTags();
}

HiZOcclusionConsumer& HiZOcclusionConsumer::operator=(HiZOcclusionConsumer&& other) noexcept
{
	if (this == &other)
		return *this;
	trace_ = std::move(other.trace_);
	verdicts_ = std::move(other.verdicts_);
	resolved_ = other.resolved_;
	history_ = std::move(other.history_);
	historyHead_ = other.historyHead_;
	historyCount_ = other.historyCount_;
	historyStamp_ = other.historyStamp_;
	readbackTags_ = std::move(other.readbackTags_);
	other.resolved_ = 0;
	other.historyHead_ = 0;
	other.historyCount_ = 0;
	other.historyStamp_ = 0;
	rebindTags();
	return *this;
}

void HiZOcclusionConsumer::rebindTags() noexcept
{
	for (const std::unique_ptr<ReadbackTag>& tag : readbackTags_) {
		if (tag)
			tag->consumer = this;
	}
}

HiZOcclusionConsumer HiZOcclusionConsumer::create(ResourceFactory& factory,
		std::uint32_t maxCandidates, std::uint32_t maxDepthPixels, std::uint32_t framesInFlight)
{
	HiZOcclusionConsumer consumer;
	consumer.trace_ = HiZTracePass::create(factory, maxCandidates, maxDepthPixels, framesInFlight);
	consumer.verdicts_.assign(maxCandidates, 0u);
	consumer.resolved_ = 0;
	const std::uint32_t ring = consumer.trace_.frameRingSize();
	consumer.history_.resize(ring);
	for (VerdictFrame& frame : consumer.history_)
		frame.verdicts.assign(maxCandidates, 0u);
	consumer.readbackTags_.reserve(ring);
	for (std::uint32_t slot = 0u; slot < ring; ++slot) {
		auto tag = std::make_unique<ReadbackTag>();
		tag->consumer = &consumer;
		tag->slot = slot;
		consumer.readbackTags_.push_back(std::move(tag));
	}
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
	const std::uint32_t slot = trace_.currentSlot();
	void* tag = slot < readbackTags_.size() ? static_cast<void*>(readbackTags_[slot].get()) : this;
	trace_.recordReadback(commands,
		slot < readbackTags_.size() ? &HiZOcclusionConsumer::onSlotReadback
			: &HiZOcclusionConsumer::onReadback,
		tag);
	trace_.advanceSlot();
	return count;
}

std::uint32_t HiZOcclusionConsumer::recordHierarchy(CommandBuffer& commands,
		const glm::mat4& viewProjection, Kld::HandleId farthestHierarchyImage,
		std::uint32_t baseWidth, std::uint32_t baseHeight, std::uint32_t levelCount,
		std::span<const Elv::Util::Aabb> bounds, DepthPolarity polarity,
		Elv::Util::ClipDepthRange clipDepth, bool flipV)
{
	const std::uint32_t count = trace_.recordHierarchy(commands, viewProjection,
		farthestHierarchyImage, baseWidth, baseHeight, levelCount, bounds, polarity, clipDepth,
		flipV);
	if (count == 0u) {
		clearVerdicts();
		return 0u;
	}
	const std::uint32_t slot = trace_.currentSlot();
	void* tag = slot < readbackTags_.size() ? static_cast<void*>(readbackTags_[slot].get()) : this;
	trace_.recordReadback(commands,
		slot < readbackTags_.size() ? &HiZOcclusionConsumer::onSlotReadback
			: &HiZOcclusionConsumer::onReadback,
		tag);
	trace_.advanceSlot();
	return count;
}

std::uint32_t HiZOcclusionConsumer::recordHierarchy(CommandBuffer& commands,
		const glm::mat4& viewProjection, const DepthHierarchyPass& hierarchy,
		std::span<const Elv::Util::Aabb> bounds, bool flipV)
{
	if (!hierarchy.isValid()) {
		clearVerdicts();
		return 0u;
	}
	return recordHierarchy(commands, viewProjection, hierarchy.farthestImageHandle(),
		hierarchy.width(), hierarchy.height(), hierarchy.levelCount(), bounds,
		DepthPolarity::ZeroIsNear, Elv::Util::ClipDepthRange::ZeroToOne, flipV);
}

void HiZOcclusionConsumer::pushHistory(std::size_t count) noexcept
{
	if (history_.empty())
		return;
	VerdictFrame& frame = history_[historyHead_];
	const std::size_t copyCount = std::min(count, frame.verdicts.size());
	std::copy_n(verdicts_.begin(), copyCount, frame.verdicts.begin());
	std::fill(frame.verdicts.begin() + static_cast<std::ptrdiff_t>(copyCount),
		frame.verdicts.end(), 0u);
	frame.resolved = copyCount;
	frame.stamp = ++historyStamp_;
	historyHead_ = (historyHead_ + 1u) % history_.size();
	if (historyCount_ < history_.size())
		++historyCount_;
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
	pushHistory(count);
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
	pushHistory(count);
	return count;
}

void HiZOcclusionConsumer::clearVerdicts() noexcept
{
	std::fill(verdicts_.begin(), verdicts_.end(), 0u);
	resolved_ = 0;
	for (VerdictFrame& frame : history_) {
		std::fill(frame.verdicts.begin(), frame.verdicts.end(), 0u);
		frame.resolved = 0;
		frame.stamp = 0;
	}
	historyHead_ = 0;
	historyCount_ = 0;
	historyStamp_ = 0;
}

OcclusionVerdict HiZOcclusionConsumer::verdict(std::size_t candidate) const noexcept
{
	if (candidate >= resolved_) {
		return OcclusionVerdict::Unknown;
	}
	return verdicts_[candidate] != 0u ? OcclusionVerdict::Occluded : OcclusionVerdict::Visible;
}

OcclusionVerdict HiZOcclusionConsumer::verdictAtHistory(std::size_t age,
		std::size_t candidate) const noexcept
{
	if (age >= historyCount_ || history_.empty())
		return OcclusionVerdict::Unknown;
	const std::size_t index = (historyHead_ + history_.size() - 1u - age) % history_.size();
	const VerdictFrame& frame = history_[index];
	if (candidate >= frame.resolved)
		return OcclusionVerdict::Unknown;
	return frame.verdicts[candidate] != 0u ? OcclusionVerdict::Occluded
		: OcclusionVerdict::Visible;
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

void HiZOcclusionConsumer::onSlotReadback(const void* data, std::uint32_t size, void* userData)
{
	if (userData == nullptr) {
		return;
	}
	const auto* tag = static_cast<const ReadbackTag*>(userData);
	if (tag->consumer == nullptr) {
		return;
	}
	tag->consumer->applyReadback(data, size);
}

} // namespace Gfx
} // namespace Lotte
