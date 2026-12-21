#ifndef HRAUDIOBUDGET_HPP
#define HRAUDIOBUDGET_HPP
/**
 * @file HrAudioBudget.hpp
 * @brief Haruka's audio allocation accounting and CPU RAM budget bridge over Euphemy's
 *        `ResourceRegistry` / `ResidencyManager`.
 *
 * Audio allocations are real system memory: a decoded `SoundBufferHandle` owns its whole
 * sample slab, and a `RingBufferedStreamer` owns a persistent ring allocation even while it is
 * empty. This header accounts both through the same Euphemy asset runtime the renderer uses,
 * charging every audio allocation to `BudgetKind::CpuBytes` *and* `BudgetKind::AudioBytes`.
 * A caller that shares one `ResourceRegistry` / `ResidencyManager` between audio and non-audio
 * assets therefore gets one combined CPU RAM ceiling plus an optional audio-specific ceiling.
 *
 * `AudioMemoryReservation` is an RAII lease held by the allocation that actually owns the
 * memory: `SoundBufferMetadata::budgetReservation` for static WAV buffers and the ring
 * reservation inside `RingBufferedStreamer`. Releasing the last handle (or resizing the ring)
 * updates/clears the registry entry automatically, so usage cannot drift from live memory.
 *
 * @section hrk_audio_budget_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | CPU/audio budget accounting and eviction-compatible costs | `Euph::Asset::ResourceRegistry`, `Euph::Asset::ResidencyManager`, `Euph::Asset::BudgetKind` | a second byte ledger |
 * | audio resource identity and lifecycle state | `Euph::Asset::ResourceKind::Audio`, `ResidencyState`, `ResidentPayload` | another asset id table |
 * | sample ownership | `SoundBufferHandle` (`HrkSoundBuffer.hpp`), `ContiguousRingBuffer` (`HrkRingBufferedStreamer.hpp`) | a second buffer container |
 */
#include <Haruka/HarukaLib.hpp>
#include <Euphemy/Asset/EuphAssetRuntime.hpp>
#include <cstdint>
#include <memory>
#include <string_view>

namespace Hrk {

struct AudioBudgetState;

/**
 * @brief One accounted audio allocation in an `AudioMemoryBudget`'s Euphemy registry.
 *
 * The reservation is move-only and is normally owned by a `std::shared_ptr` inside the audio
 * object that allocates the memory. Its destructor (or @ref release) destroys the registry
 * entry and returns its bytes to both `CpuBytes` and `AudioBytes`.
 */
class MH_HARUKA_API AudioMemoryReservation {
public:
	AudioMemoryReservation() = default;
	~AudioMemoryReservation();
	AudioMemoryReservation(const AudioMemoryReservation&) = delete;
	AudioMemoryReservation& operator=(const AudioMemoryReservation&) = delete;
	AudioMemoryReservation(AudioMemoryReservation&&) noexcept;
	AudioMemoryReservation& operator=(AudioMemoryReservation&&) noexcept;

	/// @brief True while the reservation still owns a live registry entry.
	[[nodiscard]] bool valid() const noexcept { return state_ != nullptr && assetId_ != 0; }
	/// @brief Accounted bytes for this allocation.
	[[nodiscard]] std::uint64_t bytes() const noexcept { return bytes_; }
	/// @brief Euphemy asset id of the backing registry entry, or zero.
	[[nodiscard]] Euph::Asset::AssetId assetId() const noexcept { return assetId_; }

	/**
	 * @brief Atomically changes the accounted size (for example a ring-buffer resize).
	 * @param newBytes New size in bytes.
	 * @return True when the new size fits both budgets and the registry was updated; false leaves
	 *         the previous size untouched.
	 */
	[[nodiscard]] bool update(std::uint64_t newBytes);

	/// @brief Releases the registry entry now; idempotent and safe on an empty reservation.
	void release() noexcept;

private:
	friend class AudioMemoryBudget;
	AudioMemoryReservation(std::shared_ptr<AudioBudgetState> state,
			Euph::Asset::AssetId assetId, std::uint64_t bytes) noexcept;

	std::shared_ptr<AudioBudgetState> state_;
	Euph::Asset::AssetId assetId_ = 0;
	std::uint64_t bytes_ = 0;
};

/// @brief Audio-side bridge over Euphemy's CPU/audio budget runtime.
class MH_HARUKA_API AudioMemoryBudget {
public:
	/**
	 * @brief Creates a budget view over an existing Euphemy runtime.
	 * @param registry Resource registry that owns the audio entries; must outlive this object
	 *        and every reservation made through it.
	 * @param residency Residency/budget manager paired with @p registry; must outlive this object
	 *        and every reservation.
	 */
	AudioMemoryBudget(Euph::Asset::ResourceRegistry& registry,
		Euph::Asset::ResidencyManager& residency);
	~AudioMemoryBudget();
	AudioMemoryBudget(const AudioMemoryBudget&) = delete;
	AudioMemoryBudget& operator=(const AudioMemoryBudget&) = delete;
	AudioMemoryBudget(AudioMemoryBudget&&) noexcept;
	AudioMemoryBudget& operator=(AudioMemoryBudget&&) noexcept;

	/// @brief Delegates one Euphemy budget bucket.
	void setBudget(Euph::Asset::BudgetKind kind, std::uint64_t bytes);
	/// @brief Sets the shared CPU-RAM ceiling and the audio-specific ceiling in one call.
	void setBudgets(std::uint64_t cpuBytes, std::uint64_t audioBytes);
	/// @brief Current configured budget for @p kind.
	[[nodiscard]] std::uint64_t budget(Euph::Asset::BudgetKind kind) const;
	/// @brief Current summed usage for @p kind across the shared registry.
	[[nodiscard]] std::uint64_t usage(Euph::Asset::BudgetKind kind) const;
	/// @brief Current audio-bucket usage (same as `usage(AudioBytes)`).
	[[nodiscard]] std::uint64_t audioUsage() const;
	/// @brief Current combined CPU-bucket usage (audio plus non-audio entries).
	[[nodiscard]] std::uint64_t cpuUsage() const;
	/// @brief True when every Euphemy budget bucket is within its ceiling.
	[[nodiscard]] bool withinBudgets() const;

	/**
	 * @brief Reserves @p bytes for an audio allocation.
	 * @param bytes Byte cost; must be non-zero.
	 * @param label Optional diagnostic payload type/tag stored with the registry entry.
	 * @param priority Optional Euphemy stream priority for diagnostics/eviction ordering.
	 * @return A reservation, or null when the CPU or audio budget would be exceeded.
	 */
	[[nodiscard]] std::shared_ptr<AudioMemoryReservation> reserve(std::uint64_t bytes,
		std::string_view label = {},
		Euph::Asset::StreamPriority priority = {});

private:
	std::shared_ptr<AudioBudgetState> state_;
};

/// @brief Convenience alias for callers describing the audio analogue of `GpuAssetStreamer`.
using AudioAssetStreamer = AudioMemoryBudget;

} // namespace Hrk

#endif // HRAUDIOBUDGET_HPP
