#ifndef ELVCHECKSUM_HPP
#define ELVCHECKSUM_HPP
/**
 * @file ElvChecksum.hpp
 * @brief Stable wire checksums used by the networking layer.
 *
 * Standard-library hashes are allowed to vary between implementations and are
 * therefore unsuitable for values exchanged on the wire. This header provides
 * three small, fully specified algorithms:
 *
 * - CRC-32C, which detects accidental corruption and is the recommended state
 *   checksum for deterministic-lockstep verification.
 * - FNV-1a, which is cheap and useful for non-cryptographic identifiers and
 *   hash tables.
 * - FNV-1a 128, which exists for values that need to be wide enough to serve as
 *   a *name*: a 64-bit identifier collides somewhere in the tens of billions of
 *   inputs, and a name that a second machine derives independently (an on-disk
 *   cache key, for example) has to be safe far beyond that. It is the same
 *   algorithm with a 128-bit state, so it inherits its specifying document
 *   instead of inventing a fourth family.
 *
 * @note None of these are cryptographic. FNV-1a is invertible and CRC-32C is
 * linear, so neither may be used where an attacker chooses the input.
 */
#include <array>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <span>

namespace Elv {
namespace Util {

/**
 * @brief Builds the reflected CRC-32C (Castagnoli) lookup table at compile time.
 * @return 256-entry table for polynomial 0x82F63B78.
 */
consteval std::array<std::uint32_t, 256> makeCrc32cTable() {
	std::array<std::uint32_t, 256> table {};
	for (std::uint32_t i = 0; i < table.size(); ++i) {
		std::uint32_t crc = i;
		for (unsigned bit = 0; bit < 8; ++bit) {
			crc = (crc & 1u) ? ((crc >> 1) ^ 0x82F63B78u) : (crc >> 1);
		}
		table[i] = crc;
	}
	return table;
}

/** @brief Compile-time CRC-32C lookup table. */
inline constexpr std::array<std::uint32_t, 256> crc32cTable = makeCrc32cTable();

/**
 * @brief Incrementally folds bytes into a running CRC-32C state.
 * @param crc Running state, initialized to 0xFFFFFFFF by the caller.
 * @param data Bytes to fold in.
 * @return Updated running state (not yet inverted).
 */
inline std::uint32_t crc32cUpdate(std::uint32_t crc, std::span<const std::byte> data) noexcept {
	for (const std::byte value : data) {
		const std::uint8_t byte = std::to_integer<std::uint8_t>(value);
		crc = crc32cTable[(crc ^ byte) & 0xFFu] ^ (crc >> 8);
	}
	return crc;
}

/**
 * @brief Computes the CRC-32C checksum of a byte range.
 * @param data Bytes to checksum.
 * @return Finalized CRC-32C value.
 */
inline std::uint32_t crc32c(std::span<const std::byte> data) noexcept {
	return ~crc32cUpdate(0xFFFFFFFFu, data);
}

/**
 * @class Crc32C
 * @brief Incremental CRC-32C accumulator for streaming or chunked payloads.
 */
class Crc32C {
public:
	/** @brief Creates a new accumulator with the standard initial state. */
	Crc32C() noexcept = default;

	/**
	 * @brief Folds a chunk into the checksum.
	 * @param data Chunk to process.
	 */
	void update(std::span<const std::byte> data) noexcept {
		state = crc32cUpdate(state, data);
	}

	/**
	 * @brief Finalizes the checksum without changing the accumulator.
	 * @return CRC-32C value for everything fed so far.
	 */
	[[nodiscard]] std::uint32_t finalize() const noexcept { return ~state; }

	/** @brief Returns the accumulator to its initial state. */
	void reset() noexcept { state = 0xFFFFFFFFu; }

private:
	std::uint32_t state = 0xFFFFFFFFu; ///< Running, not-yet-inverted CRC state.
};

/**
 * @brief Computes the 64-bit FNV-1a hash of a byte range.
 * @param data Bytes to hash.
 * @return FNV-1a 64-bit value.
 */
inline std::uint64_t fnv1a64(std::span<const std::byte> data) noexcept {
	std::uint64_t hash = 14695981039346656037ull;
	for (const std::byte value : data) {
		hash ^= std::to_integer<std::uint8_t>(value);
		hash *= 1099511628211ull;
	}
	return hash;
}

/**
 * @brief Computes the 32-bit FNV-1a hash of a byte range.
 * @param data Bytes to hash.
 * @return FNV-1a 32-bit value.
 */
inline std::uint32_t fnv1a32(std::span<const std::byte> data) noexcept {
	std::uint32_t hash = 2166136261u;
	for (const std::byte value : data) {
		hash ^= std::to_integer<std::uint8_t>(value);
		hash *= 16777619u;
	}
	return hash;
}

/**
 * @brief A 128-bit hash, stored as two halves so it can be printed and written
 *        without relying on a compiler-specific 128-bit integer.
 *
 * The halves are ordered high-then-low, which is also how the value reads when
 * printed as one 32-digit hexadecimal number: @ref high first.
 */
struct Hash128 {
	std::uint64_t high = 0; ///< Bits 127..64.
	std::uint64_t low = 0;  ///< Bits 63..0.

