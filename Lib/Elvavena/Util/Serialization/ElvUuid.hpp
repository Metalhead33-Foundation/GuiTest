#ifndef ELVUUID_HPP
#define ELVUUID_HPP
/**
 * @file ElvUuid.hpp
 * @brief The 128-bit `Uuid` value type.
 *
 * The value type is a struct with a raw `uint8_t[16]` and a hand-written hex parser.
 * It keeps the value semantics and the storage layout (16 bytes written verbatim)
 * and changes four things:
 *
 * - **The bytes are an array, not an uninitialised C array.** `bytes` is a
 *   `std::array<std::uint8_t, 16>` value-initialised to zero, so a default-constructed
 *   `Uuid` is the nil UUID and the type is trivially copyable and comparable.
 * - **Parsing cannot silently produce a wrong UUID.** The legacy `charToHex` returned 0
 *   for any non-hex character, so `"zzzz..."` parsed as the nil UUID and an
 *   assignment from a short string returned without touching the object. Parsing is
 *   explicit now: `tryParse` returns `std::nullopt` for anything that is not
 *   `8-4-4-4-12` hex (braces optional, case-insensitive) and `fromString` throws
 *   `std::invalid_argument` instead of inventing bytes.
 * - **The random constructors take an engine, not "the" RNG.** They accept an `Rng`
 *   by reference, so a caller decides where entropy comes from. `fromRandom` and
 *   `fromTimeAndRandom` keep their legacy names and their big-endian byte order,
 *   because saved identifiers decode with them.
 * - **Streaming is a free function on `DataStream`.** It moves exactly the 16 bytes, so a
 *   UUID is also usable in a bespoke record format without a schema.
 * - **Canonical text can be a literal.** `"{6f9619ff-…}"_guid` (namespace
 *   `Elv::Util::literals`) parses at compile time, so a malformed identifier is a build
 *   error and a valid one costs nothing at run time and can even be a template argument.
 *
 * @note The time-based layout is `int64 milliseconds || 64 random bits` (or
 *       `int64 || uint32 || uint32`); it is **not** RFC 4122 version 1. No version or
 *       variant nibble is stamped, because the legacy type never stamped one and
 *       identifiers already written by it must keep decoding identically. Use
 *       `toString` for display and this binary layout for storage; do not hand the
 *       string form to a library that validates the version nibble.
 */
#include <Elvavena/Io/ElvDataStream.hpp>
#include <Elvavena/Util/Core/ElvRng.hpp>
#include <Elvavena/Util/Core/ElvUtilGlobals.hpp>
#include <array>
#include <chrono>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
namespace Elv {
namespace Util {

/**
 * @brief A 128-bit universally unique identifier.
 *
 * The type is trivially copyable, comparable (lexicographically, which is the same
 * order as `memcmp` on @ref bytes) and hashable, so it works as a key in every standard
 * container without a custom comparer.
 */
struct MH_UTIL_API Uuid {
	/// @brief Number of bytes in an identifier.
	static constexpr std::size_t size = 16;

	/// @brief The identifier's bytes, in storage order.
	std::array<std::uint8_t, size> bytes {};

	/// @brief Constructs the nil identifier (all zero bytes).
	Uuid() = default;

	/**
	 * @brief Constructs an identifier from raw bytes.
	 * @param raw Bytes to copy; fewer than @ref size zero-pads the tail, more are ignored.
	 * @note The legacy buffer constructor left the tail uninitialised when the buffer was
	 *       shorter than 16 bytes; zero-padding keeps the value deterministic.
	 */
	explicit Uuid(std::span<const std::uint8_t> raw) noexcept;

	/**
	 * @brief Parses the canonical text form.
	 * @param text `8-4-4-4-12` hex digits, optionally wrapped in braces, either case.
	 * @throws std::invalid_argument When @p text is not exactly that shape.
	 */
	explicit Uuid(std::string_view text);

	/**
	 * @brief Constructs a time-and-random identifier.
	 * @param time Milliseconds stamped into the first eight bytes.
	 * @param randomA First random word.
	 * @param randomB Second random word.
	 */
	Uuid(const std::chrono::milliseconds& time, std::uint32_t randomA, std::uint32_t randomB) noexcept;

	/**
	 * @brief Constructs a time-and-random identifier.
	 * @param time Milliseconds stamped into the first eight bytes.
	 * @param random 64 random bits filling the remaining eight bytes.
	 */
	Uuid(const std::chrono::milliseconds& time, std::uint64_t random) noexcept;

	/**
	 * @brief Constructs an identifier from an engine.
	 * @param rng Engine advanced by the call.
	 * @param encodeTime Stamp the current time into the first eight bytes.
	 */
	explicit Uuid(Rng& rng, bool encodeTime = true);

