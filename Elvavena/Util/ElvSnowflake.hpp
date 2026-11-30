#ifndef ELVSNOWFLAKE_HPP
#define ELVSNOWFLAKE_HPP
/**
 * @file ElvSnowflake.hpp
 * @brief The 64-bit time-ordered identifier generator from `MhLib/Util/MhSnowflake`.
 *
 * The layout is the classic Twitter snowflake, unchanged from the legacy header:
 *
 * @code
 * unused sign bit | 41 bits of milliseconds since the epoch | 5 bits datacenter | 5 bits worker | 12 bits sequence
 * @endcode
 *
 * A `Snowflake` hands out `int64_t` identifiers that are unique per (millisecond,
 * datacenter, worker) and strictly increasing inside one generator, which is what makes
 * them usable as a database key without a round trip. There are three deliberate
 * differences from the legacy version:
 *
 * - **The epoch is explicit and its arithmetic is checked.** `EpochMillis` is a template
 *   parameter, and the class `static_assert`s that the epoch is a real millisecond
 *   timestamp, because a wrong epoch silently produces identifiers from the 1970s that
 *   sort before every existing row.
 * - **The decoding half exists.** The legacy header could only *make* identifiers; a
 *   consumer that wanted the timestamp back had to know the shift constants.
 *   `epochMillisOf`, `workerIdOf`, `datacenterIdOf` and `sequenceOf` are static
 *   and `constexpr`, so a stored identifier can be audited, sharded or sorted by time.
 * - **The clock is monotone and the wait is driven by the clock.** `nextId` reads a
 *   `steady_clock` offset by the wall-clock time at construction, so a wall-clock
 *   adjustment cannot move it backwards; a sequence overflow waits for the next
 *   millisecond instead of sleeping for a fixed amount and hoping.
 *
 * @warning `nextId` is thread-safe through @p Lock (a `std::mutex` by default), but two
 *          *processes* with the same (datacenter, worker) pair still collide. That is what
 *          `init` is for.
 * @note A default-constructed generator uses datacenter 0 and worker 0, matching the
 *       legacy default. Call `init` when more than one generator can run at once.
 * @note The sequence is 12 bits, so one generator sustains 4096 identifiers per
 *       millisecond; past that `nextId` waits for the next millisecond rather than
 *       wrapping and reusing an identifier.
 */
#include <chrono>
#include <cstdint>
#include <mutex>
#include <stdexcept>
namespace Elv {
namespace Util {

/**
 * @brief No-op lock policy, for a `Snowflake` that is only ever used from one thread.
 *
 * It exists so the lock policy is a template parameter rather than a compile-time `#if`.
 */
struct SnowflakeNoLock {
	/// @brief Acquires the (nonexistent) lock.
	void lock() noexcept {}
	/// @brief Releases the (nonexistent) lock.
	void unlock() noexcept {}
};

/**
 * @brief Generates time-ordered 64-bit identifiers.
 * @tparam EpochMillis Milliseconds between 1970-01-01 and the generator's custom epoch.
 * @tparam Lock Lock type guarding `nextId`; must provide `lock()` and `unlock()`.
 */
template <std::int64_t EpochMillis, typename Lock = std::mutex>
class Snowflake
{
	static_assert(EpochMillis > 0 && EpochMillis < 4102444800000ll,
				  "Snowflake: EpochMillis must be a millisecond timestamp between 1970 and 2100");

public:
	/// @brief Identifier type handed out by `nextId`.
	using id_type = std::int64_t;

	/// @brief The custom epoch, in milliseconds since the Unix epoch.
	static constexpr std::int64_t epoch = EpochMillis;
	/// @brief Bits reserved for the worker identifier.
	static constexpr std::int64_t workerIdBits = 5;
	/// @brief Bits reserved for the datacenter identifier.
	static constexpr std::int64_t datacenterIdBits = 5;
	/// @brief Bits reserved for the per-millisecond sequence.
	static constexpr std::int64_t sequenceBits = 12;
	/// @brief Largest valid worker identifier (31).
	static constexpr std::int64_t maxWorkerId = (std::int64_t(1) << workerIdBits) - 1;
	/// @brief Largest valid datacenter identifier (31).
	static constexpr std::int64_t maxDatacenterId = (std::int64_t(1) << datacenterIdBits) - 1;

	/// @brief Constructs a generator with worker 0 and datacenter 0.
	Snowflake() = default;

	/**
	 * @brief Constructs and initialises a generator.
	 * @param workerId Worker identifier, `[0, 31]`.
	 * @param datacenterId Datacenter identifier, `[0, 31]`.
	 * @throws std::invalid_argument When either identifier is out of range.
	 */
	Snowflake(std::int64_t workerId, std::int64_t datacenterId) { init(workerId, datacenterId); }

	/// @brief Copying a generator would duplicate its sequence state; it is refused.
	Snowflake(const Snowflake&) = delete;
	/// @brief Copy-assigning a generator would duplicate its sequence state; it is refused.
	Snowflake& operator=(const Snowflake&) = delete;

