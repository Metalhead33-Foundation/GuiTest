/**
 * @file ElvFftTests.cpp
 * @brief Radix-2 FFT tests: parity with a direct DFT, round trips and input validation.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Elvavena/Util/Math/ElvFft.hpp>
#include <cmath>
#include <span>
#include <vector>

namespace {

using Elv::Util::FftDirection;

constexpr double kTwoPi = 6.28318530717958647692;

/// @brief Direct 1D DFT `Σ x[n] e^{sign·i 2π k n / N}` at output index @p k.
glm::fvec2 direct1D(const std::vector<glm::fvec2>& samples, std::size_t k, FftDirection direction)
{
	const std::size_t n = samples.size();
	const double sign = direction == FftDirection::Inverse ? 1.0 : -1.0;
	glm::fvec2 sum(0.0f);
	for (std::size_t index = 0; index < n; ++index) {
		const double phase = sign * kTwoPi * double(k) * double(index) / double(n);
		const double cosine = std::cos(phase);
		const double sine = std::sin(phase);
		sum.x += static_cast<float>(samples[index].x * cosine - samples[index].y * sine);
		sum.y += static_cast<float>(samples[index].x * sine + samples[index].y * cosine);
	}
	return sum;
}

} // namespace

TEST_CASE("isPowerOfTwo accepts the radix-2 lengths only", "[elvavena][fft]")
{
	CHECK_FALSE(Elv::Util::isPowerOfTwo(0));
	CHECK(Elv::Util::isPowerOfTwo(1));
	CHECK(Elv::Util::isPowerOfTwo(2));
	CHECK(Elv::Util::isPowerOfTwo(4));
	CHECK_FALSE(Elv::Util::isPowerOfTwo(3));
	CHECK(Elv::Util::isPowerOfTwo(256));
	CHECK_FALSE(Elv::Util::isPowerOfTwo(255));
}

TEST_CASE("fft1D agrees with the direct DFT and round-trips at N", "[elvavena][fft]")
{
	for (const std::size_t size : { std::size_t(1), std::size_t(2), std::size_t(4), std::size_t(8),
			std::size_t(16) }) {
		std::vector<glm::fvec2> samples(size);
		for (std::size_t index = 0; index < size; ++index) {
			samples[index] = glm::fvec2(static_cast<float>(index) * 0.25f - 0.5f,
				static_cast<float>((index * 7) % 5) * 0.125f - 0.25f);
		}
		const std::vector<glm::fvec2> original = samples;
		for (const FftDirection direction : { FftDirection::Forward, FftDirection::Inverse }) {
			std::vector<glm::fvec2> transformed = original;
			REQUIRE(Elv::Util::fft1D(transformed, direction));
			for (std::size_t k = 0; k < size; ++k) {
				const glm::fvec2 expected = direct1D(original, k, direction);
				CHECK(transformed[k].x == Catch::Approx(expected.x).margin(1e-3f));
				CHECK(transformed[k].y == Catch::Approx(expected.y).margin(1e-3f));
			}
		}
		// Forward then inverse returns N * x (both transforms are unnormalised).
		std::vector<glm::fvec2> roundTrip = original;
		REQUIRE(Elv::Util::fft1D(roundTrip, FftDirection::Forward));
		REQUIRE(Elv::Util::fft1D(roundTrip, FftDirection::Inverse));
		for (std::size_t index = 0; index < size; ++index) {
			CHECK(roundTrip[index].x
				== Catch::Approx(original[index].x * static_cast<float>(size)).margin(1e-3f));
			CHECK(roundTrip[index].y
				== Catch::Approx(original[index].y * static_cast<float>(size)).margin(1e-3f));
		}
	}
}

TEST_CASE("fft1D refuses lengths that are not a power of two", "[elvavena][fft]")
{
	std::vector<glm::fvec2> odd(6, glm::fvec2(1.0f, 2.0f));
	CHECK_FALSE(Elv::Util::fft1D(odd));
	for (const glm::fvec2& sample : odd) {
		CHECK(sample == glm::fvec2(1.0f, 2.0f));
	}
	std::vector<glm::fvec2> empty;
	CHECK_FALSE(Elv::Util::fft1D(empty));
}

TEST_CASE("fft2D transforms rows then columns and round-trips at N^2", "[elvavena][fft]")
{
	for (const std::uint32_t size : { 4u, 8u, 16u }) {
		const std::size_t count = std::size_t(size) * size;
		std::vector<glm::fvec2> grid(count);
		for (std::size_t index = 0; index < count; ++index) {
			grid[index] = glm::fvec2(static_cast<float>(index % 7) * 0.125f - 0.25f,
				static_cast<float>(index % 5) * 0.25f - 0.5f);
		}
		const std::vector<glm::fvec2> original = grid;
		REQUIRE(Elv::Util::fft2D(grid, size, FftDirection::Forward));

		// Separable reference: transform every column of the row-transformed grid.
		std::vector<glm::fvec2> reference(count);
		for (std::size_t row = 0; row < size; ++row) {
			std::vector<glm::fvec2> line(original.begin() + row * size,
				original.begin() + (row + 1) * size);
			for (std::size_t k = 0; k < size; ++k) {
				reference[row * size + k] = direct1D(line, k, FftDirection::Forward);
			}
		}
		for (std::size_t column = 0; column < size; ++column) {
			std::vector<glm::fvec2> line(size);
			for (std::size_t row = 0; row < size; ++row) {
				line[row] = reference[row * size + column];
			}
			for (std::size_t k = 0; k < size; ++k) {
				const glm::fvec2 expected = direct1D(line, k, FftDirection::Forward);
				CHECK(grid[k * size + column].x == Catch::Approx(expected.x).margin(1e-2f));
				CHECK(grid[k * size + column].y == Catch::Approx(expected.y).margin(1e-2f));
			}
		}

		// The inverse of the forward transform is N^2 times the input.
		REQUIRE(Elv::Util::fft2D(grid, size, FftDirection::Inverse));
		const float scale = static_cast<float>(count);
		for (std::size_t index = 0; index < count; ++index) {
			CHECK(grid[index].x == Catch::Approx(original[index].x * scale).margin(1e-2f));
			CHECK(grid[index].y == Catch::Approx(original[index].y * scale).margin(1e-2f));
		}
	}
}

TEST_CASE("fft2D refuses a non-power-of-two size or a short span", "[elvavena][fft]")
{
	std::vector<glm::fvec2> data(36, glm::fvec2(1.0f, 0.0f));
	CHECK_FALSE(Elv::Util::fft2D(data, 6));
	std::vector<glm::fvec2> shortSpan(4, glm::fvec2(1.0f, 0.0f));
	CHECK_FALSE(Elv::Util::fft2D(shortSpan, 4));
	for (const glm::fvec2& sample : shortSpan) {
		CHECK(sample == glm::fvec2(1.0f, 0.0f));
	}
}
