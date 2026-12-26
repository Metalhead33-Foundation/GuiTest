#include "LteGpuAssetStreamer.hpp"
/**
 * @file LteGpuAssetStreamer.cpp
 * @brief Implements Lotte's Euphemy-to-Kaldi GPU asset scheduling bridge.
 */
#include <algorithm>
#include <cstring>
#include <utility>

namespace Lotte {
namespace Asset {
namespace {

bool isResidentCpuState(Euph::Asset::ResidencyState state)
{
	return state == Euph::Asset::ResidencyState::Resident || state == Euph::Asset::ResidencyState::Evictable;
}

bool isBytePayloadType(const std::string& type)
{
	return type.empty() || type == "bytes" || type == "blob" || type == "buffer";
}

bool isDecodeTargetPayloadType(const std::string& type)
{
	return type == "decode-target" || type == "image/decode-target" || type == "texture/decode-target";
}

std::uint64_t decodeTargetBytes(const Euph::Media::Image::DecodeTarget& target)
{
	std::uint64_t bytes = 0;
	for (const auto& frame : target.getFrames())
		bytes += static_cast<std::uint64_t>(frame.data.size());
	if (target.getPalette())
		bytes += static_cast<std::uint64_t>(target.getPalette()->data.size());
	return bytes;
}

bool isValidMipPyramid(const Euph::Media::Image::DecodeTarget& target) noexcept
{
	if (target.getIsAnimated() || target.getFrames().size() <= 1u)
		return false;
	const auto& frames = target.getFrames();
	if (frames[0].width == 0u || frames[0].height == 0u)
		return false;
	for (std::size_t i = 1; i < frames.size(); ++i) {
		const unsigned expectedW = std::max(1u, frames[i - 1].width / 2u);
		const unsigned expectedH = std::max(1u, frames[i - 1].height / 2u);
		if (frames[i].width != expectedW || frames[i].height != expectedH)
			return false;
	}
	return true;
}

std::uint8_t computeMaxMipCount(unsigned width, unsigned height, std::uint8_t cap) noexcept
{
	const std::uint8_t limit = std::max<std::uint8_t>(1, cap);
	unsigned extent = std::max(width, height);
	std::uint8_t levels = 1;
	while (extent > 1u && levels < limit && levels < 32u) {
		extent = std::max(1u, extent / 2u);
		++levels;
	}
	return levels;
}

std::shared_ptr<Euph::Media::Image::DecodeTarget> resolveMipPyramid(
		const std::shared_ptr<Euph::Media::Image::DecodeTarget>& target,
		std::uint8_t maxMipLevels)
{
	if (!target || target->getFrames().empty())
		return nullptr;
	if (isValidMipPyramid(*target))
		return target;
	return buildMipPyramidDecodeTarget(*target, std::max<std::uint8_t>(1, maxMipLevels));
}

std::uint64_t mipTailBytes(const Euph::Media::Image::DecodeTarget& pyramid,
		std::uint8_t startMip, std::uint8_t totalMips) noexcept
{
	std::uint64_t bytes = 0;
	const auto& frames = pyramid.getFrames();
	const std::size_t end = std::min<std::size_t>(totalMips, frames.size());
	for (std::size_t m = startMip; m < end; ++m)
		bytes += static_cast<std::uint64_t>(frames[m].data.size());
	return bytes;
}

std::uint64_t estimateProgressiveBytes(const GpuResourceRecord& record,
		const Euph::Asset::ResidentPayload& payload)
{
	if (!isDecodeTargetPayloadType(payload.type) || !payload.data)
		return 0;
	const auto target = std::static_pointer_cast<Euph::Media::Image::DecodeTarget>(payload.data);
	if (!target || target->getFrames().empty())
		return 0;
	const std::uint8_t maxMips = std::max<std::uint8_t>(1, record.textureOptions.mipLevels);
	const auto pyramid = resolveMipPyramid(target, maxMips);
	if (!pyramid || pyramid->getFrames().empty())
		return 0;
	const std::uint8_t totalMips = static_cast<std::uint8_t>(
		std::min<std::size_t>(pyramid->getFrames().size(), maxMips));
	const std::uint8_t startMip = std::min<std::uint8_t>(
		record.targetMipStart, static_cast<std::uint8_t>(totalMips - 1u));
	return mipTailBytes(*pyramid, startMip, totalMips);
}

std::uint64_t estimateUploadBytes(const GpuResourceRecord& record, const Euph::Asset::ResidentPayload& payload)
{
	if (record.kind == GpuResourceKind::Buffer) {
		if (!isBytePayloadType(payload.type) || !payload.data)
			return 0;
		if (payload.bytes != 0)
			return payload.bytes;
		const auto bytes = std::static_pointer_cast<std::vector<std::byte> >(payload.data);
		return bytes ? static_cast<std::uint64_t>(bytes->size()) : 0;
	}

	if (record.kind == GpuResourceKind::Texture) {
		if (record.textureOptions.progressiveMips)
			return estimateProgressiveBytes(record, payload);
		if (!isDecodeTargetPayloadType(payload.type) || !payload.data)
			return 0;
		if (payload.bytes != 0)
			return payload.bytes;
		const auto target = std::static_pointer_cast<Euph::Media::Image::DecodeTarget>(payload.data);
		return target ? decodeTargetBytes(*target) : 0;
	}

	return payload.bytes;
}

} // namespace

GpuCommandBatch::GpuCommandBatch(CommandBuffer& target, std::pmr::memory_resource* memory)
	: commands(&target)
{
	(void)memory;
	target.getCommandBuffer().onWriteBuffer([&](const auto& vec) {
		commandBegin = vec.size();
	});
}

GpuCommandBatch::GpuCommandBatch(GpuCommandBatch&& other) noexcept
	: commands(other.commands),
	  commandBegin(other.commandBegin),
	  retainedPayloads(std::move(other.retainedPayloads)),
	  uploads(std::move(other.uploads)),
	  destroys(std::move(other.destroys))
{
	other.commands = nullptr;
	other.commandBegin = 0;
}

GpuCommandBatch& GpuCommandBatch::operator=(GpuCommandBatch&& other) noexcept
{
	if (this == &other)
		return *this;
	commands = other.commands;
	commandBegin = other.commandBegin;
	retainedPayloads = std::move(other.retainedPayloads);
	uploads = std::move(other.uploads);
	destroys = std::move(other.destroys);
	other.commands = nullptr;
	other.commandBegin = 0;
	return *this;
}

bool GpuCommandBatch::empty() const noexcept
{
	return commandCount() == 0 && uploads.empty() && destroys.empty();
}

std::uint64_t GpuCommandBatch::uploadBytes() const noexcept
{
	std::uint64_t bytes = 0;
	for (const auto& upload : uploads)
		bytes += upload.gpuBytes;
	return bytes;
}

std::size_t GpuCommandBatch::commandCount() const noexcept
{
	if (!commands)
		return 0;
	std::size_t count = 0;
	commands->getCommandBuffer().onWriteBuffer([&](const auto& vec) {
		count = vec.size() >= commandBegin ? vec.size() - commandBegin : 0;
	});
	return count;
}

Euph::Asset::ResidentPayload makeDecodeTargetPayload(std::shared_ptr<Euph::Media::Image::DecodeTarget> target, std::uint64_t bytes)
{
	Euph::Asset::ResidentPayload payload;
	if (target && bytes == 0)
		bytes = decodeTargetBytes(*target);
	payload.data = std::move(target);
	payload.bytes = bytes;
	payload.type = "decode-target";
	return payload;
}

std::shared_ptr<Euph::Media::Image::DecodeTarget> buildMipPyramidDecodeTarget(
		const Euph::Media::Image::DecodeTarget& source, std::uint8_t maxMipLevels)
{
	auto out = std::make_shared<Euph::Media::Image::DecodeTarget>(source.getMemResource());
	out->setFormat(source.getFormat());
	out->setIsAnimated(false);
	out->setDelayTime(std::nullopt);
	if (source.getFrames().empty())
		return out;

	const std::uint8_t limit = std::max<std::uint8_t>(1, maxMipLevels);
	if (isValidMipPyramid(source)) {
		const std::size_t count = std::min<std::size_t>(source.getFrames().size(), limit);
		for (std::size_t i = 0; i < count; ++i) {
			const auto& src = source.getFrame(i);
			auto& dst = out->addFrame(src.width, src.height);
			dst.stride = src.stride;
			dst.data = src.data;
		}
		return out;
	}

	const auto& base = source.getFrame(0);
	auto& dst0 = out->addFrame(base.width, base.height);
	dst0.stride = base.stride;
	dst0.data = base.data;
	if (source.getFormat() != Euph::Media::Image::Format::RGBA8U
		|| base.width == 0u || base.height == 0u) {
		return out;
	}

	const std::uint8_t totalLevels = computeMaxMipCount(base.width, base.height, limit);
	for (std::uint8_t level = 1; level < totalLevels; ++level) {
		const unsigned prevW = out->getFrame(level - 1u).width;
		const unsigned prevH = out->getFrame(level - 1u).height;
		const unsigned w = std::max(1u, prevW / 2u);
		const unsigned h = std::max(1u, prevH / 2u);
		out->addFrame(w, h).allocate(Euph::Media::Image::Format::RGBA8U, w, h);
		const auto& prev = out->getFrame(level - 1u);
		auto& next = out->getFrame(level);
		const std::size_t prevStride = prev.stride != 0u ? prev.stride : static_cast<std::size_t>(prev.width) * 4u;
		const std::size_t nextStride = next.stride != 0u ? next.stride : static_cast<std::size_t>(w) * 4u;
		for (unsigned y = 0; y < h; ++y) {
			for (unsigned x = 0; x < w; ++x) {
				const unsigned x0 = std::min(x * 2u, prev.width - 1u);
				const unsigned x1 = std::min(x0 + 1u, prev.width - 1u);
				const unsigned y0 = std::min(y * 2u, prev.height - 1u);
				const unsigned y1 = std::min(y0 + 1u, prev.height - 1u);
				const std::byte* p00 = prev.data.data() + y0 * prevStride + x0 * 4u;
				const std::byte* p10 = prev.data.data() + y0 * prevStride + x1 * 4u;
				const std::byte* p01 = prev.data.data() + y1 * prevStride + x0 * 4u;
				const std::byte* p11 = prev.data.data() + y1 * prevStride + x1 * 4u;
				std::byte* dst = next.data.data() + y * nextStride + x * 4u;
				for (std::size_t c = 0; c < 4u; ++c) {
					const unsigned sum = static_cast<unsigned>(std::to_integer<std::uint8_t>(p00[c]))
						+ static_cast<unsigned>(std::to_integer<std::uint8_t>(p10[c]))
						+ static_cast<unsigned>(std::to_integer<std::uint8_t>(p01[c]))
						+ static_cast<unsigned>(std::to_integer<std::uint8_t>(p11[c]));
					dst[c] = static_cast<std::byte>((sum + 2u) / 4u);
				}
			}
		}
	}
	return out;
}

GpuAssetStreamer::GpuAssetStreamer(Euph::Asset::ResourceRegistry& resourceRegistry, Kld::HandleId firstHandleId)
	: cpuRegistry(resourceRegistry),
	  handleMemory(std::pmr::get_default_resource()),
	  opMemory(std::pmr::get_default_resource()),
	  commandHub(handleMemory, opMemory)
{
	for (Kld::HandleId id = 1; id < firstHandleId; ++id)
		(void)commandHub.acquireId(Kld::ResourceHandleKind::Buffer);
}

void GpuAssetStreamer::setProgressCallback(GpuStreamProgressCallback callback)
{
	progressCallback = std::move(callback);
	notifyProgress();
}

void GpuAssetStreamer::notifyProgress(Euph::Asset::AssetId lastAssetId,
	GpuResidencyState lastState, GpuResourceKind lastKind)
{
	if (!progressCallback)
		return;
	GpuStreamProgress progress;
	progress.totalResources = records.size();
	progress.pendingUploads = uploadQueue.size();
	progress.pendingDestroys = destroyQueue.size();
	progress.usageBytes = currentUsage();
	progress.budgetBytes = gpuBudgetBytes;
	progress.lastAssetId = lastAssetId;
	progress.lastState = lastState;
	progress.lastKind = lastKind;
	for (const auto& [id, record] : records) {
		(void)id;
		switch (record.state) {
		case GpuResidencyState::Resident:
		case GpuResidencyState::Evictable:
			++progress.residentResources;
			break;
		case GpuResidencyState::QueuedUpload:
		case GpuResidencyState::QueuedDestroy:
			++progress.queuedResources;
			break;
		case GpuResidencyState::RecordedUpload:
		case GpuResidencyState::RecordedDestroy:
			++progress.recordedResources;
			break;
		case GpuResidencyState::Failed:
			++progress.failedResources;
			break;
		default:
			break;
		}
	}
	progressCallback(progress);
}

GpuResourceRecord& GpuAssetStreamer::ensureRecord(Euph::Asset::AssetId id, GpuResourceKind kind)
{
	auto [it, inserted] = records.emplace(id, GpuResourceRecord {});
	if (inserted)
		it->second.assetId = id;
	if (it->second.handle == 0)
		it->second.kind = kind;
	return it->second;
}

const GpuResourceRecord* GpuAssetStreamer::lookup(Euph::Asset::AssetId id) const
{
	const auto it = records.find(id);
	return it == records.end() ? nullptr : &it->second;
}

GpuResourceRecord* GpuAssetStreamer::lookup(Euph::Asset::AssetId id)
{
	const auto it = records.find(id);
	return it == records.end() ? nullptr : &it->second;
}

bool GpuAssetStreamer::queueUpload(Euph::Asset::AssetId id)
{
	if (std::find(uploadQueue.begin(), uploadQueue.end(), id) == uploadQueue.end())
		uploadQueue.push_back(id);
	return true;
}

bool GpuAssetStreamer::queueDestroy(Euph::Asset::AssetId id)
{
	if (std::find(destroyQueue.begin(), destroyQueue.end(), id) == destroyQueue.end())
		destroyQueue.push_back(id);
	return true;
}

void GpuAssetStreamer::removeQueuedUpload(Euph::Asset::AssetId id)
{
	uploadQueue.erase(std::remove(uploadQueue.begin(), uploadQueue.end(), id), uploadQueue.end());
}

void GpuAssetStreamer::removeQueuedDestroy(Euph::Asset::AssetId id)
{
	destroyQueue.erase(std::remove(destroyQueue.begin(), destroyQueue.end(), id), destroyQueue.end());
}

void GpuAssetStreamer::failRecord(GpuResourceRecord& record, GpuFailureReason reason, std::string message)
{
	record.state = GpuResidencyState::Failed;
	record.failureReason = reason;
	record.failureMessage = std::move(message);
	record.handle = 0;
	record.gpuBytes = 0;
	record.totalMipLevels = 0;
	record.residentMipStart = 0;
	record.recordedMipStart = 0;
	record.previousMipStart = 0;
	record.previousGpuBytes = 0;
	record.inPlaceUpdate = false;
	removeQueuedUpload(record.assetId);
	removeQueuedDestroy(record.assetId);
}

bool GpuAssetStreamer::canUseCpuPayload(Euph::Asset::AssetId id, const Euph::Asset::ResidentPayload*& payload, GpuResourceRecord& record)
{
	if (!cpuRegistry.isAlive(id)) {
		failRecord(record, GpuFailureReason::CpuResourceMissing, "CPU resource is not known to Euphemy");
		return false;
	}
	if (!isResidentCpuState(cpuRegistry.state(id))) {
		failRecord(record, GpuFailureReason::CpuResourceNotResident, "CPU resource is not resident");
		return false;
	}
	payload = cpuRegistry.payload(id);
	if (!payload || !*payload) {
		failRecord(record, GpuFailureReason::PayloadMissing, "CPU resident resource has no retained payload");
		return false;
	}
	return true;
}

bool GpuAssetStreamer::recordBufferUpload(GpuCommandBatch& batch, GpuResourceRecord& record, const Euph::Asset::ResidentPayload& payload)
{
	if (!isBytePayloadType(payload.type)) {
		failRecord(record, GpuFailureReason::UnsupportedPayloadType, "Buffer uploads require a bytes/blob/buffer payload");
		return false;
	}
	const auto bytes = std::static_pointer_cast<std::vector<std::byte> >(payload.data);
	if (!bytes) {
		failRecord(record, GpuFailureReason::PayloadMissing, "Buffer upload payload is empty");
		return false;
	}
	if (bytes->size() > std::numeric_limits<std::uint32_t>::max()) {
		failRecord(record, GpuFailureReason::PayloadTooLarge, "Buffer upload exceeds Kaldi's 32-bit buffer size");
		return false;
	}

	auto buffer = KldOopDetail::createBuffer(*batch.commands, static_cast<std::uint32_t>(bytes->size()), record.bufferOptions.policy, bytes->empty() ? nullptr : bytes->data());
	record.handle = buffer.release();
	record.gpuBytes = payload.bytes != 0 ? payload.bytes : static_cast<std::uint64_t>(bytes->size());
	record.state = GpuResidencyState::RecordedUpload;
	record.failureReason = GpuFailureReason::None;
	record.failureMessage.clear();
	batch.retainedPayloads.push_back(payload.data);
	batch.uploads.push_back({ record.assetId, record.kind, record.handle, record.gpuBytes });
	return true;
}

bool GpuAssetStreamer::recordTextureUpload(GpuCommandBatch& batch, GpuResourceRecord& record, const Euph::Asset::ResidentPayload& payload)
{
	if (!isDecodeTargetPayloadType(payload.type)) {
		failRecord(record, GpuFailureReason::UnsupportedPayloadType, "Texture uploads require a DecodeTarget payload");
		return false;
	}
	const auto target = std::static_pointer_cast<Euph::Media::Image::DecodeTarget>(payload.data);
	if (!target) {
		failRecord(record, GpuFailureReason::PayloadMissing, "Texture upload payload is empty");
		return false;
	}

	if (record.textureOptions.progressiveMips) {
		if (target->getFrames().empty()) {
			failRecord(record, GpuFailureReason::PayloadMissing, "Progressive texture payload has no frames");
			return false;
		}
		const std::uint8_t maxMips = std::max<std::uint8_t>(1, record.textureOptions.mipLevels);
		const auto pyramid = resolveMipPyramid(target, maxMips);
		if (!pyramid || pyramid->getFrames().empty()) {
			failRecord(record, GpuFailureReason::PayloadMissing, "Failed to build mip pyramid for progressive texture");
			return false;
		}
		const std::uint8_t totalMips = static_cast<std::uint8_t>(
			std::min<std::size_t>(pyramid->getFrames().size(), maxMips));
		const std::uint8_t startMip = std::min<std::uint8_t>(
			record.targetMipStart, static_cast<std::uint8_t>(totalMips - 1u));
		const std::uint8_t residentCount = static_cast<std::uint8_t>(totalMips - startMip);
		const auto& topFrame = pyramid->getFrame(startMip);
		const std::uint64_t bytes = mipTailBytes(*pyramid, startMip, totalMips);
		const auto format = pyramid->getFormat();
		const auto width = static_cast<std::uint16_t>(topFrame.width);
		const auto height = static_cast<std::uint16_t>(topFrame.height);

		if (record.handle != 0) {
			record.previousMipStart = record.residentMipStart;
			record.previousGpuBytes = record.gpuBytes;
			record.inPlaceUpdate = true;
			batch.commands->push({ Kld::Opcode::ResizeTexture2D,
				{ .opResizeTexture2D = { record.handle, format, residentCount, false, width, height } } });
			for (std::uint8_t m = startMip; m < totalMips; ++m) {
				const auto& frame = pyramid->getFrame(m);
				const auto relMip = static_cast<std::uint8_t>(m - startMip);
				batch.commands->push({ Kld::Opcode::UpdateTexture2D,
					{ .opUpdateTexture2D = { record.handle, format, relMip, 0u, 0u,
						static_cast<std::uint16_t>(frame.width),
						static_cast<std::uint16_t>(frame.height),
						frame.data.empty() ? nullptr : frame.data.data() } } });
			}
		} else {
			record.previousMipStart = startMip;
			record.previousGpuBytes = 0;
			record.inPlaceUpdate = false;
			auto texture = KldOopDetail::createTexture2D(*batch.commands, format, residentCount,
				false, width, height, topFrame.data.empty() ? nullptr : topFrame.data.data());
			record.handle = texture.release();
			for (std::uint8_t m = static_cast<std::uint8_t>(startMip + 1u); m < totalMips; ++m) {
				const auto& frame = pyramid->getFrame(m);
				const auto relMip = static_cast<std::uint8_t>(m - startMip);
				batch.commands->push({ Kld::Opcode::UpdateTexture2D,
					{ .opUpdateTexture2D = { record.handle, format, relMip, 0u, 0u,
						static_cast<std::uint16_t>(frame.width),
						static_cast<std::uint16_t>(frame.height),
						frame.data.empty() ? nullptr : frame.data.data() } } });
			}
		}
		record.totalMipLevels = totalMips;
		record.recordedMipStart = startMip;
		record.gpuBytes = bytes;
		record.state = GpuResidencyState::RecordedUpload;
		record.failureReason = GpuFailureReason::None;
		record.failureMessage.clear();
		batch.retainedPayloads.push_back(pyramid);
		batch.uploads.push_back({ record.assetId, record.kind, record.handle, record.gpuBytes });
		return true;
	}

	// The caller asks for a full mip chain (`mipLevels` is an upper bound); clamp it to what
	// the decoded dimensions can actually hold, otherwise `GL_TEXTURE_MAX_LEVEL` would name
	// levels that do not exist and a backend might reject the texture.
	std::uint8_t mipLevels = std::max<std::uint8_t>(1, record.textureOptions.mipLevels);
	if (!target->getFrames().empty()) {
		const Euph::Media::Image::Frame& frame = target->getFrames().front();
		mipLevels = std::min(mipLevels, computeMaxMipCount(frame.width, frame.height, 32));
	}
	auto texture = KldOopDetail::createTexture2DFromDecodeTarget(*batch.commands, target.get(),
			mipLevels, record.textureOptions.generateMipmaps && mipLevels > 1);
	record.handle = texture.release();
	record.gpuBytes = payload.bytes != 0 ? payload.bytes : decodeTargetBytes(*target);
	record.totalMipLevels = mipLevels;
	record.residentMipStart = 0;
	record.recordedMipStart = 0;
	record.inPlaceUpdate = false;
	record.state = GpuResidencyState::RecordedUpload;
	record.failureReason = GpuFailureReason::None;
	record.failureMessage.clear();
	batch.retainedPayloads.push_back(payload.data);
	batch.uploads.push_back({ record.assetId, record.kind, record.handle, record.gpuBytes });
	return true;
}

bool GpuAssetStreamer::recordDestroy(GpuCommandBatch& batch, GpuResourceRecord& record)
{
	if (record.handle == 0)
		return false;

	switch (record.kind) {
		case GpuResourceKind::Buffer:
			batch.commands->freeId(Kld::ResourceHandleKind::Buffer, record.handle);
			batch.commands->push({ Kld::Opcode::DestroyBufferObject, { .opDestroy = { record.handle } } });
			break;
		case GpuResourceKind::Texture:
			batch.commands->freeId(Kld::ResourceHandleKind::Texture, record.handle);
			batch.commands->push({ Kld::Opcode::DestroyTexture, { .opDestroy = { record.handle } } });
			break;
		case GpuResourceKind::Image:
			batch.commands->freeId(Kld::ResourceHandleKind::Image, record.handle);
			batch.commands->push({ Kld::Opcode::DestroyImage, { .opDestroyImage = { record.handle } } });
			break;
	}
	record.state = GpuResidencyState::RecordedDestroy;
	record.failureReason = GpuFailureReason::None;
	record.failureMessage.clear();
	batch.destroys.push_back({ record.assetId, record.kind, record.handle, record.gpuBytes });
	return true;
}

std::vector<GpuResourceRecord*> GpuAssetStreamer::uploadCandidates()
{
	std::vector<GpuResourceRecord*> result;
	result.reserve(uploadQueue.size());
	for (Euph::Asset::AssetId id : uploadQueue) {
		GpuResourceRecord* record = lookup(id);
		if (record && record->state == GpuResidencyState::QueuedUpload)
			result.push_back(record);
	}
	std::sort(result.begin(), result.end(), [](const GpuResourceRecord* left, const GpuResourceRecord* right) {
		if (left->priority.value != right->priority.value)
			return left->priority.value > right->priority.value;
		if (left->lastTouchedFrame != right->lastTouchedFrame)
			return left->lastTouchedFrame < right->lastTouchedFrame;
		return left->assetId < right->assetId;
	});
	return result;
}

std::vector<GpuResourceRecord*> GpuAssetStreamer::evictionCandidates()
{
	std::vector<GpuResourceRecord*> result;
	result.reserve(records.size());
	for (auto& [id, record] : records) {
		(void)id;
		if (record.state == GpuResidencyState::Evictable && record.handle != 0 && !record.pinned && record.strongRefs == 0)
			result.push_back(&record);
	}
	std::sort(result.begin(), result.end(), [](const GpuResourceRecord* left, const GpuResourceRecord* right) {
		if (left->priority.value != right->priority.value)
			return left->priority.value < right->priority.value;
		if (left->lastTouchedFrame != right->lastTouchedFrame)
			return left->lastTouchedFrame < right->lastTouchedFrame;
		if (left->gpuBytes != right->gpuBytes)
			return left->gpuBytes > right->gpuBytes;
		return left->assetId < right->assetId;
	});
	return result;
}

bool GpuAssetStreamer::requestBuffer(Euph::Asset::AssetId id, BufferUploadOptions options, Euph::Asset::StreamPriority priority)
{
	if (id == 0)
		return false;
	GpuResourceRecord& record = ensureRecord(id, GpuResourceKind::Buffer);
	if (record.handle != 0 && record.kind != GpuResourceKind::Buffer)
		return false;
	if (record.state == GpuResidencyState::RecordedUpload || record.state == GpuResidencyState::QueuedDestroy || record.state == GpuResidencyState::RecordedDestroy)
		return false;
	record.kind = GpuResourceKind::Buffer;
	record.bufferOptions = options;
	record.priority = priority;
	if (record.state == GpuResidencyState::Resident || record.state == GpuResidencyState::Evictable)
		return true;
	record.state = GpuResidencyState::QueuedUpload;
	record.failureReason = GpuFailureReason::None;
	record.failureMessage.clear();
	const bool queued = queueUpload(id);
	notifyProgress(id, record.state, record.kind);
	return queued;
}

bool GpuAssetStreamer::requestTexture(Euph::Asset::AssetId id, TextureUploadOptions options, Euph::Asset::StreamPriority priority)
{
	if (id == 0)
		return false;
	GpuResourceRecord& record = ensureRecord(id, GpuResourceKind::Texture);
	if (record.handle != 0 && record.kind != GpuResourceKind::Texture)
		return false;
	if (record.state == GpuResidencyState::RecordedUpload || record.state == GpuResidencyState::QueuedDestroy || record.state == GpuResidencyState::RecordedDestroy)
		return false;
	record.kind = GpuResourceKind::Texture;
	record.textureOptions = options;
	record.priority = priority;
	if (record.state == GpuResidencyState::Resident || record.state == GpuResidencyState::Evictable)
		return true;
	record.targetMipStart = options.progressiveMips ? options.initialMipStart : 0;
	record.state = GpuResidencyState::QueuedUpload;
	record.failureReason = GpuFailureReason::None;
	record.failureMessage.clear();
	const bool queued = queueUpload(id);
	notifyProgress(id, record.state, record.kind);
	return queued;
}

bool GpuAssetStreamer::requestTextureMipLevel(Euph::Asset::AssetId id, std::uint8_t targetMipStart, Euph::Asset::StreamPriority priority)
{
	GpuResourceRecord* record = lookup(id);
	if (!record || record->kind != GpuResourceKind::Texture || !record->textureOptions.progressiveMips)
		return false;
	if (record->state == GpuResidencyState::RecordedUpload
		|| record->state == GpuResidencyState::QueuedDestroy
		|| record->state == GpuResidencyState::RecordedDestroy)
		return false;
	record->priority = priority;
	const std::uint8_t clampedTarget = record->totalMipLevels > 0u
		? std::min<std::uint8_t>(targetMipStart, static_cast<std::uint8_t>(record->totalMipLevels - 1u))
		: targetMipStart;
	if (record->handle != 0
		&& (record->state == GpuResidencyState::Resident || record->state == GpuResidencyState::Evictable)
		&& clampedTarget == record->residentMipStart) {
		return true;
	}
	record->targetMipStart = clampedTarget;
	record->state = GpuResidencyState::QueuedUpload;
	record->failureReason = GpuFailureReason::None;
	record->failureMessage.clear();
	const bool queued = queueUpload(id);
	notifyProgress(id, record->state, record->kind);
	return queued;
}

std::size_t GpuAssetStreamer::requestDestroyAll()
{
	std::size_t queued = 0;
	for (auto& [id, record] : records) {
		(void)id;
		if (record.handle == 0)
			continue;
		if (record.state == GpuResidencyState::QueuedDestroy
			|| record.state == GpuResidencyState::RecordedDestroy)
			continue;
		record.pinned = false;
		record.strongRefs = 0;
		record.state = GpuResidencyState::QueuedDestroy;
		if (queueDestroy(record.assetId))
			++queued;
	}
	return queued;
}

bool GpuAssetStreamer::cancelUpload(Euph::Asset::AssetId id)
{
	GpuResourceRecord* record = lookup(id);
	if (!record || record->state != GpuResidencyState::QueuedUpload)
		return false;
	if (record->handle != 0) {
		record->state = GpuResidencyState::Resident;
		record->targetMipStart = record->residentMipStart;
	} else {
		record->state = GpuResidencyState::Missing;
	}
	removeQueuedUpload(id);
	return true;
}

bool GpuAssetStreamer::makeEvictable(Euph::Asset::AssetId id)
{
	GpuResourceRecord* record = lookup(id);
	if (!record)
		return false;
	if (record->state == GpuResidencyState::Evictable)
		return true;
	if (record->state != GpuResidencyState::Resident)
		return false;
	record->state = GpuResidencyState::Evictable;
	return true;
}

bool GpuAssetStreamer::requestEvict(Euph::Asset::AssetId id)
{
	GpuResourceRecord* record = lookup(id);
	if (!record)
		return false;
	if (record->state == GpuResidencyState::QueuedUpload)
		return cancelUpload(id);
	if ((record->state != GpuResidencyState::Resident && record->state != GpuResidencyState::Evictable) || record->handle == 0)
		return false;
	if (record->pinned || record->strongRefs != 0)
		return false;
	record->state = GpuResidencyState::QueuedDestroy;
	return queueDestroy(id);
}

void GpuAssetStreamer::pin(Euph::Asset::AssetId id)
{
	if (GpuResourceRecord* record = lookup(id))
		record->pinned = true;
}

void GpuAssetStreamer::unpin(Euph::Asset::AssetId id)
{
	if (GpuResourceRecord* record = lookup(id))
		record->pinned = false;
}

bool GpuAssetStreamer::retain(Euph::Asset::AssetId id)
{
	GpuResourceRecord* record = lookup(id);
	if (!record || record->state == GpuResidencyState::Missing || record->state == GpuResidencyState::Failed)
		return false;
	++record->strongRefs;
	return true;
}

bool GpuAssetStreamer::release(Euph::Asset::AssetId id)
{
	GpuResourceRecord* record = lookup(id);
	if (!record || record->strongRefs == 0)
		return false;
	--record->strongRefs;
	return true;
}

std::uint32_t GpuAssetStreamer::strongRefs(Euph::Asset::AssetId id) const
{
	const GpuResourceRecord* record = lookup(id);
	return record ? record->strongRefs : 0;
}

bool GpuAssetStreamer::touch(Euph::Asset::AssetId id, std::uint64_t frameIndex)
{
	GpuResourceRecord* record = lookup(id);
	if (!record)
		return false;
	record->lastTouchedFrame = frameIndex;
	return true;
}

void GpuAssetStreamer::setPriority(Euph::Asset::AssetId id, Euph::Asset::StreamPriority priority)
{
	if (GpuResourceRecord* record = lookup(id))
		record->priority = priority;
}

void GpuAssetStreamer::setBudget(std::uint64_t bytes) noexcept
{
	gpuBudgetBytes = bytes;
}

std::uint64_t GpuAssetStreamer::budget() const noexcept
{
	return gpuBudgetBytes;
}

std::uint64_t GpuAssetStreamer::currentUsage() const noexcept
{
	std::uint64_t bytes = 0;
	for (const auto& [id, record] : records) {
		(void)id;
		if (record.handle != 0)
			bytes += record.gpuBytes;
	}
	return bytes;
}

GpuCommandBatch GpuAssetStreamer::recordUploads(std::uint64_t maxUploadBytes, std::pmr::memory_resource* memory)
{
	GpuCommandBatch batch(commandHub, memory);
	if (maxUploadBytes == 0)
		return batch;

	std::uint64_t recordedBytes = 0;
	std::uint64_t projectedUsage = currentUsage();
	for (GpuResourceRecord* record : uploadCandidates()) {
		const Euph::Asset::ResidentPayload* payload = nullptr;
		if (!canUseCpuPayload(record->assetId, payload, *record))
			continue;

		const std::uint64_t estimatedBytes = estimateUploadBytes(*record, *payload);
		const std::uint64_t existingBytes = record->handle != 0 ? record->gpuBytes : 0;
		const std::uint64_t deltaBytes = estimatedBytes > existingBytes ? estimatedBytes - existingBytes : 0;
		if (estimatedBytes > gpuBudgetBytes) {
			if (record->handle == 0) {
				failRecord(*record, GpuFailureReason::BudgetExceeded, "GPU resource is larger than the configured budget");
			} else {
				record->state = GpuResidencyState::Resident;
				record->targetMipStart = record->residentMipStart;
				record->failureReason = GpuFailureReason::BudgetExceeded;
				record->failureMessage = "Requested mip level is larger than the configured budget";
				removeQueuedUpload(record->assetId);
			}
			continue;
		}
		if (recordedBytes + deltaBytes > maxUploadBytes)
			continue;
		// Make room before recording the create command: evicting first keeps the batch's command
		// order (destroy old, create new) legal and lets the budget govern replacements instead of
		// silently postponing an upload forever. Only `Evictable`, unpinned, unreferenced handles
		// are candidates; the caller marks resources unused through `makeEvictable`.
		if (projectedUsage + deltaBytes > gpuBudgetBytes) {
			for (GpuResourceRecord* candidate : evictionCandidates()) {
				if (projectedUsage + deltaBytes <= gpuBudgetBytes)
					break;
				if (candidate->assetId == record->assetId)
					continue;
				const std::uint64_t candidateBytes = candidate->gpuBytes;
				if (recordDestroy(batch, *candidate))
					projectedUsage = projectedUsage > candidateBytes
						? projectedUsage - candidateBytes : 0;
			}
		}
		if (projectedUsage + deltaBytes > gpuBudgetBytes) {
			if (record->handle == 0) {
				failRecord(*record, GpuFailureReason::BudgetExceeded,
					"no evictable GPU resource can make room for this upload");
			} else {
				record->state = GpuResidencyState::Resident;
				record->targetMipStart = record->residentMipStart;
				record->failureReason = GpuFailureReason::BudgetExceeded;
				record->failureMessage = "no evictable GPU resource can make room for this mip upgrade";
				removeQueuedUpload(record->assetId);
			}
			continue;
		}

		bool recorded = false;
		switch (record->kind) {
			case GpuResourceKind::Buffer: recorded = recordBufferUpload(batch, *record, *payload); break;
			case GpuResourceKind::Texture: recorded = recordTextureUpload(batch, *record, *payload); break;
			case GpuResourceKind::Image: break;
		}

		if (recorded) {
			const std::uint64_t newBytes = record->gpuBytes;
			const std::uint64_t addedBytes = newBytes > existingBytes ? newBytes - existingBytes : 0;
			const std::uint64_t freedBytes = existingBytes > newBytes ? existingBytes - newBytes : 0;
			recordedBytes += addedBytes;
			projectedUsage = projectedUsage + addedBytes > freedBytes
				? projectedUsage + addedBytes - freedBytes : 0;
			removeQueuedUpload(record->assetId);
		}
	}
	notifyProgress();
	return batch;
}

void GpuAssetStreamer::commitUploads(const GpuCommandBatch& batch)
{
	for (const auto& upload : batch.uploads) {
		GpuResourceRecord* record = lookup(upload.assetId);
		if (!record || record->state != GpuResidencyState::RecordedUpload || record->handle != upload.handle)
			continue;
		record->state = GpuResidencyState::Resident;
		record->gpuBytes = upload.gpuBytes;
		record->previousGpuBytes = upload.gpuBytes;
		record->residentMipStart = record->recordedMipStart;
		record->previousMipStart = record->residentMipStart;
		record->inPlaceUpdate = false;
		record->failureReason = GpuFailureReason::None;
		record->failureMessage.clear();
	}
	notifyProgress();
}

void GpuAssetStreamer::failUploads(const GpuCommandBatch& batch, GpuFailureReason reason, std::string message)
{
	for (const auto& upload : batch.uploads) {
		GpuResourceRecord* record = lookup(upload.assetId);
		if (!record || record->state != GpuResidencyState::RecordedUpload || record->handle != upload.handle)
			continue;
		if (record->inPlaceUpdate && record->handle != 0) {
			record->state = GpuResidencyState::Resident;
			record->gpuBytes = record->previousGpuBytes;
			record->residentMipStart = record->previousMipStart;
			record->recordedMipStart = record->residentMipStart;
			record->targetMipStart = record->residentMipStart;
			record->inPlaceUpdate = false;
			record->failureReason = reason;
			record->failureMessage = message;
		} else {
			failRecord(*record, reason, message);
		}
	}
	notifyProgress();
}

GpuCommandBatch GpuAssetStreamer::recordEvictions(std::size_t maxDestroyCount, std::pmr::memory_resource* memory)
{
	GpuCommandBatch batch(commandHub, memory);
	if (maxDestroyCount == 0)
		return batch;

	std::size_t recordedCount = 0;
	std::uint64_t projectedUsage = currentUsage();
	const auto queued = destroyQueue;
	for (Euph::Asset::AssetId id : queued) {
		if (recordedCount >= maxDestroyCount)
			return batch;
		GpuResourceRecord* record = lookup(id);
		if (!record || record->state != GpuResidencyState::QueuedDestroy)
			continue;
		const std::uint64_t bytes = record->gpuBytes;
		if (recordDestroy(batch, *record)) {
			projectedUsage = projectedUsage > bytes ? projectedUsage - bytes : 0;
			removeQueuedDestroy(id);
			++recordedCount;
		}
	}

	if (projectedUsage <= gpuBudgetBytes)
		return batch;

	for (GpuResourceRecord* record : evictionCandidates()) {
		if (recordedCount >= maxDestroyCount || projectedUsage <= gpuBudgetBytes)
			break;
		const std::uint64_t bytes = record->gpuBytes;
		if (recordDestroy(batch, *record)) {
			projectedUsage = projectedUsage > bytes ? projectedUsage - bytes : 0;
			++recordedCount;
		}
	}
	notifyProgress();
	return batch;
}

void GpuAssetStreamer::commitEvictions(const GpuCommandBatch& batch)
{
	for (const auto& destroy : batch.destroys) {
		GpuResourceRecord* record = lookup(destroy.assetId);
		if (!record || record->state != GpuResidencyState::RecordedDestroy || record->handle != destroy.handle)
			continue;
		record->state = GpuResidencyState::Missing;
		record->handle = 0;
		record->gpuBytes = 0;
		record->strongRefs = 0;
		record->failureReason = GpuFailureReason::None;
		record->failureMessage.clear();
	}
	notifyProgress();
}

void GpuAssetStreamer::failEvictions(const GpuCommandBatch& batch, std::string message)
{
	for (const auto& destroy : batch.destroys) {
		GpuResourceRecord* record = lookup(destroy.assetId);
		if (!record || record->state != GpuResidencyState::RecordedDestroy || record->handle != destroy.handle)
			continue;
		record->state = GpuResidencyState::Evictable;
		record->failureReason = GpuFailureReason::BackendRejected;
		record->failureMessage = message;
	}
	notifyProgress();
}

const GpuResourceRecord* GpuAssetStreamer::find(Euph::Asset::AssetId id) const
{
	return lookup(id);
}

GpuResidencyState GpuAssetStreamer::state(Euph::Asset::AssetId id) const
{
	const GpuResourceRecord* record = lookup(id);
	return record ? record->state : GpuResidencyState::Missing;
}

GpuFailureReason GpuAssetStreamer::failureReason(Euph::Asset::AssetId id) const
{
	const GpuResourceRecord* record = lookup(id);
	return record ? record->failureReason : GpuFailureReason::None;
}

const std::string& GpuAssetStreamer::failureMessage(Euph::Asset::AssetId id) const
{
	static const std::string empty;
	const GpuResourceRecord* record = lookup(id);
	return record ? record->failureMessage : empty;
}

std::optional<Kld::HandleId> GpuAssetStreamer::handle(Euph::Asset::AssetId id) const
{
	const GpuResourceRecord* record = lookup(id);
	if (!record || record->handle == 0)
		return std::nullopt;
	if (record->state == GpuResidencyState::Resident
		|| record->state == GpuResidencyState::Evictable
		|| (record->inPlaceUpdate && record->state == GpuResidencyState::RecordedUpload))
		return record->handle;
	return std::nullopt;
}

std::uint8_t GpuAssetStreamer::residentMipStart(Euph::Asset::AssetId id) const noexcept
{
	const GpuResourceRecord* record = lookup(id);
	return record ? record->residentMipStart : 0;
}

std::uint8_t GpuAssetStreamer::totalMipLevels(Euph::Asset::AssetId id) const noexcept
{
	const GpuResourceRecord* record = lookup(id);
	return record ? record->totalMipLevels : 0;
}

std::size_t GpuAssetStreamer::pendingUploads() const noexcept
{
	return uploadQueue.size();
}

std::size_t GpuAssetStreamer::pendingDestroys() const noexcept
{
	return destroyQueue.size();
}

} // namespace Asset
} // namespace Lotte