	/**
	 * @brief Parses the canonical text form without throwing.
	 * @param text Candidate string.
	 * @return The parsed identifier, or `std::nullopt` when @p text is not canonical.
	 * @note This is `constexpr`, which is what lets the `_guid` literal validate a UUID at
	 *       compile time instead of at start-up.
	 */
	[[nodiscard]] static constexpr std::optional<Uuid> tryParse(std::string_view text) noexcept;

	/**
	 * @brief Parses the canonical text form.
	 * @param text Candidate string.
	 * @return The parsed identifier.
	 * @throws std::invalid_argument When @p text is not canonical.
	 */
	[[nodiscard]] static Uuid fromString(std::string_view text);

	/**
	 * @brief Fills the identifier from an engine.
	 * @param rng Engine advanced by the call.
	 */
	void fromRandom(Rng& rng) noexcept;

	/**
	 * @brief Fills the identifier from a timestamp and two words.
	 * @param time Milliseconds stamped into the first eight bytes.
	 * @param randomA First random word.
	 * @param randomB Second random word.
	 */
	void fromTimeAndRandom(const std::chrono::milliseconds& time, std::uint32_t randomA,
						   std::uint32_t randomB) noexcept;

	/**
	 * @brief Fills the identifier from a timestamp and one 64-bit word.
	 * @param time Milliseconds stamped into the first eight bytes.
	 * @param random 64 random bits filling the remaining eight bytes.
	 */
	void fromTimeAndRandom(const std::chrono::milliseconds& time, std::uint64_t random) noexcept;

	/**
	 * @brief Fills the identifier from the current time and an engine.
	 * @param rng Engine advanced by the call.
	 */
	void fromTimeAndRandom(Rng& rng) noexcept;

	/**
	 * @brief Recovers the timestamp and two words of a time-based identifier.
	 * @param time Receives the stamped milliseconds.
	 * @param randomA Receives the first random word.
	 * @param randomB Receives the second random word.
	 */
	void toTimeAndRandom(std::chrono::milliseconds& time, std::uint32_t& randomA,
						 std::uint32_t& randomB) const noexcept;

	/**
	 * @brief Recovers the timestamp and 64-bit word of a time-based identifier.
	 * @param time Receives the stamped milliseconds.
	 * @param random Receives the 64 random bits.
	 */
	void toTimeAndRandom(std::chrono::milliseconds& time, std::uint64_t& random) const noexcept;

	/**
	 * @brief Splits the identifier into four words.
	 * @param random1 Receives bytes 0..3.
	 * @param random2 Receives bytes 4..7.
	 * @param random3 Receives bytes 8..11.
	 * @param random4 Receives bytes 12..15.
	 */
	void toRandom(std::uint32_t& random1, std::uint32_t& random2, std::uint32_t& random3,
				  std::uint32_t& random4) const noexcept;

	/**
	 * @brief Renders the identifier as canonical text.
	 * @param curlyBraces Wrap the result in `{}` instead of printing it bare.
	 * @return Lowercase `8-4-4-4-12` hex digits.
	 */
	[[nodiscard]] std::string toString(bool curlyBraces = true) const;

	/**
	 * @brief Reports whether every byte is zero.
	 * @return True for the nil identifier.
	 */
	[[nodiscard]] bool isNil() const noexcept;

