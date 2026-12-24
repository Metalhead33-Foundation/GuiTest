/**
 * @file ElvUuid.cpp
 * @brief Parsing, formatting and the time/random layouts of @ref Elv::Util::Uuid.
 *
 * The byte layout is deliberately the legacy one: the timestamp and the random words are
 * written most-significant byte first into the 16-byte array, so an identifier saved by
 * `Mh33::Util::UUID` decodes to the same timestamp here.
 */
#include <Elvavena/Util/Serialization/ElvUuid.hpp>
#include <algorithm>
#include <stdexcept>

namespace Elv {
namespace Util {

namespace {

/// @brief Writes a 32-bit word most-significant byte first.
void writeBigEndian32(std::uint8_t* destination, std::uint32_t value) noexcept
{
	destination[0] = static_cast<std::uint8_t>(value >> 24);
	destination[1] = static_cast<std::uint8_t>(value >> 16);
	destination[2] = static_cast<std::uint8_t>(value >> 8);
	destination[3] = static_cast<std::uint8_t>(value);
}

/// @brief Writes a 64-bit word most-significant byte first.
void writeBigEndian64(std::uint8_t* destination, std::uint64_t value) noexcept
{
	for (int index = 0; index < 8; ++index) {
		destination[index] = static_cast<std::uint8_t>(value >> (56 - index * 8));
	}
}

/// @brief Reads a 32-bit word written most-significant byte first.
std::uint32_t readBigEndian32(const std::uint8_t* source) noexcept
{
	return (std::uint32_t(source[0]) << 24) | (std::uint32_t(source[1]) << 16) |
		   (std::uint32_t(source[2]) << 8) | std::uint32_t(source[3]);
}

/// @brief Reads a 64-bit word written most-significant byte first.
std::uint64_t readBigEndian64(const std::uint8_t* source) noexcept
{
	std::uint64_t value = 0;
	for (int index = 0; index < 8; ++index) {
		value = (value << 8) | std::uint64_t(source[index]);
	}
	return value;
}

/// @brief Current wall-clock time in whole milliseconds.
std::chrono::milliseconds now() noexcept
{
	return std::chrono::duration_cast<std::chrono::milliseconds>(
		std::chrono::system_clock::now().time_since_epoch());
}

} // namespace

Uuid::Uuid(std::span<const std::uint8_t> raw) noexcept
{
	const std::size_t count = std::min(raw.size(), size);
	std::copy_n(raw.begin(), count, bytes.begin());
}

Uuid::Uuid(std::string_view text)
{
	*this = fromString(text);
}

Uuid::Uuid(const std::chrono::milliseconds& time, std::uint32_t randomA,
		   std::uint32_t randomB) noexcept
{
	fromTimeAndRandom(time, randomA, randomB);
}

Uuid::Uuid(const std::chrono::milliseconds& time, std::uint64_t random) noexcept
{
	fromTimeAndRandom(time, random);
}

Uuid::Uuid(Rng& rng, bool encodeTime)
{
	if (encodeTime) fromTimeAndRandom(rng);
	else fromRandom(rng);
}

Uuid Uuid::fromString(std::string_view text)
{
	const std::optional<Uuid> parsed = tryParse(text);
	if (!parsed) {
		throw std::invalid_argument("Uuid: the text is not a canonical 8-4-4-4-12 hex identifier");
	}
	return *parsed;
}

void Uuid::fromRandom(Rng& rng) noexcept
{
	writeBigEndian32(bytes.data() + 0, rng.generate());
	writeBigEndian32(bytes.data() + 4, rng.generate());
	writeBigEndian32(bytes.data() + 8, rng.generate());
	writeBigEndian32(bytes.data() + 12, rng.generate());
}

void Uuid::fromTimeAndRandom(const std::chrono::milliseconds& time, std::uint32_t randomA,
							 std::uint32_t randomB) noexcept
{
	writeBigEndian64(bytes.data(),
					 static_cast<std::uint64_t>(static_cast<std::int64_t>(time.count())));
	writeBigEndian32(bytes.data() + 8, randomA);
	writeBigEndian32(bytes.data() + 12, randomB);
}

void Uuid::fromTimeAndRandom(const std::chrono::milliseconds& time, std::uint64_t random) noexcept
{
	writeBigEndian64(bytes.data(),
					 static_cast<std::uint64_t>(static_cast<std::int64_t>(time.count())));
	writeBigEndian64(bytes.data() + 8, random);
}

void Uuid::fromTimeAndRandom(Rng& rng) noexcept
{
	fromTimeAndRandom(now(), rng.generate(), rng.generate());
}

void Uuid::toTimeAndRandom(std::chrono::milliseconds& time, std::uint32_t& randomA,
						   std::uint32_t& randomB) const noexcept
{
	time = std::chrono::milliseconds(static_cast<std::int64_t>(readBigEndian64(bytes.data())));
	randomA = readBigEndian32(bytes.data() + 8);
	randomB = readBigEndian32(bytes.data() + 12);
}

void Uuid::toTimeAndRandom(std::chrono::milliseconds& time, std::uint64_t& random) const noexcept
{
	time = std::chrono::milliseconds(static_cast<std::int64_t>(readBigEndian64(bytes.data())));
	random = readBigEndian64(bytes.data() + 8);
}

void Uuid::toRandom(std::uint32_t& random1, std::uint32_t& random2, std::uint32_t& random3,
					std::uint32_t& random4) const noexcept
{
	random1 = readBigEndian32(bytes.data() + 0);
	random2 = readBigEndian32(bytes.data() + 4);
	random3 = readBigEndian32(bytes.data() + 8);
	random4 = readBigEndian32(bytes.data() + 12);
}

std::string Uuid::toString(bool curlyBraces) const
{
	static constexpr char digits[] = "0123456789abcdef";
	std::string result;
	result.reserve(curlyBraces ? 38 : 36);
	if (curlyBraces) result.push_back('{');
	for (std::size_t index = 0; index < size; ++index) {
		if (index == 4 || index == 6 || index == 8 || index == 10) result.push_back('-');
		result.push_back(digits[bytes[index] >> 4]);
		result.push_back(digits[bytes[index] & 0x0Fu]);
	}
	if (curlyBraces) result.push_back('}');
	return result;
}

bool Uuid::isNil() const noexcept
{
	for (const std::uint8_t byte : bytes) {
		if (byte != 0) return false;
	}
	return true;
}

} // namespace Util
} // namespace Elv
