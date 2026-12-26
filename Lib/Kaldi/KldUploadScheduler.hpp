#ifndef KLDUPLOADSCHEDULER_HPP
#define KLDUPLOADSCHEDULER_HPP
/**
 * @file KldUploadScheduler.hpp
 * @brief Portable time-sliced staging upload queue shared by Kaldi backends.
 *
 * Copies incoming upload payloads into queue-owned storage so caller pointers may expire across
 * frames while `flush()` drains work up to @ref Kld::StagingUploadBudget (always making forward
 * progress with at least one request when non-empty).
 */
#include <Kaldi/KaldiOperation.hpp>
#include <Kaldi/KldHal.hpp>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <span>
#include <vector>

namespace Kld {

/** @brief Category of a queued staging upload request. */
enum class StagedUploadKind : uint8_t {
	BufferUpdate = 0,  ///< `OpUpdateBufferObject` staged copy.
	Texture2DUpdate = 1 ///< `OpUpdateTexture2D` staged copy.
};

/** @brief Self-contained upload request owned by @ref TimeSlicedUploadQueue. */
struct StagedUploadRequest {
	StagedUploadKind kind = StagedUploadKind::BufferUpdate;
	HandleId handle = 0;
	uint32_t offset = 0;
	TextureFormat format = TextureFormat::INVALID;
	uint8_t mipLevel = 0;
	uint16_t x = 0;
	uint16_t y = 0;
	uint16_t width = 0;
	uint16_t height = 0;
	std::vector<std::byte> payload;
};

/**
 * @brief FIFO time-sliced staging upload queue with per-flush byte/count budgets and handle cancellation.
 */
class TimeSlicedUploadQueue {
public:
	/** @brief Sets the per-flush byte and request limits (`0` = unlimited). */
	void setBudget(StagingUploadBudget budget) noexcept { budget_ = budget; }
	/** @brief Returns the configured budget. */
	[[nodiscard]] StagingUploadBudget budget() const noexcept { return budget_; }
	/** @brief Returns true when either a byte or count cap is active. */
	[[nodiscard]] bool isBudgeted() const noexcept
	{
		return budget_.maxBytesPerFlush > 0u || budget_.maxUploadsPerFlush > 0u;
	}
	/** @brief Records whether execution targets a dedicated transfer queue. */
	void setUsedDedicatedTransferQueue(bool dedicated) noexcept
	{
		stats_.usedDedicatedTransferQueue = dedicated;
	}

	/** @brief Copies and queues a buffer range update. */
	void enqueueBufferUpdate(HandleId id, uint32_t offset, std::span<const std::byte> data)
	{
		StagedUploadRequest req;
		req.kind = StagedUploadKind::BufferUpdate;
		req.handle = id;
		req.offset = offset;
		req.payload.assign(data.begin(), data.end());
		stats_.pendingBytes += static_cast<uint64_t>(req.payload.size());
		queue_.push_back(std::move(req));
		stats_.pendingUploads = static_cast<uint32_t>(queue_.size());
	}

	/** @brief Copies and queues a 2D texture subresource update. */
	void enqueueTexture2DUpdate(HandleId id, TextureFormat format, uint8_t mipLevel,
			uint16_t x, uint16_t y, uint16_t width, uint16_t height,
			std::span<const std::byte> pixels)
	{
		StagedUploadRequest req;
		req.kind = StagedUploadKind::Texture2DUpdate;
		req.handle = id;
		req.format = format;
		req.mipLevel = mipLevel;
		req.x = x;
		req.y = y;
		req.width = width;
		req.height = height;
		req.payload.assign(pixels.begin(), pixels.end());
		stats_.pendingBytes += static_cast<uint64_t>(req.payload.size());
		queue_.push_back(std::move(req));
		stats_.pendingUploads = static_cast<uint32_t>(queue_.size());
	}

	/** @brief Drops every queued upload referencing @p id (called on resource destruction). */
	void cancelForHandle(HandleId id)
	{
		if (id == 0 || queue_.empty())
			return;
		auto it = queue_.begin();
		while (it != queue_.end()) {
			if (it->handle == id) {
				const uint64_t sz = static_cast<uint64_t>(it->payload.size());
				stats_.pendingBytes = stats_.pendingBytes >= sz ? stats_.pendingBytes - sz : 0;
				it = queue_.erase(it);
			} else {
				++it;
			}
		}
		stats_.pendingUploads = static_cast<uint32_t>(queue_.size());
	}

	/**
	 * @brief Drains queued uploads up to @ref budget() through @p executeOne.
	 *
	 * Always drains at least one request when non-empty so a single upload larger than
	 * `maxBytesPerFlush` never starves the queue.
	 */
	template<typename Fn>
	HalStatus flush(Fn&& executeOne)
	{
		stats_.uploadedBytesThisFlush = 0;
		uint32_t drained = 0;
		while (!queue_.empty()) {
			const uint64_t nextBytes = static_cast<uint64_t>(queue_.front().payload.size());
			if (drained > 0u) {
				if (budget_.maxUploadsPerFlush > 0u && drained >= budget_.maxUploadsPerFlush)
					break;
				if (budget_.maxBytesPerFlush > 0u
					&& stats_.uploadedBytesThisFlush + nextBytes > budget_.maxBytesPerFlush) {
					break;
				}
			}
			StagedUploadRequest req = std::move(queue_.front());
			queue_.pop_front();
			stats_.pendingBytes = stats_.pendingBytes >= nextBytes ? stats_.pendingBytes - nextBytes : 0;
			stats_.pendingUploads = static_cast<uint32_t>(queue_.size());

			const HalStatus status = executeOne(req);
			if (!status.ok())
				return status;
			stats_.uploadedBytesThisFlush += nextBytes;
			stats_.totalUploadedBytes += nextBytes;
			++stats_.completedUploads;
			++drained;
		}
		return HalOk;
	}

	/** @brief Returns current upload queue statistics. */
	[[nodiscard]] const StagingUploadStats& stats() const noexcept { return stats_; }
	/** @brief True when no uploads are waiting. */
	[[nodiscard]] bool empty() const noexcept { return queue_.empty(); }

private:
	StagingUploadBudget budget_ {};
	StagingUploadStats stats_ {};
	std::deque<StagedUploadRequest> queue_;
};

} // namespace Kld

#endif // KLDUPLOADSCHEDULER_HPP