	/**
	 * @brief Three-way comparison over `bytes` (the legacy `memcmp` order).
	 * @return The comparison result of the two byte arrays.
	 */
	auto operator<=>(const Uuid&) const noexcept = default;

private:
	/**
	 * @brief Converts one hexadecimal digit to its value.
	 * @param digit Character to decode.
	 * @return The nibble value, or -1 when @p digit is not a hexadecimal digit.
	 */
	static constexpr int hexValue(char digit) noexcept;
};

constexpr int Uuid::hexValue(char digit) noexcept
{
	if (digit >= '0' && digit <= '9') return digit - '0';
	if (digit >= 'a' && digit <= 'f') return digit - 'a' + 10;
	if (digit >= 'A' && digit <= 'F') return digit - 'A' + 10;
	return -1;
}

constexpr std::optional<Uuid> Uuid::tryParse(std::string_view text) noexcept
{
	// 36 characters bare, 38 with braces; anything else cannot be canonical.
	const bool braced = text.size() >= 2 && text.front() == '{' && text.back() == '}';
	if (braced) text = text.substr(1, text.size() - 2);
	if (text.size() != 36) return std::nullopt;

	// The hyphens sit at fixed positions; checking them here is what stops a mis-typed
	// separator from being read as a digit.
	constexpr std::size_t hyphenPositions[] = { 8, 13, 18, 23 };
	for (const std::size_t position : hyphenPositions) {
		if (text[position] != '-') return std::nullopt;
	}

	Uuid result;
	std::size_t byteIndex = 0;
	for (std::size_t position = 0; position < text.size();) {
		if (text[position] == '-') {
			++position;
			continue;
		}
		if (position + 1 >= text.size()) return std::nullopt;
		const int high = hexValue(text[position]);
		const int low = hexValue(text[position + 1]);
		if (high < 0 || low < 0) return std::nullopt;
		result.bytes[byteIndex++] = static_cast<std::uint8_t>((high << 4) | low);
		position += 2;
	}
	if (byteIndex != size) return std::nullopt;
	return result;
}

namespace literals {

/**
 * @brief Parses a canonical UUID literal at compile time.
 * @param text Text of the literal, `8-4-4-4-12` hex digits, braces optional.
 * @param length Length of @p text as the compiler saw it.
 * @return The parsed identifier.
 *
 * ```cpp
 * using namespace Elv::Util::literals;
 * constexpr Elv::Util::Uuid Panel = "{6f9619ff-8b86-d011-b42d-00c04fc964ff}"_guid;
 * ```
 *
 * Three consequences are worth knowing:
 *
 * - **A malformed literal is a compile error**, not a nil UUID that only shows up when the
 *   wrong asset is loaded. The literal is `consteval`, so there is no run-time parser and no
 *   way to ignore the failure.
 * - **The value is a constant expression**, so it can be a template argument
 *   (`template <Elv::Util::Uuid Id> struct Tag {};`), which `Uuid` supports because its
 *   state is one public `std::array` - that is what makes it a structural type.
 * - **It costs the same as writing the 16 bytes out by hand.** Nothing runs at start-up;
 *   the array is materialised in `.rodata` (or folded away entirely when only compared).
 *
 * @note The suffix is `_guid`, not `_uuid` as well. Two spellings of one literal are two
 *       vocabularies to keep in sync, and the tree's rule is one name per concept.
 */
consteval Uuid operator""_guid(const char* text, std::size_t length)
{
	const std::optional<Uuid> parsed = Uuid::tryParse(std::string_view(text, length));
	if (!parsed) {
		throw std::invalid_argument("Uuid literal: not a canonical 8-4-4-4-12 hex identifier");
	}
	return *parsed;
}

} // namespace literals


/**
 * @brief Writes an identifier's 16 bytes to a stream, unchanged by endianness.
 * @tparam ioEndianness Endianness of the stream (the bytes are written verbatim).
 * @tparam IoType Device type of the stream.
 * @param stream Destination stream.
 * @param uuid Identifier to write.
 * @return The stream, for chaining.
 */
template <Util::Endian ioEndianness, Io::DeviceLike IoType>
Io::DataStream<ioEndianness, IoType>& operator<<(Io::DataStream<ioEndianness, IoType>& stream,
												const Uuid& uuid)
{
	stream.device.write(uuid.bytes.data(), Uuid::size, 1);
	return stream;
}

/**
 * @brief Reads an identifier's 16 bytes from a stream.
 * @tparam ioEndianness Endianness of the stream (the bytes are read verbatim).
 * @tparam IoType Device type of the stream.
 * @param stream Source stream.
 * @param uuid Identifier to fill.
 * @return The stream, for chaining.
 */
template <Util::Endian ioEndianness, Io::DeviceLike IoType>
Io::DataStream<ioEndianness, IoType>& operator>>(Io::DataStream<ioEndianness, IoType>& stream,
												Uuid& uuid)
{
	stream.device.read(uuid.bytes.data(), Uuid::size, 1);
	return stream;
}

} // namespace Util
} // namespace Elv

namespace std {
/**
 * @brief Hashes an identifier by its bytes.
 *
 * FNV-1a over the 16 bytes, the same construction the tree already uses for cache keys,
 * so a `Uuid` can key an `std::unordered_map` without a hand-written functor.
 */
template <> struct hash<Elv::Util::Uuid> {
	/**
	 * @brief Computes the hash of one identifier.
	 * @param uuid Identifier to hash.
	 * @return A stable 64-bit hash of its bytes.
	 */
	std::size_t operator()(const Elv::Util::Uuid& uuid) const noexcept
	{
		std::size_t hash = 1469598103934665603ull;
		for (const std::uint8_t byte : uuid.bytes) {
			hash ^= byte;
			hash *= 1099511628211ull;
		}
		return hash;
	}
};
} // namespace std

#endif // ELVUUID_HPP
