#ifndef KLDDEVICE_HPP
#define KLDDEVICE_HPP
/**
 * @file KldDevice.hpp
 * @brief Backend submission interface for Kaldi graphics command queues.
 *
 * `Device` is the server-side boundary of the VM-like API. Client code owns
 * command storage; backend implementations translate submitted command spans to
 * their native graphics API and report portable status values.
 */
#include <Kaldi/KaldiOperation.hpp>
#include <Kaldi/KldHal.hpp>
#include <span>

namespace Kld {

/**
 * @brief Abstract backend device that consumes externally owned command spans.
 *
 * Implementations execute or enqueue command data but do not own the memory
 * referenced by the span. If a backend defers parsing beyond the
 * `Device`::processCommandQueue call, it must copy the `GfxOp` payloads
 * and any pointed-to data it needs, or otherwise ensure the documented
 * caller-owned payload lifetime has not ended.
 *
 * Backend implementers should validate command order, handle kinds, resource
 * states, and capability limits, returning `HalStatus` instead of throwing
 * or exposing API-specific error codes.
 */
class Device {
public:
	/** @brief Virtual destructor for backend implementations. */
	virtual ~Device() = default;
	/** @brief Returns the backend's probed portable capability contract. */
	virtual const HalCapabilities& capabilities() const = 0;
	/**
	 * @brief Processes a queue of graphics commands.
	 * @param commands Externally owned command span valid for the duration of the call.
	 * @return Submission status reported by the backend.
	 *
	 * The span order is execution order. Destroy commands are logical retirement
	 * requests; physical deletion must wait until previously submitted GPU work
	 * that can reference the resource has completed.
	 */
	virtual HalStatus processCommandQueue(std::span<const GfxOp> commands) = 0;

	/**
	 * @brief Queries live GPU memory budget and usage telemetry (HAL 1.5).
	 * @return Memory telemetry snapshot; defaults to zero-initialized with
	 *         `budgetAvailable == false` when the backend does not report it.
	 */
	virtual GpuMemoryTelemetry queryMemoryTelemetry() const noexcept
	{
		return GpuMemoryTelemetry {};
	}

	/**
	 * @brief Returns the last debug-label/opcode breadcrumb captured on a failure.
	 * @return Backend-owned NUL-terminated string, or `""` when none was recorded.
	 */
	virtual const char* lastDiagnosticBreadcrumb() const noexcept
	{
		return "";
	}

	/** @brief Configures the per-flush budget for time-sliced staging uploads (HAL 1.6). */
	virtual void setUploadBudget(StagingUploadBudget budget) noexcept
	{
		(void)budget;
	}

	/** @brief Returns the active time-sliced staging upload budget (HAL 1.6). */
	virtual StagingUploadBudget uploadBudget() const noexcept
	{
		return StagingUploadBudget {};
	}

	/** @brief Drains queued async staging uploads up to the configured budget (HAL 1.6). */
	virtual HalStatus flushAsyncUploads()
	{
		return HalOk;
	}

	/** @brief Returns telemetry for the backend's staging upload scheduler (HAL 1.6). */
	virtual StagingUploadStats stagingUploadStats() const noexcept
	{
		return StagingUploadStats {};
	}
};

}
#endif // KLDDEVICE_HPP