	/**
	 * @brief Reports whether the value is all zeroes.
	 * @return True for the default-constructed value.
	 */
	[[nodiscard]] bool isZero() const noexcept { return high == 0 && low == 0; }

	/**
	 * @brief Compares two hashes for equality.
	 * @param other Hash to compare against.
	 * @return True when both halves are equal.
	 */
	[[nodiscard]] bool operator==(const Hash128& other) const noexcept = default;

	/**
	 * @brief Orders two hashes by @ref high first, then @ref low.
	 * @param other Hash to compare against.
	 * @return The three-way comparison of the two values.
	 */
	[[nodiscard]] std::strong_ordering operator<=>(const Hash128& other) const noexcept = default;
};

namespace detail {

/**
 * @brief Multiplies two 64-bit words into a full 128-bit product.
 *
 * FNV-1a 128 multiplies its state by a 128-bit prime on every byte, and that
 * multiplication has to be exact. `unsigned __int128` would do it in one
 * expression, but it is a GCC/Clang extension that MSVC does not implement while
 * this tree targets Windows too, so the product is built from 32-bit limbs
 * instead: four partial products, two of which are cross terms whose low halves
 * carry into the high word.
 *
 * @param a First factor.
 * @param b Second factor.
 * @param outHigh Receives the upper 64 bits of the product.
 * @param outLow Receives the lower 64 bits of the product.
 */
inline void mul64(std::uint64_t a, std::uint64_t b,
				  std::uint64_t& outHigh, std::uint64_t& outLow) noexcept {
	constexpr std::uint64_t mask = 0xFFFFFFFFull;
	const std::uint64_t aLow = a & mask;
	const std::uint64_t aHigh = a >> 32;
	const std::uint64_t bLow = b & mask;
	const std::uint64_t bHigh = b >> 32;
	const std::uint64_t low = aLow * bLow;
	const std::uint64_t crossLow = aHigh * bLow;
	const std::uint64_t crossHigh = aLow * bHigh;
	// The three low words below sum to less than 3 * 2^32, so one 64-bit word
	// holds them; what leaves it is the carry into bit 64.
	const std::uint64_t carry = (low >> 32) + (crossLow & mask) + (crossHigh & mask);
	outLow = (carry << 32) | (low & mask);
	outHigh = aHigh * bHigh + (crossLow >> 32) + (crossHigh >> 32) + (carry >> 32);
}

} // namespace detail

/**
 * @brief Incremental 128-bit FNV-1a accumulator.
 *
 * The offset basis is the published FNV-1a 128 basis, so an empty input hashes to
 * `0x6c62272e07bb014262b821756295c58d`; the prime is
 * `0x0000000001000000000000000000013B` and the state is reduced modulo 2^128 after
 * every byte.
 */
class Fnv1a128 {
public:
	/** @brief Creates an accumulator in its initial state. */
	Fnv1a128() noexcept = default;

	/**
	 * @brief Folds a chunk into the hash.
	 * @param data Bytes to process, in order.
	 */
	void update(std::span<const std::byte> data) noexcept {
		for (const std::byte value : data) {
			state.low ^= std::to_integer<std::uint8_t>(value);
			// Multiply the 128-bit state by the prime. Its high half is 2^24,
			// which is why that term is a shift and not a second mul64().
			std::uint64_t productHigh = 0;
			std::uint64_t productLow = 0;
			detail::mul64(state.low, primeLow, productHigh, productLow);
			state.high = productHigh + state.high * primeLow + (state.low << 24);
			state.low = productLow;
		}
	}

	/**
	 * @brief Reads the hash of everything fed so far, without changing it.
	 * @return The current 128-bit value.
	 */
	[[nodiscard]] Hash128 finalize() const noexcept { return state; }

	/** @brief Returns the accumulator to its initial state. */
	void reset() noexcept { state = offsetBasis; }

private:
	/** @brief Low half of the FNV-1a 128 prime (`0x…013B`). */
	static constexpr std::uint64_t primeLow = 0x000000000000013Bull;
	/** @brief The published FNV-1a 128 offset basis. */
	static constexpr Hash128 offsetBasis { 0x6c62272e07bb0142ull, 0x62b821756295c58dull };

	Hash128 state = offsetBasis; ///< Running state.
};

/**
 * @brief Computes the 128-bit FNV-1a hash of a byte range in one call.
 * @param data Bytes to hash.
 * @return FNV-1a 128-bit value.
 */
inline Hash128 fnv1a128(std::span<const std::byte> data) noexcept {
	Fnv1a128 hasher;
	hasher.update(data);
	return hasher.finalize();
}

} // namespace Util
} // namespace Elv

#endif // ELVCHECKSUM_HPP
