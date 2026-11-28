/**
 * @file ElvUuid.cpp
 * @brief Parsing, formatting and the time/random layouts of @ref Elv::Util::Uuid.
 *
 * The byte layout is deliberately the legacy one: the timestamp and the random words are
 * written most-significant byte first into the 16-byte array, so an identifier saved by
 * `Mh33::Util::UUID` decodes to the same timestamp here.
 */
#include <Elvavena/Util/ElvUuid.hpp>
#include <algorithm>
#include <stdexcept>

namespace Elv {
namespace Util {

namespace {

/// @brief Converts one hexadecimal digit to its value, or -1 when it is not a digit.
int hexDigit(char digit) noexcept
{
	if (digit >= '0' && digit <= '9') return digit - '0';
	if (digit >= 'a' && digit <= 'f') return digit - 'a' + 10;
	if (digit >= 'A' && digit <= 'F') return digit - 'A' + 10;
	return -1;
}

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

std::optional<Uuid> Uuid::tryParse(std::string_view text) noexcept
{
	// 36 characters bare, 38 with braces; anything else cannot be canonical.
	const bool braced = text.size() >= 2 && text.front() == '{' && text.back() == '}';
	if (braced) text = text.substr(1, text.size() - 2);
	if (text.size() != 36) return std::nullopt;

	// The hyphens sit at fixed positions; checking them here is what stops a mis-typed
	// separator from being read as a digit.
	static constexpr std::size_t hyphenPositions[] = { 8, 13, 18, 23 };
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
		const int high = hexDigit(text[position]);
		const int low = hexDigit(text[position + 1]);
		if (high < 0 || low < 0) return std::nullopt;
		result.bytes[byteIndex++] = static_cast<std::uint8_t>((high << 4) | low);
		position += 2;
	}
	if (byteIndex != size) return std::nullopt;
	return result;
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
