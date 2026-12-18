/**
 * @file ElvRng.cpp
 * @brief Implements the word recurrence and the bounded draws of @ref Elv::Util::Rng.
 *
 * The arithmetic is the legacy `Mh33::Util::RNG` recurrence, unchanged: add a
 * constant, multiply, fold the 64-bit product onto its own high half, multiply again,
 * fold again. Two multiplies per word is why it was called "RNG" rather than a Mersenne
 * twister; it is a seedable word source, not a statistical generator.
 */
#include <Elvavena/Util/Core/ElvRng.hpp>
#include <Elvavena/Util/Math/ElvNormDenorm.hpp>

namespace Elv {
namespace Util {

Rng::Rng(std::uint32_t seed) noexcept : seed_(seed)
{
}

Rng& Rng::operator=(std::uint32_t seed) noexcept
{
	seed_ = seed;
	return *this;
}

std::uint32_t Rng::getSeed() const noexcept
{
	return seed_;
}

void Rng::setSeed(std::uint32_t value) noexcept
{
	seed_ = value;
}

std::uint32_t Rng::generate() noexcept
{
	seed_ += 0xe120fc15u;
	std::uint64_t temporary = static_cast<std::uint64_t>(seed_) * 0x4a39b70du;
	const std::uint32_t first = static_cast<std::uint32_t>((temporary >> 32) ^ temporary);
	temporary = static_cast<std::uint64_t>(first) * 0x12fad5c9u;
	return static_cast<std::uint32_t>((temporary >> 32) ^ temporary);
}

float Rng::generateFloat() noexcept
{
	// fnormalize maps an unsigned word onto [0, 1]: its minimum is zero, so there is no
	// negative branch to take and the reciprocal of the maximum is the whole scale.
	return fnormalize(generate());
}

double Rng::generateDouble() noexcept
{
	return dnormalize(generate());
}

std::uint32_t Rng::generate(std::uint32_t max) noexcept
{
	return max == 0u ? 0u : generate() % max;
}

float Rng::generateFloat(float max) noexcept
{
	return generateFloat() * max;
}

double Rng::generateDouble(double max) noexcept
{
	return generateDouble() * max;
}

std::uint32_t Rng::generate(std::uint32_t min, std::uint32_t max) noexcept
{
	// An inverted or empty range has no representable answer; returning the lower bound
	// is the only choice that cannot wrap into a wildly out-of-range value.
	if (max <= min) return min;
	return min + generate(max - min);
}

float Rng::generateFloat(float min, float max) noexcept
{
	if (!(max > min)) return min;
	return min + generateFloat(max - min);
}

double Rng::generateDouble(double min, double max) noexcept
{
	if (!(max > min)) return min;
	return min + generateDouble(max - min);
}

std::size_t Rng::pickIndex(std::size_t count) noexcept
{
	return count == 0 ? 0 : static_cast<std::size_t>(generate()) % count;
}

} // namespace Util
} // namespace Elv
