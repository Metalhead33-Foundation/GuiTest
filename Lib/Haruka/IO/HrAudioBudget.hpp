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
 * `AudioMemoryBudget` derives from `std::pmr::memory_resource`: every Haruka constructor that
 * used to accept a `std::pmr::memory_resource* memRes` now accepts an optional `AudioMemoryBudget*
 * budget` instead. When non-null, the budget's `do_allocate`/`do_deallocate` account every PMR
 * allocation (mixer/resampler/panner scratch buffers, delay/reverb lines, impulse responses,
 * stream rings and sound-buffer slabs) automatically in Euphemy's `CpuBytes` and `AudioBytes`
 * buckets, then delegate to the budget's `std::pmr::memory_resource*` backing allocator.
 *
 * `AudioMemoryReservation` remains available as an explicit RAII lease for callers that reserve
 * bytes before allocating outside a PMR container. Releasing a reservation, handle or container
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
#include <cstddef>
#include <cstdint>
#include <memory>
#include <memory_resource>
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

/**
 * @brief Audio-side bridge over Euphemy's CPU/audio budget runtime.
 *
 * It is also Haruka's PMR resource: passing a non-null budget wherever Haruka used to accept
 * `std::pmr::memory_resource* memRes` makes every container it constructs (`Mixer`, panners,
 * resamplers, effects, reverb/delay lines, impulse responses, streamers and sound buffers)
 * allocate through @ref do_allocate, which accounts the bytes in both Euphemy buckets before
 * delegating to @ref backingResource. A null budget keeps the ordinary default PMR resource
 * path, so existing callers remain allocation-neutral.
 */
class MH_HARUKA_API AudioMemoryBudget : public std::pmr::memory_resource {
public:
	/**
	 * @brief Creates a budget view over an existing Euphemy runtime.
	 * @param registry Resource registry that owns the audio entries; must outlive this object
	 *        and every reservation/allocation made through it.
	 * @param residency Residency/budget manager paired with @p registry; must outlive this object
	 *        and every reservation/allocation.
	 * @param memRes Optional backing allocator for actual memory; the default resource when null.
	 */
	AudioMemoryBudget(Euph::Asset::ResourceRegistry& registry,
		Euph::Asset::ResidencyManager& residency,
		std::pmr::memory_resource* memRes = std::pmr::get_default_resource());
	~AudioMemoryBudget() override;
	AudioMemoryBudget(const AudioMemoryBudget&) = delete;
	AudioMemoryBudget& operator=(const AudioMemoryBudget&) = delete;
	AudioMemoryBudget(AudioMemoryBudget&&) noexcept;
	AudioMemoryBudget& operator=(AudioMemoryBudget&&) noexcept;

	/// @brief The PMR resource to hand to containers; the budget itself accounts the bytes.
	[[nodiscard]] std::pmr::memory_resource* memoryResource() noexcept
	{
		return static_cast<std::pmr::memory_resource*>(this);
	}
	/// @brief The underlying allocator that performs actual allocation/deallocation.
	[[nodiscard]] std::pmr::memory_resource* backingResource() const noexcept;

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
	friend std::pmr::memory_resource* audioMemoryResource(AudioMemoryBudget* budget) noexcept;
	void* do_allocate(std::size_t bytes, std::size_t alignment) override;
	void do_deallocate(void* pointer, std::size_t bytes, std::size_t alignment) override;
	bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override;

	std::shared_ptr<AudioBudgetState> state_;
};

/// @brief The PMR resource for @p budget, or the default resource when it is null.
[[nodiscard]] inline std::pmr::memory_resource* audioMemoryResource(
		AudioMemoryBudget* budget) noexcept
{
	return budget != nullptr ? static_cast<std::pmr::memory_resource*>(budget)
							 : std::pmr::get_default_resource();
}

/// @brief Convenience alias for callers describing the audio analogue of `GpuAssetStreamer`.
using AudioAssetStreamer = AudioMemoryBudget;

} // namespace Hrk

#endif // HRAUDIOBUDGET_HPP
