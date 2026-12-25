/**
 * @file NoiseTests.cpp
 * @brief Checks the Euphemy noise generators and the tile Voronoi.
 *
 * The noise port replaced three things that were untestable in the legacy code: a
 * global `rand()` seed, unchecked `size() - 1` divisions and out-of-bounds lattice
 * reads. These checks pin the replacements down: determinism, range, the degenerate
 * inputs, and a brute-force cross-check of the tile Voronoi's distances and cell
 * indices.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Euphemy/Util/EuphNoise.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace {

using namespace Euph::Util::Noise;

/// @brief True when every sample of a span is inside `[low, high]`.
bool allWithin(std::span<const float> samples, float low, float high)
{
	for (const float value : samples) {
		if (value < low || value > high) return false;
	}
	return true;
}


} // namespace

TEST_CASE("Euphemy noise: white noise is seeded and bounded", "[noise]")
{
	std::vector<float> first(64);
	std::vector<float> second(64);
	std::vector<float> other(64);
	whiteNoise(std::span<float>(first), 1234u);
	whiteNoise(std::span<float>(second), 1234u);
	whiteNoise(std::span<float>(other), 4321u);
	REQUIRE(first == second);
	REQUIRE(first != other);
	REQUIRE(allWithin(std::span<const float>(first), 0.0f, 1.0f));
}

TEST_CASE("Euphemy noise: normalize handles a flat span and an all-negative span", "[noise]")
{
	std::vector<float> flat(4, 3.5f);
	normalize(std::span<float>(flat));
	REQUIRE(flat[0] == 3.5f);
	REQUIRE(flat[3] == 3.5f);

	std::vector<float> negative = { -8.0f, -6.0f, -4.0f };
	normalize(std::span<float>(negative));
	REQUIRE(negative[0] == 0.0f);
	REQUIRE(negative[1] == 0.5f);
	REQUIRE(negative[2] == 1.0f);
}

TEST_CASE("Euphemy noise: value noise reproduces its lattice and survives one sample", "[noise]")
{
	const std::vector<float> lattice = { 0.0f, 1.0f, 0.0f, 1.0f };
	std::vector<float> output(4);
	valueNoise2D(std::span<float>(output), 2, 2, std::span<const float>(lattice), 2, 2,
	Interpolation::Linear);
	REQUIRE(output == lattice);

	std::vector<float> single(1, -1.0f);
	const std::vector<float> points = { 0.25f };
	valueNoise1D(std::span<float>(single), std::span<const float>(points));
	REQUIRE(single[0] == 0.25f);

	// A span smaller than the requested extent is a programming error, not a crash.
	std::vector<float> tooSmall(3, 0.0f);
	REQUIRE_THROWS_AS(valueNoise2D(std::span<float>(tooSmall), 4, 4,
	std::span<const float>(lattice), 2, 2),
	std::invalid_argument);
}

TEST_CASE("Euphemy noise: hashed lattice noise is deterministic and smooth", "[noise]")
{
	REQUIRE(latticeNoise2D(1.25f, -3.5f, 7u) == latticeNoise2D(1.25f, -3.5f, 7u));
	REQUIRE(latticeNoise2D(1.25f, -3.5f, 7u) != latticeNoise2D(1.25f, -3.5f, 8u));
	for (int index = 0; index < 32; ++index) {
		const float value = latticeFbm2D(static_cast<float>(index) * 0.37f, 1.5f, 11u);
		REQUIRE(value >= 0.0f);
		REQUIRE(value <= 1.0f);
	}
}

TEST_CASE("Euphemy noise: simplex stays inside its documented range", "[noise]")
{
	const SimplexPermutationTable permutation = makeSimplexPermutation(99u);
	std::vector<float> output(64);
	simplexNoise2D(permutation, std::span<float>(output), 8, 8, 4.0f);
	REQUIRE(allWithin(std::span<const float>(output), -1.0f, 1.0f));

	std::vector<float> line(16);
	simplexNoise1D(permutation, std::span<float>(line), 2.0f);
	REQUIRE(allWithin(std::span<const float>(line), -1.0f, 1.0f));
}

TEST_CASE("Euphemy noise: point Voronoi normalizes to its own maximum", "[noise]")
{
	std::vector<float> output(5);
	const std::vector<std::uint32_t> points = { 0u };
	voronoi1D(std::span<float>(output), std::span<const std::uint32_t>(points));
	REQUIRE(output[0] == 0.0f);
	REQUIRE(output[4] == 1.0f);

	const std::vector<NoisePoint2D> corners = { { 0u, 0u }, { 3u, 3u } };
	std::vector<float> field(16);
	voronoi2D(std::span<float>(field), 4, 4, std::span<const NoisePoint2D>(corners), false, false);
	REQUIRE(field[0] == 0.0f);
	REQUIRE(field[15] == 0.0f);
	REQUIRE(field[5] > field[0]);
}

TEST_CASE("Euphemy Voronoi: a single tile tiles periodically", "[noise][voronoi]")
{
	VoronoiSettings settings;
	settings.blockSizeX = 8;
	settings.blockSizeY = 8;
	settings.blockCountX = 1;
	settings.blockCountY = 1;
	settings.normalize = false;
	settings.distance = VoronoiDistance::Euclidean;
	const auto generator = [](std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t) {
		return VoronoiOffset{ 3, 5 };
	};

	std::vector<float> distance(64);
	voronoiDistance(std::span<float>(distance), settings, generator);
	std::vector<std::uint32_t> cells(64);
	voronoiCellIndices(std::span<std::uint32_t>(cells), settings, generator);

	// The field tiles with the grid, so a pixel's nearest point may be the image of
	// the single point in a neighbouring period. That is the property the tile
	// Voronoi is for, and the 3x3 neighbourhood search is what produces it.
	for (std::uint32_t y = 0; y < 8; ++y) {
		for (std::uint32_t x = 0; x < 8; ++x) {
			double expected = std::numeric_limits<double>::max();
			for (int wrapX = -1; wrapX <= 1; ++wrapX) {
				for (int wrapY = -1; wrapY <= 1; ++wrapY) {
					const double pointX = 3.0 + wrapX * 8.0;
					const double pointY = 5.0 + wrapY * 8.0;
					expected = std::min(expected, std::hypot(double(x) - pointX, double(y) - pointY));
				}
			}
			REQUIRE(std::abs(distance[std::size_t(y) * 8 + x] - expected) < 1.0e-5);
			REQUIRE(cells[std::size_t(y) * 8 + x] == 0u);
		}
	}
}

TEST_CASE("Euphemy Voronoi: cells and distances agree with a brute-force search", "[noise][voronoi]")
{
	VoronoiSettings settings;
	settings.blockSizeX = 6;
	settings.blockSizeY = 6;
	settings.blockCountX = 3;
	settings.blockCountY = 2;
	settings.normalize = false;
	const auto generator = [](std::uint32_t tileX, std::uint32_t tileY, std::uint32_t width,
	std::uint32_t height) {
		return VoronoiOffset{ static_cast<std::int32_t>((tileX * 7 + tileY * 3) % width),
		static_cast<std::int32_t>((tileX * 5 + tileY * 11) % height) };
	};

	// The points are recomputed exactly as the generator defines them.
	std::vector<NoisePoint2D> points;
	for (std::uint32_t tileY = 0; tileY < settings.blockCountY; ++tileY) {
		for (std::uint32_t tileX = 0; tileX < settings.blockCountX; ++tileX) {
			const VoronoiOffset offset = generator(tileX, tileY, settings.blockSizeX,
			settings.blockSizeY);
			points.push_back(NoisePoint2D{
				static_cast<std::uint32_t>(tileX) * settings.blockSizeX +
				static_cast<std::uint32_t>(offset.x),
				static_cast<std::uint32_t>(tileY) * settings.blockSizeY +
				static_cast<std::uint32_t>(offset.y) });
			}
		}

		std::vector<VoronoiSample> samples(std::size_t(18) * 12);
		voronoi(std::span<VoronoiSample>(samples), settings, generator);

		for (std::uint32_t y = 0; y < 12; ++y) {
			for (std::uint32_t x = 0; x < 18; ++x) {
				const VoronoiSample& sample = samples[std::size_t(y) * 18 + x];
				// The grid wraps, so the brute force must consider the point's periodic
				// images too: that is exactly what the 3x3 neighbourhood search does.
				double best = std::numeric_limits<double>::max();
				for (std::uint32_t index = 0; index < points.size(); ++index) {
					for (int wrapX = -1; wrapX <= 1; ++wrapX) {
						for (int wrapY = -1; wrapY <= 1; ++wrapY) {
							const double px = double(points[index].x) + wrapX * 18.0;
							const double py = double(points[index].y) + wrapY * 12.0;
							const double candidate = std::hypot(double(x) - px, double(y) - py);
							if (candidate < best) {
								best = candidate;
							}
						}
					}
				}
				REQUIRE(std::abs(sample.firstDistance - best) < 1.0e-4);
				REQUIRE(sample.cell < settings.blockCountX * settings.blockCountY);
				// Ties are resolved by iteration order, so the reported cell only has to
				// be *a* nearest point - checked by measuring the distance to it.
				double cellDistance = std::numeric_limits<double>::max();
				for (int wrapX = -1; wrapX <= 1; ++wrapX) {
					for (int wrapY = -1; wrapY <= 1; ++wrapY) {
						const double px = double(points[sample.cell].x) + wrapX * 18.0;
						const double py = double(points[sample.cell].y) + wrapY * 12.0;
						cellDistance = std::min(cellDistance, std::hypot(double(x) - px, double(y) - py));
					}
				}
				REQUIRE(std::abs(cellDistance - best) < 1.0e-4);
				REQUIRE(sample.secondDistance >= sample.firstDistance);
			}
		}
	}

	TEST_CASE("Euphemy Voronoi: the seeded overload is deterministic", "[noise][voronoi]")
	{
		VoronoiSettings settings;
		settings.blockSizeX = 4;
		settings.blockSizeY = 4;
		settings.blockCountX = 2;
		settings.blockCountY = 2;

		std::vector<std::uint32_t> first(64);
		std::vector<std::uint32_t> second(64);
		std::vector<std::uint32_t> other(64);
		voronoiCellIndices(std::span<std::uint32_t>(first), settings, 7u);
		voronoiCellIndices(std::span<std::uint32_t>(second), settings, 7u);
		voronoiCellIndices(std::span<std::uint32_t>(other), settings, 8u);
		REQUIRE(first == second);
		REQUIRE(first != other);
	}

TEST_CASE("Euphemy noise: smoothStep clamps and survives a degenerate range", "[noise]")
{
	REQUIRE(smoothStep(0.0f, 1.0f, -2.0f) == 0.0f);
	REQUIRE(smoothStep(0.0f, 1.0f, 3.0f) == 1.0f);
	REQUIRE(smoothStep(0.0f, 1.0f, 0.5f) == 0.5f);
	// A zero-width range is a step at the edge, never a division by zero.
	REQUIRE(smoothStep(2.0f, 2.0f, 1.0f) == 0.0f);
	REQUIRE(smoothStep(2.0f, 2.0f, 3.0f) == 1.0f);
	float previous = 0.0f;
	for (int index = 0; index <= 20; ++index) {
		const float value = smoothStep(0.2f, 0.8f, static_cast<float>(index) / 20.0f);
		REQUIRE(value >= previous);
		previous = value;
	}
}

TEST_CASE("Euphemy noise: gradient noise is deterministic and bounded", "[noise]")
{
	REQUIRE(latticeGradient2D(1.25f, -3.5f, 7u) == latticeGradient2D(1.25f, -3.5f, 7u));
	REQUIRE(latticeGradient2D(1.25f, -3.5f, 7u) != latticeGradient2D(1.25f, -3.5f, 8u));
	for (int index = 0; index < 64; ++index) {
		const float x = static_cast<float>(index) * 0.37f - 4.0f;
		const float value = latticeGradient2D(x, x * 0.5f, 11u);
		REQUIRE(value >= 0.0f);
		REQUIRE(value <= 1.0f);
		const float fbm = latticeGradientFbm2D(x, x * 0.5f, 11u, 4);
		REQUIRE(fbm >= 0.0f);
		REQUIRE(fbm <= 1.0f);
	}
}

TEST_CASE("Euphemy noise: gradient noise has no preferred direction", "[noise]")
{
	// The noise this replaced blended corner *values* on an axis-aligned lattice, and the
	// recipes that stacked two axis-aligned gratings hatched a parchment sheet at 45
	// degrees. A gradient field must not favour any direction: measure the mean neighbour
	// difference along four directions of equal step length and compare them.
	const auto roughness = [](float stepX, float stepY) {
		double total = 0.0;
		std::size_t count = 0;
		for (int y = 0; y < 96; ++y) {
			for (int x = 0; x < 96; ++x) {
				const float here = latticeGradient2D(float(x) * 0.17f, float(y) * 0.17f, 21u);
				const float there = latticeGradient2D((float(x) + stepX) * 0.17f,
					(float(y) + stepY) * 0.17f, 21u);
				total += std::fabs(double(there) - double(here));
				++count;
			}
		}
		return total / double(count) / std::sqrt(double(stepX) * stepX + double(stepY) * stepY);
	};
	const double horizontal = roughness(1.0f, 0.0f);
	const double vertical = roughness(0.0f, 1.0f);
	const double forward = roughness(1.0f, 1.0f);
	const double backward = roughness(1.0f, -1.0f);
	CAPTURE(horizontal, vertical, forward, backward);
	const double largest = std::max({ horizontal, vertical, forward, backward });
	const double smallest = std::min({ horizontal, vertical, forward, backward });
	REQUIRE(smallest > 0.0);
	REQUIRE(largest / smallest < 1.35);
}

TEST_CASE("Euphemy noise: the octave walk handles rotation, lacunarity and no octaves", "[noise]")
{
	REQUIRE(latticeFbm2D(3.5f, -1.25f, 5u, 0) == 0.0f);
	REQUIRE(latticeGradientFbm2D(3.5f, -1.25f, 5u, 0) == 0.0f);

	const float aligned = latticeGradientFbm2D(3.5f, -1.25f, 5u, 4, 0.0f);
	const float rotated = latticeGradientFbm2D(3.5f, -1.25f, 5u, 4);
	REQUIRE(aligned != rotated);
	// A lacunarity that would not grow the octaves falls back to the classic ratio.
	REQUIRE(latticeGradientFbm2D(3.5f, -1.25f, 5u, 4, 0.5f, 1.0f) == rotated);
	REQUIRE(latticeGradientFbm2D(3.5f, -1.25f, 5u, 4, 0.5f, 0.0f) == rotated);

	// The value-noise fbm keeps its historical shape at rotation 0 and decouples at another.
	const float plain = latticeFbm2D(3.5f, -1.25f, 5u, 4, 0.0f);
	REQUIRE(plain == latticeFbm2D(3.5f, -1.25f, 5u, 4));
	REQUIRE(plain != latticeFbm2D(3.5f, -1.25f, 5u, 4, 0.7f));
}

TEST_CASE("Euphemy noise: the waveforms are periodic and bounded", "[noise][pattern]")
{
	// Zero at every integer phase, one at every half phase, for the two smooth shapes.
	for (const float phase : { 0.0f, 1.0f, 2.0f, -1.0f, -2.0f }) {
		REQUIRE(sineWave(phase) == Catch::Approx(0.0f).margin(1e-6f));
		REQUIRE(triangleWave(phase) == Catch::Approx(0.0f).margin(1e-6f));
	}
	REQUIRE(sineWave(0.5f) == Catch::Approx(1.0f).margin(1e-6f));
	REQUIRE(triangleWave(0.5f) == Catch::Approx(1.0f).margin(1e-6f));
	REQUIRE(triangleWave(0.25f) == Catch::Approx(0.5f).margin(1e-6f));
	// The sawtooth ramps and the square switches; both wrap for negative phases.
	REQUIRE(sawtoothWave(0.25f) == Catch::Approx(0.25f));
	REQUIRE(sawtoothWave(-0.25f) == Catch::Approx(0.75f));
	REQUIRE(squareWave(0.25f) == 1.0f);
	REQUIRE(squareWave(0.75f) == 0.0f);
	REQUIRE(squareWave(0.25f, 0.9f) == 1.0f);
	REQUIRE(squareWave(0.75f, 0.9f) == 1.0f);
	// A degenerate duty cycle is still a defined answer instead of a coin flip.
	REQUIRE(squareWave(0.5f, 0.0f) == 0.0f);
	REQUIRE(squareWave(0.5f, 1.0f) == 1.0f);

	for (std::size_t index = 0; index < 256; ++index) {
		const float phase = static_cast<float>(index) / 17.0f - 7.0f;
		for (const Waveform kind : { Waveform::Sine, Waveform::Triangle, Waveform::Sawtooth,
 Waveform::Square }) {
			const float value = waveform(kind, phase);
			REQUIRE(value >= 0.0f);
			REQUIRE(value <= 1.0f);
		}
	}
}

TEST_CASE("Euphemy noise: wavePattern1D spans the requested cycles", "[noise][pattern]")
{
	std::vector<float> pattern(65);
	wavePattern1D(std::span<float>(pattern), Waveform::Sine, 2.0f);
	// 65 samples over two cycles: a trough at both ends and at the halfway point, a crest at
	// the quarter points, and half height in between.
	REQUIRE(pattern.front() == Catch::Approx(0.0f).margin(1e-6f));
	REQUIRE(pattern[16] == Catch::Approx(1.0f).margin(1e-6f));
	REQUIRE(pattern[32] == Catch::Approx(0.0f).margin(1e-6f));
	REQUIRE(pattern[48] == Catch::Approx(1.0f).margin(1e-6f));
	REQUIRE(pattern.back() == Catch::Approx(0.0f).margin(1e-6f));
	REQUIRE(pattern[8] == Catch::Approx(0.5f).margin(1e-6f));

	// Zero cycles is a constant, and an empty span is not touched.
	std::vector<float> constant(8);
	wavePattern1D(std::span<float>(constant), Waveform::Triangle, 0.0f);
	for (const float value : constant) REQUIRE(value == 0.0f);
	std::vector<float> empty;
	wavePattern1D(std::span<float>(empty), Waveform::Sine, 3.0f);
}

TEST_CASE("Euphemy noise: the checkerboard alternates and the grid mask has lines", "[noise][pattern]")
{
	REQUIRE(checker2D(0.0f, 0.0f, 8.0f) == 0.0f);
	REQUIRE(checker2D(8.0f, 0.0f, 8.0f) == 1.0f);
	REQUIRE(checker2D(0.0f, 8.0f, 8.0f) == 1.0f);
	REQUIRE(checker2D(8.0f, 8.0f, 8.0f) == 0.0f);
	// Negative coordinates keep the same parity rule.
	REQUIRE(checker2D(-1.0f, 0.0f, 8.0f) == 1.0f);
	// A degenerate cell has no cells to be odd or even.
	REQUIRE(checker2D(3.0f, 4.0f, 0.0f) == 0.0f);

	std::vector<float> checker(8 * 8);
	checker2D(std::span<float>(checker), 8, 8, 2.0f);
	REQUIRE(checker[0] == 0.0f);
	REQUIRE(checker[2] == 1.0f);
	REQUIRE(checker[2 * 8 + 0] == 1.0f);
	REQUIRE(checker[2 * 8 + 2] == 0.0f);

	// The grid mask is one on a cell boundary and zero in the middle of a cell.
	REQUIRE(gridMask2D(0.0f, 4.0f, 8.0f, 2.0f) == Catch::Approx(1.0f));
	REQUIRE(gridMask2D(4.0f, 4.0f, 8.0f, 2.0f) == Catch::Approx(0.0f));
	REQUIRE(gridMask2D(8.0f, 4.0f, 8.0f, 2.0f) == Catch::Approx(1.0f));
	REQUIRE(gridMask2D(4.0f, 4.0f, 8.0f, 0.0f) == 0.0f);

	std::vector<float> grid(8 * 8);
	gridMask2D(std::span<float>(grid), 8, 8, 4.0f, 2.0f);
	REQUIRE(grid[0] == Catch::Approx(1.0f));          // a cell corner is on both lines
	REQUIRE(grid[0 * 8 + 4] == Catch::Approx(1.0f));  // the vertical line at x = 4
	REQUIRE(grid[4 * 8 + 0] == Catch::Approx(1.0f));  // the horizontal line at y = 4
	REQUIRE(grid[2 * 8 + 2] == Catch::Approx(0.0f));  // the centre of the first cell
}

TEST_CASE("Euphemy noise: cellRandom3D is a stable per-cell hash", "[noise][pattern]")
{
const float first = cellRandom3D(3, 4, 5, 7u);
REQUIRE(first == cellRandom3D(3, 4, 5, 7u));
REQUIRE(first >= 0.0f);
REQUIRE(first < 1.0f);
// Every axis and the seed are in the hash.
REQUIRE(first != cellRandom3D(4, 4, 5, 7u));
REQUIRE(first != cellRandom3D(3, 5, 5, 7u));
REQUIRE(first != cellRandom3D(3, 4, 6, 7u));
REQUIRE(first != cellRandom3D(3, 4, 5, 8u));
// Negative cells are ordinary cells, not a hole in the hash.
REQUIRE(cellRandom3D(-3, -4, -5, 7u) == cellRandom3D(-3, -4, -5, 7u));
REQUIRE(cellRandom3D(-3, -4, -5, 7u) != first);

// The distribution is roughly uniform over a block of 3D cells, which is what an object-space
// hashed-alpha stipple needs for its coverage to average to the alpha.
int buckets[4] = { 0, 0, 0, 0 };
for (int z = 0; z < 4; ++z) {
for (int y = 0; y < 16; ++y) {
for (int x = 0; x < 16; ++x) {
const float value = cellRandom3D(x, y, z, 11u);
++buckets[std::min(3, int(value * 4.0f))];
}
}
}
for (const int count : buckets) REQUIRE(count > 200);
}

TEST_CASE("Euphemy noise: cellRandom2D is a stable per-cell hash", "[noise][pattern]")
{
	const float first = cellRandom2D(3, 4, 7u);
	REQUIRE(first == cellRandom2D(3, 4, 7u));
	REQUIRE(first >= 0.0f);
	REQUIRE(first <= 1.0f);
	REQUIRE(first != cellRandom2D(4, 4, 7u));
	REQUIRE(first != cellRandom2D(3, 4, 8u));
	// Negative cells are ordinary cells, not a hole in the hash.
	REQUIRE(cellRandom2D(-3, 4, 7u) == cellRandom2D(-3, 4, 7u));
	REQUIRE(cellRandom2D(-3, 4, 7u) != first);

	// The distribution is roughly uniform, which is what a brick or star palette needs.
	int buckets[4] = { 0, 0, 0, 0 };
	for (int y = 0; y < 32; ++y) {
		for (int x = 0; x < 32; ++x) {
			const float value = cellRandom2D(x, y, 11u);
			++buckets[std::min(3, int(value * 4.0f))];
		}
	}
	for (const int count : buckets) REQUIRE(count > 128);
}