	/**
	 * @brief Sets the (datacenter, worker) pair that distinguishes this generator.
	 * @param workerId Worker identifier, `[0, 31]`.
	 * @param datacenterId Datacenter identifier, `[0, 31]`.
	 * @throws std::invalid_argument When either identifier is out of range.
	 */
	void init(std::int64_t workerId, std::int64_t datacenterId)
	{
		if (workerId < 0 || workerId > maxWorkerId) {
			throw std::invalid_argument("Snowflake: the worker identifier must be in [0, 31]");
		}
		if (datacenterId < 0 || datacenterId > maxDatacenterId) {
			throw std::invalid_argument("Snowflake: the datacenter identifier must be in [0, 31]");
		}
		std::lock_guard<Lock> guard(lock_);
		workerId_ = workerId;
		datacenterId_ = datacenterId;
	}

	/**
	 * @brief Returns the next identifier.
	 * @return A strictly increasing identifier for this generator, unique per millisecond
	 *         and sequence slot.
	 */
	id_type nextId()
	{
		std::lock_guard<Lock> guard(lock_);
		std::int64_t timestamp = nowMillis();
		if (timestamp < lastTimestamp_) {
			// A backwards jump would otherwise hand out an identifier that already exists.
			// The steady-clock base makes this unreachable in practice; waiting it out keeps
			// the contract even if the base is ever changed.
			timestamp = waitNextMillis(lastTimestamp_ - 1);
		}
		if (lastTimestamp_ == timestamp) {
			sequence_ = (sequence_ + 1) & sequenceMask;
			if (sequence_ == 0) timestamp = waitNextMillis(lastTimestamp_);
		} else {
			sequence_ = 0;
		}
		lastTimestamp_ = timestamp;
		return ((timestamp - epoch) << timestampShift) | (datacenterId_ << datacenterShift) |
			   (workerId_ << workerShift) | sequence_;
	}

	/**
	 * @brief Recovers the millisecond timestamp encoded in an identifier.
	 * @param id Identifier to decode.
	 * @return Milliseconds since the Unix epoch.
	 */
	static constexpr std::int64_t epochMillisOf(id_type id) noexcept
	{
		return (id >> timestampShift) + epoch;
	}

	/**
	 * @brief Recovers the datacenter identifier encoded in an identifier.
	 * @param id Identifier to decode.
	 * @return The datacenter identifier, `[0, 31]`.
	 */
	static constexpr std::int64_t datacenterIdOf(id_type id) noexcept
	{
		return (id >> datacenterShift) & maxDatacenterId;
	}

	/**
	 * @brief Recovers the worker identifier encoded in an identifier.
	 * @param id Identifier to decode.
	 * @return The worker identifier, `[0, 31]`.
	 */
	static constexpr std::int64_t workerIdOf(id_type id) noexcept
	{
		return (id >> workerShift) & maxWorkerId;
	}

	/**
	 * @brief Recovers the sequence number encoded in an identifier.
	 * @param id Identifier to decode.
	 * @return The sequence number, `[0, 4095]`.
	 */
	static constexpr std::int64_t sequenceOf(id_type id) noexcept { return id & sequenceMask; }

private:
	/// @brief Bits the worker identifier is shifted left by.
	static constexpr std::int64_t workerShift = sequenceBits;
	/// @brief Bits the datacenter identifier is shifted left by.
	static constexpr std::int64_t datacenterShift = sequenceBits + workerIdBits;
	/// @brief Bits the timestamp is shifted left by.
	static constexpr std::int64_t timestampShift = sequenceBits + workerIdBits + datacenterIdBits;
	/// @brief Mask of the sequence field.
	static constexpr std::int64_t sequenceMask = (std::int64_t(1) << sequenceBits) - 1;

	/// @brief Steady-clock anchor taken at construction.
	const std::chrono::steady_clock::time_point startPoint_ = std::chrono::steady_clock::now();
	/// @brief Wall-clock time at construction, in milliseconds.
	const std::int64_t startMillisecond_ =
		std::chrono::duration_cast<std::chrono::milliseconds>(
			std::chrono::system_clock::now().time_since_epoch())
			.count();

	std::int64_t lastTimestamp_ = -1; ///< Last millisecond an identifier was issued in.
	std::int64_t workerId_ = 0;       ///< Worker identifier of this generator.
	std::int64_t datacenterId_ = 0;   ///< Datacenter identifier of this generator.
	std::int64_t sequence_ = 0;       ///< Sequence inside the current millisecond.
	Lock lock_;                       ///< Guards the mutable state above.

	/**
	 * @brief Current time as a wall-clock millisecond, driven by the steady clock.
	 * @return Milliseconds since the Unix epoch, monotone for the process lifetime.
	 */
	[[nodiscard]] std::int64_t nowMillis() const noexcept
	{
		const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
			std::chrono::steady_clock::now() - startPoint_);
		return startMillisecond_ + elapsed.count();
	}

	/**
	 * @brief Spins until the clock passes @p last.
	 * @param last Millisecond to wait past.
	 * @return The first millisecond strictly greater than @p last.
	 */
	[[nodiscard]] std::int64_t waitNextMillis(std::int64_t last) const noexcept
	{
		std::int64_t timestamp = nowMillis();
		while (timestamp <= last) {
			timestamp = nowMillis();
		}
		return timestamp;
	}
};

} // namespace Util
} // namespace Elv

#endif // ELVSNOWFLAKE_HPP
