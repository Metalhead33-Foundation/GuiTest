#ifndef EUPHNOISE_HPP
#define EUPHNOISE_HPP
/**
 * @file EuphNoise.hpp
 * @brief Deterministic 1D/2D noise generators shared by textures, terrain and GUI forges.
 *
 * The algorithm set is white, value, Perlin, bilinear Perlin, simplex,
 * Voronoi, sum of sines - but the API and the implementation changed in four
 * ways that matter:
 *
 * - **No global RNG.** The legacy `rand_*` overloads called `srand()`/`rand()`, so two
 *   generators running at once (or a generator and a library) fought over one
 *   process-wide state and a "seeded" result was not reproducible. Every random entry
 *   point here takes an engine or a callable, and every seeded entry point is a template
 *   over @ref Elv::Util::SeededRandomEngine whose default instantiation is
 *   `std::mt19937`: `whiteNoise(output, seed)` keeps its old meaning, and
 *   `whiteNoise<Elv::Util::Rng>(output, seed)` asks for the Elvavena generator instead.
 *   Nothing in this header is married to one engine.
 * - **Spans, not raw pointers.** A width/height pair next to a `float*` cannot be
 *   checked; `std::span` makes the size part of the type, and the 2D overloads take
 *   one flat span with explicit extents.
 * - **Degenerate inputs are handled, not asserted.** The legacy code divided by
 *   `size() - 1` (zero for a one-sample span), indexed one past the right edge of a
 *   value-noise lattice, looped `y < width` in the 2D simplex fill, and squared
 *   distances in 32-bit unsigned arithmetic. Each of those is clamped or widened
 *   here, and the behaviour is documented on the function.
 * - **No `glm`.** A two-integer lattice point is `NoisePoint`2D, so Euphemy does
 *   not grow a geometry dependency for a pair of `uint32_t`.
 *
 * Everything is deterministic: the same arguments produce the same bytes on every
 * platform, because the hash and the permutation table are integer operations and
 * the interpolations use `float`.
 *
 * @note The GPU plan is to move the fill loops (not the configuration) to compute
 *       shaders later; this CPU API is the reference the shaders will be checked
 *       against, which is why the degenerate-input behaviour is specified in prose.
 *       The block-based tile Voronoi is the last section of this header; both
 *       Voronoi shapes are here because they are the same family of question.
 * @note The legacy 1D simplex kernel was not a simplex kernel: it mixed the 2D skew
 *       constants into a 1D expression and returned values in roughly `[-4.6, 3.9]`.
 *       The port uses the standard 1D kernel (and normalizes the 2D kernel scale),
 *       so every simplex entry point here really is bounded by `[-1, 1]`.
 */
#include <Euphemy/Config/EuphLib.hpp>
#include <Elvavena/Util/Core/ElvRng.hpp>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <random>
#include <span>
#include <vector>

namespace Euph {
namespace Util {
namespace Noise {

/** @brief A two-integer lattice point used by the Voronoi generators. */
struct NoisePoint2D {
	/** @brief X coordinate. */
	std::uint32_t x = 0;
	/** @brief Y coordinate. */
	std::uint32_t y = 0;

	/** @brief Compares both coordinates. */
	friend constexpr bool operator==(const NoisePoint2D&, const NoisePoint2D&) = default;
};

/**
 * @brief Blends four corner values with the bilinear weights of @p tX and @p tY.
 * @param tX Horizontal blend factor, normally in `[0, 1]`.
 * @param tY Vertical blend factor, normally in `[0, 1]`.
 * @param topLeft Value of the top-left corner.
 * @param topRight Value of the top-right corner.
 * @param bottomLeft Value of the bottom-left corner.
 * @param bottomRight Value of the bottom-right corner.
 * @return The weighted average of the four corners.
 */
MH_EUPH_API float bilinearAverage(float tX, float tY, float topLeft, float topRight,
								float bottomLeft, float bottomRight);

/**
 * @brief Hermite smoothstep between two edges.
 * @param edge0 Lower edge; equal to @p edge1 gives a hard step there instead of a NaN.
 * @param edge1 Upper edge.
 * @param value Value to ease.
 * @return 0 below @p edge0, 1 above @p edge1, and a smooth ramp in between.
 * @note The easing every procedural recipe ramps a noise value through. It is here
 *       because a material that carries its own copy drifts in clamping behaviour, and
 *       because the interpolants below use the same curve on their lattices.
 */
MH_EUPH_API float smoothStep(float edge0, float edge1, float value);

/**
 * @brief Rescales a span so its smallest value is 0 and its largest is 1.
 * @param output Samples to rescale in place.
 * @note A span whose range is zero (flat, empty or a single value) is left untouched
 *       instead of producing `NaN` from a division by zero. The legacy version also
 *       started its maximum search at 0, which silently halved an all-negative range.
 */
MH_EUPH_API void normalize(std::span<float> output);

/**
 * @brief Maps `[0, 1]` values to `[-1, 1]`.
 * @param output Samples to remap in place.
 */
MH_EUPH_API void remapToSigned(std::span<float> output);

/**
 * @brief Maps `[-1, 1]` values to `[0, 1]`.
 * @param output Samples to remap in place.
 */
MH_EUPH_API void remapToUnsigned(std::span<float> output);

/**
 * @brief Fills a span with white noise in `[0, 1]`.
 * @param output Destination samples.
 * @param seed Seed of the local `std::mt19937`.
 */
MH_EUPH_API void whiteNoise(std::span<float> output, std::uint32_t seed);

/**
 * @brief Fills a span with white noise in `[0, 1]` from a caller-owned generator.
 * @tparam Rng Uniform random bit generator type (`std::mt19937`, `std::minstd_rand`, ...).
 * @param output Destination samples.
 * @param rng Generator advanced by the call.
 */
template <Elv::Util::UniformRandomEngine Rng>
void rngWhiteNoise(std::span<float> output, Rng& rng)
{
	// The generator's own range is the divisor, so the result stays in [0, 1] for any
	// unsigned engine instead of assuming RAND_MAX.
	constexpr float divisor = static_cast<float>(Rng::max());
	for (float& sample : output) {
		sample = static_cast<float>(rng()) / divisor;
	}
}

/**
 * @brief Fills a span with white noise in `[0, 1]` from a named engine type.
 * @tparam Engine Seeded engine type; `std::mt19937` is what the non-template overload uses.
 * @param output Destination samples.
 * @param seed Seed passed to the engine's constructor.
 * @note This is the extension point the header's other seeded overloads follow: the
 *       non-template `whiteNoise(span, seed)` always means `std::mt19937`, and this
 *       template is how a caller asks for a different engine without the API naming one.
 */
template <Elv::Util::SeededRandomEngine Engine>
void whiteNoise(std::span<float> output, std::uint32_t seed)
{
	Engine engine(seed);
	rngWhiteNoise(output, engine);
}

/** @brief Interpolation used when a noise lattice is resampled. */
enum class Interpolation : std::uint8_t {
	Linear,     /**< Straight `lerp`. */
	Cosine,     /**< Cosine (quarter-wave) easing. */
	SmoothStep  /**< Hermite smoothstep easing. */
};

/// @name Infinite-lattice (hashed) value noise
///@{

/**
 * @brief Samples value noise on an infinite integer lattice, without a seed array.
 * @param x Sample position.
 * @param y Sample position.
 * @param seed Hash seed.
 * @return A value in `[0, 1]`, smooth on the integer lattice.
 * @note This is the form procedural texture code wants: it needs no allocation and no
 *       lattice span, so it can be called per pixel inside an SDF or a material.
 */
MH_EUPH_API float latticeNoise2D(float x, float y, std::uint32_t seed);

/**
 * @brief Octave sum of @ref latticeNoise2D with a 2.03 frequency ratio.
 * @param x Sample position.
 * @param y Sample position.
 * @param seed Hash seed of the first octave; later octaves offset it.
 * @param octaves Number of octaves to sum; zero returns 0.
 * @param rotation Radians added to the sampling frame per octave; 0 keeps the octaves
 *                 axis-aligned (the historical behaviour), which is what stacks their
 *                 cell diagonals into visible hatching.
 * @return The normalized octave sum in `[0, 1]`.
 */
MH_EUPH_API float latticeFbm2D(float x, float y, std::uint32_t seed,
							   std::uint32_t octaves = 5, float rotation = 0.0f);

///@}


/// @name Infinite-lattice (hashed) gradient noise
///@{

/**
 * @brief Samples gradient (Perlin) noise on an infinite integer lattice.
 * @param x Sample position.
 * @param y Sample position.
 * @param seed Hash seed.
 * @return A value in `[0, 1]`.
 *
 * @note This is the general-purpose primitive; prefer it over @ref latticeNoise2D when a
 *       field has to read as *texture* rather than as a lattice.
 *
 * @ref latticeNoise2D blends four corner **values**, so its iso-contours run along the
 * cell diagonals, every cell has a flat plateau in its middle, and a coarse lattice shows
 * up as diamonds. Gradient noise blends four corner **gradients**, so it has no plateau
 * and no preferred direction. Neither replaces the other: value noise is cheaper and its
 * diamonds are sometimes the point, gradient noise is what a stone face or a parchment
 * sheet wants.
 */
MH_EUPH_API float latticeGradient2D(float x, float y, std::uint32_t seed);

/**
 * @brief Octave sum of @ref latticeGradient2D that rotates every octave.
 * @param x Sample position.
 * @param y Sample position.
 * @param seed Hash seed of the first octave; later octaves offset it.
 * @param octaves Number of octaves to sum; zero returns 0.
 * @param rotation Radians added to the sampling frame per octave.
 * @param lacunarity Frequency ratio between octaves.
 * @return The normalized octave sum in `[0, 1]`.
 *
 * The rotation is the point of this function. An fbm that only *translates* its octaves
 * keeps every lattice parallel, so the ridges of the interpolant line up and the sum
 * reads as hatching; rotating by a non-multiple of 90 degrees decorrelates them.
 */
MH_EUPH_API float latticeGradientFbm2D(float x, float y, std::uint32_t seed,
									   std::uint32_t octaves = 5, float rotation = 0.5f,
									   float lacunarity = 2.03f);

///@}


/// @name Value noise
///@{

/**
 * @brief Resamples a 1D lattice into @p output with the requested easing.
 * @param output Destination samples.
 * @param points Lattice values, evenly spaced over the output.
 * @param interpolation Easing applied between two neighbouring lattice values.
 * @note A one-sample output or a one-value lattice repeats the lattice's first value
 *       for every sample instead of dividing by zero.
 */
MH_EUPH_API void valueNoise1D(std::span<float> output, std::span<const float> points,
							Interpolation interpolation = Interpolation::Linear);

/**
 * @brief Resamples a 2D lattice into a flat, row-major destination.
 * @param output Destination samples; `outWidth * outHeight` entries are written.
 * @param outWidth Destination width in samples.
 * @param outHeight Destination height in samples.
 * @param input Source lattice; `inWidth * inHeight` entries are read.
 * @param inWidth Source width in samples.
 * @param inHeight Source height in samples.
 * @param interpolation Easing applied between four neighbouring lattice values.
 * @note Edge samples clamp to the last lattice row/column instead of reading past it.
 */
MH_EUPH_API void valueNoise2D(std::span<float> output, std::uint32_t outWidth,
							std::uint32_t outHeight, std::span<const float> input,
							std::uint32_t inWidth, std::uint32_t inHeight,
							Interpolation interpolation = Interpolation::Linear);

/**
 * @brief Fills a span with value noise over a random lattice of @p pointCount values.
 * @param output Destination samples.
 * @param seed Seed of the local `std::mt19937`.
 * @param pointCount Number of lattice values.
 * @param interpolation Easing applied between neighbouring lattice values.
 */
MH_EUPH_API void valueNoise1D(std::span<float> output, std::uint32_t seed,
							std::uint32_t pointCount,
							Interpolation interpolation = Interpolation::Linear);

/**
 * @brief Fills a flat destination with value noise over a random lattice.
 * @param output Destination samples; `outWidth * outHeight` entries are written.
 * @param outWidth Destination width in samples.
 * @param outHeight Destination height in samples.
 * @param seed Seed of the local `std::mt19937`.
 * @param inWidth Lattice width in samples.
 * @param inHeight Lattice height in samples.
 * @param interpolation Easing applied between four neighbouring lattice values.
 */
MH_EUPH_API void valueNoise2D(std::span<float> output, std::uint32_t outWidth,
							std::uint32_t outHeight, std::uint32_t seed,
							std::uint32_t inWidth, std::uint32_t inHeight,
							Interpolation interpolation = Interpolation::Linear);

/**
 * @brief Fills a span with value noise from a caller-owned generator.
 * @tparam Rng Uniform random bit generator type.
 * @param output Destination samples.
 * @param rng Generator advanced by the call.
 * @param pointCount Number of lattice values.
 * @param interpolation Easing applied between neighbouring lattice values.
 */
template <Elv::Util::UniformRandomEngine Rng>
void rngValueNoise1D(std::span<float> output, Rng& rng, std::uint32_t pointCount,
					Interpolation interpolation = Interpolation::Linear)
{
	std::vector<float> lattice(pointCount);
	rngWhiteNoise(std::span<float>(lattice), rng);
	valueNoise1D(output, std::span<const float>(lattice), interpolation);
}

/**
 * @brief Fills a flat destination with value noise from a caller-owned generator.
 * @tparam Rng Uniform random bit generator type.
 * @param output Destination samples; `outWidth * outHeight` entries are written.
 * @param outWidth Destination width in samples.
 * @param outHeight Destination height in samples.
 * @param rng Generator advanced by the call.
 * @param inWidth Lattice width in samples.
 * @param inHeight Lattice height in samples.
 * @param interpolation Easing applied between four neighbouring lattice values.
 */
template <Elv::Util::UniformRandomEngine Rng>
void rngValueNoise2D(std::span<float> output, std::uint32_t outWidth, std::uint32_t outHeight,
					Rng& rng, std::uint32_t inWidth, std::uint32_t inHeight,
					Interpolation interpolation = Interpolation::Linear)
{
	std::vector<float> lattice(std::size_t(inWidth) * inHeight);
	rngWhiteNoise(std::span<float>(lattice), rng);
	valueNoise2D(output, outWidth, outHeight, std::span<const float>(lattice), inWidth, inHeight,
				interpolation);
}

/**
 * @brief Fills a span with value noise over a random lattice, using a named engine type.
 * @tparam Engine Seeded engine type; the non-template overload uses `std::mt19937`.
 * @param output Destination samples.
 * @param seed Seed passed to the engine's constructor.
 * @param pointCount Number of lattice values.
 * @param interpolation Easing applied between neighbouring lattice values.
 */
template <Elv::Util::SeededRandomEngine Engine>
void valueNoise1D(std::span<float> output, std::uint32_t seed, std::uint32_t pointCount,
				  Interpolation interpolation = Interpolation::Linear)
{
	Engine engine(seed);
	rngValueNoise1D(output, engine, pointCount, interpolation);
}

/**
 * @brief Fills a flat destination with value noise over a random lattice, using a named engine type.
 * @tparam Engine Seeded engine type; the non-template overload uses `std::mt19937`.
 * @param output Destination samples; `outWidth * outHeight` entries are written.
 * @param outWidth Destination width in samples.
 * @param outHeight Destination height in samples.
 * @param seed Seed passed to the engine's constructor.
 * @param inWidth Lattice width in samples.
 * @param inHeight Lattice height in samples.
 * @param interpolation Easing applied between four neighbouring lattice values.
 */
template <Elv::Util::SeededRandomEngine Engine>
void valueNoise2D(std::span<float> output, std::uint32_t outWidth, std::uint32_t outHeight,
				  std::uint32_t seed, std::uint32_t inWidth, std::uint32_t inHeight,
				  Interpolation interpolation = Interpolation::Linear)
{
	Engine engine(seed);
	rngValueNoise2D(output, outWidth, outHeight, engine, inWidth, inHeight, interpolation);
}

///@}

/// @name Perlin noise
///@{

/**
 * @brief Samples a 1D Perlin lattice with smoothstep fading.
 * @param seed Lattice values; the lattice wraps over this span.
 * @param x Sample position.
 * @param pitch Distance between two lattice samples; zero returns 0.
 * @return The interpolated value at @p x, or 0 for an empty @p seed span.
 */
MH_EUPH_API float perlin1D(std::span<const float> seed, std::uint32_t x, std::uint32_t pitch);

/**
 * @brief Fills a span with octave-summed 1D Perlin noise.
 * @param output Destination samples.
 * @param seed Lattice values; the lattice wraps over this span.
 * @param octaves Number of octaves to sum; octaves narrower than one sample are skipped.
 * @param scaleBias Per-octave frequency multiplier.
 * @param shouldNormalize Rescale the finished span into `[0, 1]`.
 * @note An empty @p seed span leaves @p output zero-filled.
 */
MH_EUPH_API void perlin1D(std::span<float> output, std::span<const float> seed,
						std::uint32_t octaves, float scaleBias = 2.0f,
						bool shouldNormalize = false);

/**
 * @brief Samples a 2D Perlin lattice with smoothstep fading.
 * @param width Lattice width in samples.
 * @param height Lattice height in samples.
 * @param seed Lattice values, row-major; `width * height` entries are read.
 * @param x Sample position.
 * @param y Sample position.
 * @param horizontalPitch Horizontal distance between lattice samples; zero returns 0.
 * @param verticalPitch Vertical distance between lattice samples; zero returns 0.
 * @return The bilinearly faded value at `(x, y)`.
 */
MH_EUPH_API float perlin2D(std::uint32_t width, std::uint32_t height, const float* seed,
						std::uint32_t x, std::uint32_t y, std::uint32_t horizontalPitch,
						std::uint32_t verticalPitch);

/**
 * @brief Fills a flat, row-major destination with octave-summed 2D Perlin noise.
 * @param output Destination samples; `width * height` entries are written.
 * @param width Destination width in samples.
 * @param height Destination height in samples.
 * @param seed Lattice values, row-major; `width * height` entries are read.
 * @param octaves Number of octaves to sum.
 * @param scaleBias Per-octave frequency multiplier.
 * @param shouldNormalize Rescale the finished span into `[0, 1]`.
 */
MH_EUPH_API void perlin2D(std::span<float> output, std::uint32_t width, std::uint32_t height,
						std::span<const float> seed, std::uint32_t octaves,
						float scaleBias = 2.0f, bool shouldNormalize = false);

/**
 * @brief Fills a span with octave-summed 1D Perlin noise over a random lattice.
 * @param output Destination samples.
 * @param seed Seed of the local `std::mt19937`, which also generates the lattice.
 * @param octaves Number of octaves to sum.
 * @param scaleBias Per-octave frequency multiplier.
 * @param shouldNormalize Rescale the finished span into `[0, 1]`.
 */
MH_EUPH_API void perlin1D(std::span<float> output, std::uint32_t seed, std::uint32_t octaves,
						float scaleBias = 2.0f, bool shouldNormalize = false);

/**
 * @brief Fills a flat destination with octave-summed 2D Perlin noise over a random lattice.
 * @param output Destination samples; `width * height` entries are written.
 * @param width Destination width in samples.
 * @param height Destination height in samples.
 * @param seed Seed of the local `std::mt19937`, which also generates the lattice.
 * @param octaves Number of octaves to sum.
 * @param scaleBias Per-octave frequency multiplier.
 * @param shouldNormalize Rescale the finished span into `[0, 1]`.
 */
MH_EUPH_API void perlin2D(std::span<float> output, std::uint32_t width, std::uint32_t height,
						std::uint32_t seed, std::uint32_t octaves, float scaleBias = 2.0f,
						bool shouldNormalize = false);

/**
 * @brief Fills a span with octave-summed 1D Perlin noise, using a named engine type.
 * @tparam Engine Seeded engine type; the non-template overload uses `std::mt19937`.
 * @param output Destination samples.
 * @param seed Seed of the engine that generates the lattice.
 * @param octaves Number of octaves to sum.
 * @param scaleBias Per-octave frequency multiplier.
 * @param shouldNormalize Rescale the finished span into `[0, 1]`.
 */
template <Elv::Util::SeededRandomEngine Engine>
void perlin1D(std::span<float> output, std::uint32_t seed, std::uint32_t octaves,
			  float scaleBias = 2.0f, bool shouldNormalize = false)
{
	Engine engine(seed);
	std::vector<float> lattice(output.size());
	rngWhiteNoise(std::span<float>(lattice), engine);
	perlin1D(output, std::span<const float>(lattice), octaves, scaleBias, shouldNormalize);
}

/**
 * @brief Fills a flat destination with octave-summed 2D Perlin noise, using a named engine type.
 * @tparam Engine Seeded engine type; the non-template overload uses `std::mt19937`.
 * @param output Destination samples; `width * height` entries are written.
 * @param width Destination width in samples.
 * @param height Destination height in samples.
 * @param seed Seed of the engine that generates the lattice.
 * @param octaves Number of octaves to sum.
 * @param scaleBias Per-octave frequency multiplier.
 * @param shouldNormalize Rescale the finished span into `[0, 1]`.
 */
template <Elv::Util::SeededRandomEngine Engine>
void perlin2D(std::span<float> output, std::uint32_t width, std::uint32_t height,
			  std::uint32_t seed, std::uint32_t octaves, float scaleBias = 2.0f,
			  bool shouldNormalize = false)
{
	Engine engine(seed);
	std::vector<float> lattice(std::size_t(width) * height);
	rngWhiteNoise(std::span<float>(lattice), engine);
	perlin2D(output, width, height, std::span<const float>(lattice), octaves, scaleBias,
			 shouldNormalize);
}

///@}

/// @name Bilinear Perlin noise (perlin detail over a bilinear ramp)
///@{

/**
 * @brief Fills a span with a bilinear ramp plus octave-summed Perlin detail.
 * @param output Destination samples.
 * @param seed Lattice values for the Perlin octaves.
 * @param octaves Number of octaves; octave 0 is the ramp itself.
 * @param valA Ramp value at the first sample.
 * @param valB Ramp value at the last sample.
 * @param scaleBias Per-octave frequency multiplier.
 * @param cornerBias Weight of the ramp relative to the detail, in `[0, 1]`.
 */
MH_EUPH_API void bilinearPerlin1D(std::span<float> output, std::span<const float> seed,
								std::uint32_t octaves, float valA, float valB,
								float scaleBias = 2.0f, float cornerBias = 0.5f);

/**
 * @brief Fills a flat destination with a bilinear ramp plus Perlin detail.
 * @param output Destination samples; `width * height` entries are written.
 * @param width Destination width in samples.
 * @param height Destination height in samples.
 * @param seed Lattice values for the Perlin octaves.
 * @param octaves Number of octaves; octave 0 is the ramp itself.
 * @param topLeft Ramp value at the top-left corner.
 * @param topRight Ramp value at the top-right corner.
 * @param bottomLeft Ramp value at the bottom-left corner.
 * @param bottomRight Ramp value at the bottom-right corner.
 * @param scaleBias Per-octave frequency multiplier.
 * @param cornerBias Weight of the ramp relative to the detail, in `[0, 1]`.
 */
MH_EUPH_API void bilinearPerlin2D(std::span<float> output, std::uint32_t width,
								std::uint32_t height, std::span<const float> seed,
								std::uint32_t octaves, float topLeft, float topRight,
								float bottomLeft, float bottomRight,
								float scaleBias = 2.0f, float cornerBias = 0.5f);

/**
 * @brief Seeded convenience overload of @ref bilinearPerlin1D.
 * @param output Destination samples.
 * @param seed Seed of the local `std::mt19937`.
 * @param octaves Number of octaves.
 * @param valA Ramp value at the first sample.
 * @param valB Ramp value at the last sample.
 * @param scaleBias Per-octave frequency multiplier.
 * @param cornerBias Weight of the ramp relative to the detail.
 */
MH_EUPH_API void bilinearPerlin1D(std::span<float> output, std::uint32_t seed,
								std::uint32_t octaves, float valA, float valB,
								float scaleBias = 2.0f, float cornerBias = 0.5f);

/**
 * @brief Seeded convenience overload of @ref bilinearPerlin2D.
 * @param output Destination samples.
 * @param width Destination width in samples.
 * @param height Destination height in samples.
 * @param seed Seed of the local `std::mt19937`.
 * @param octaves Number of octaves.
 * @param topLeft Ramp value at the top-left corner.
 * @param topRight Ramp value at the top-right corner.
 * @param bottomLeft Ramp value at the bottom-left corner.
 * @param bottomRight Ramp value at the bottom-right corner.
 * @param scaleBias Per-octave frequency multiplier.
 * @param cornerBias Weight of the ramp relative to the detail.
 */
MH_EUPH_API void bilinearPerlin2D(std::span<float> output, std::uint32_t width,
								std::uint32_t height, std::uint32_t seed,
								std::uint32_t octaves, float topLeft, float topRight,
								float bottomLeft, float bottomRight,
								float scaleBias = 2.0f, float cornerBias = 0.5f);

/**
 * @brief Seeded convenience overload of @ref bilinearPerlin1D, using a named engine type.
 * @tparam Engine Seeded engine type; the non-template overload uses `std::mt19937`.
 * @param output Destination samples.
 * @param seed Seed of the engine that generates the lattice.
 * @param octaves Number of octaves.
 * @param valA Ramp value at the first sample.
 * @param valB Ramp value at the last sample.
 * @param scaleBias Per-octave frequency multiplier.
 * @param cornerBias Weight of the ramp relative to the detail.
 */
template <Elv::Util::SeededRandomEngine Engine>
void bilinearPerlin1D(std::span<float> output, std::uint32_t seed, std::uint32_t octaves,
					  float valA, float valB, float scaleBias = 2.0f, float cornerBias = 0.5f)
{
	Engine engine(seed);
	std::vector<float> lattice(output.size());
	rngWhiteNoise(std::span<float>(lattice), engine);
	bilinearPerlin1D(output, std::span<const float>(lattice), octaves, valA, valB, scaleBias,
					 cornerBias);
}

/**
 * @brief Seeded convenience overload of @ref bilinearPerlin2D, using a named engine type.
 * @tparam Engine Seeded engine type; the non-template overload uses `std::mt19937`.
 * @param output Destination samples; `width * height` entries are written.
 * @param width Destination width in samples.
 * @param height Destination height in samples.
 * @param seed Seed of the engine that generates the lattice.
 * @param octaves Number of octaves.
 * @param topLeft Ramp value at the top-left corner.
 * @param topRight Ramp value at the top-right corner.
 * @param bottomLeft Ramp value at the bottom-left corner.
 * @param bottomRight Ramp value at the bottom-right corner.
 * @param scaleBias Per-octave frequency multiplier.
 * @param cornerBias Weight of the ramp relative to the detail.
 */
template <Elv::Util::SeededRandomEngine Engine>
void bilinearPerlin2D(std::span<float> output, std::uint32_t width, std::uint32_t height,
					  std::uint32_t seed, std::uint32_t octaves, float topLeft, float topRight,
					  float bottomLeft, float bottomRight, float scaleBias = 2.0f,
					  float cornerBias = 0.5f)
{
	Engine engine(seed);
	std::vector<float> lattice(std::size_t(width) * height);
	rngWhiteNoise(std::span<float>(lattice), engine);
	bilinearPerlin2D(output, width, height, std::span<const float>(lattice), octaves, topLeft,
					 topRight, bottomLeft, bottomRight, scaleBias, cornerBias);
}

///@}

/// @name Simplex noise
///@{

/** @brief A 512-entry simplex permutation table (`uint8_t`, so every lookup masks). */
using SimplexPermutationTable = std::array<std::uint8_t, 512>;

/**
 * @brief Builds a deterministically shuffled simplex permutation table.
 * @param seed Seed of the local `std::mt19937`.
 * @return A 512-entry table (the 0..255 permutation emitted twice).
 */
MH_EUPH_API SimplexPermutationTable makeSimplexPermutation(std::uint32_t seed);

/**
 * @brief Builds a deterministically shuffled simplex permutation table from a caller-owned engine.
 * @tparam Engine Uniform engine type; anything the standard `<random>` algorithms accept works.
 * @param engine Engine advanced by the shuffle.
 * @return A 512-entry table (the 0..255 permutation emitted twice).
 * @note This is the form a caller wants when the same engine also drives other work: the
 *       table walk and the noise share one stream instead of two engines seeded alike.
 */
template <Elv::Util::UniformRandomEngine Engine>
SimplexPermutationTable makeSimplexPermutation(Engine& engine)
{
	SimplexPermutationTable table {};
	std::array<std::uint8_t, 256> base {};
	for (std::size_t index = 0; index < base.size(); ++index) {
		base[index] = static_cast<std::uint8_t>(index);
	}
	std::shuffle(base.begin(), base.end(), engine);
	for (std::size_t index = 0; index < table.size(); ++index) {
		table[index] = base[index & 255u];
	}
	return table;
}

/**
 * @brief Builds a permutation table from a seed, using a named engine type.
 * @tparam Engine Seeded engine type; the non-template overload uses `std::mt19937`.
 * @param seed Seed passed to the engine's constructor.
 * @return A 512-entry table (the 0..255 permutation emitted twice).
 */
template <Elv::Util::SeededRandomEngine Engine>
SimplexPermutationTable makeSimplexPermutation(std::uint32_t seed)
{
	Engine engine(seed);
	return makeSimplexPermutation(engine);
}

/**
 * @brief Gradient of the 1D simplex kernel.
 * @param hash Permutation hash value; only the low four bits are used.
 * @param x Distance along the axis.
 * @return The signed gradient times @p x.
 */
MH_EUPH_API float simplexGrad1D(std::uint32_t hash, float x);

/**
 * @brief Gradient of the 2D simplex kernel.
 * @param hash Permutation hash value; only the low three bits are used.
 * @param x X distance to the corner.
 * @param y Y distance to the corner.
 * @return The dot product of the corner's gradient with `(x, y)`.
 */
MH_EUPH_API float simplexGrad2D(std::uint32_t hash, float x, float y);

/**
 * @brief Evaluates 1D simplex noise at one position.
 * @param perm Permutation table.
 * @param x Sample position.
 * @return A value in `[-1, 1]`.
 */
MH_EUPH_API float simplexNoise1D(const SimplexPermutationTable& perm, float x);

/**
 * @brief Evaluates 2D simplex noise at one position.
 * @param perm Permutation table.
 * @param x Sample position.
 * @param y Sample position.
 * @return A value in `[-1, 1]`.
 */
MH_EUPH_API float simplexNoise2D(const SimplexPermutationTable& perm, float x, float y);

/**
 * @brief Fills a span with 1D simplex noise.
 * @param perm Permutation table.
 * @param output Destination samples.
 * @param frequencyScale Cycles across the span; the sample position is
 *        `x / (size - 1) * frequencyScale`.
 */
MH_EUPH_API void simplexNoise1D(const SimplexPermutationTable& perm, std::span<float> output,
								float frequencyScale = 1.0f);

/**
 * @brief Fills a flat, row-major destination with 2D simplex noise.
 * @param perm Permutation table.
 * @param output Destination samples; `width * height` entries are written.
 * @param width Destination width in samples.
 * @param height Destination height in samples.
 * @param frequencyScale Cycles across each axis.
 */
MH_EUPH_API void simplexNoise2D(const SimplexPermutationTable& perm, std::span<float> output,
								std::uint32_t width, std::uint32_t height,
								float frequencyScale = 1.0f);

///@}

/// @name Structured patterns (checker, grid, waves)
///@{

/**
 * @brief Hashes one integer lattice cell to `[0, 1]`.
 * @param cellX Cell coordinate along X; negatives are fine.
 * @param cellY Cell coordinate along Y; negatives are fine.
 * @param seed Hash seed.
 * @return A deterministic value in `[0, 1]` for that cell.
 *
 * This is the primitive every *structured* pattern needs and the noise had no public name
 * for: a brick's hue, a plank's grain offset, a tile's palette index, a star's brightness and
 * a speckle's placement are all "one random value per cell", not "a smooth field". The hash is
 * the same integer mix the hashed lattice noise uses, so a cell value and a lattice sample
 * agree about what cell they are in.
 *
 * @note Consecutive cells are independent by construction; there is no correlation to exploit
 *       and none to worry about.
 */
MH_EUPH_API float cellRandom2D(std::int32_t cellX, std::int32_t cellY, std::uint32_t seed) noexcept;

/**
 * @brief Hashes one integer 3D lattice cell to `[0, 1]`.
 * @param cellX Cell coordinate along X; negatives are fine.
 * @param cellY Cell coordinate along Y; negatives are fine.
 * @param cellZ Cell coordinate along Z; negatives are fine.
 * @param seed Hash seed.
 * @return A deterministic value in `[0, 1]` for that cell.
 *
 * The 3D sibling of @ref cellRandom2D, for patterns that live on a surface in object or world
 * space rather than on a 2D grid: the Lotte hashed-alpha stencil (`Material::hashedAlphaObjectSpace`)
 * hashes two lattice scales of a fragment's object-space position with it. `hashUints` mixes two
 * words, so X and Z fold into one and Y is the other - the shader twin `procCellRandom3D` folds
 * the same way.
 */
MH_EUPH_API float cellRandom3D(std::int32_t cellX, std::int32_t cellY, std::int32_t cellZ,
		std::uint32_t seed) noexcept;

/**
 * @brief Checkerboard pattern: 0 or 1 per cell.
 * @param x Sample position in pixels.
 * @param y Sample position in pixels.
 * @param cellSize Cell edge in pixels; zero or negative returns 0.
 * @return 1 on odd cells, 0 on even ones.
 * @note Unfiltered by design: a checker is a calibration pattern, and anti-aliasing it here
 *       would hide the aliasing a caller is trying to see.
 */
MH_EUPH_API float checker2D(float x, float y, float cellSize) noexcept;

/**
 * @brief Fills a flat, row-major image with a checkerboard.
 * @param output Destination samples; `width * height` entries are written.
 * @param width Destination width in samples.
 * @param height Destination height in samples.
 * @param cellSize Cell edge in samples; zero or negative fills with zeros.
 * @throws std::invalid_argument When the destination span is too small.
 */
MH_EUPH_API void checker2D(std::span<float> output, std::uint32_t width, std::uint32_t height,
						   float cellSize);

/**
 * @brief Grid-line mask: 1 on a cell boundary, 0 inside a cell.
 * @param x Sample position in pixels.
 * @param y Sample position in pixels.
 * @param cellSize Cell edge in pixels; zero or negative returns 0.
 * @param thickness Full width of the line in pixels; zero or negative returns 0.
 * @return A soft-edged mask, 1 within half the thickness and fading to 0 at @p thickness.
 */
MH_EUPH_API float gridMask2D(float x, float y, float cellSize, float thickness) noexcept;

/**
 * @brief Fills a flat, row-major image with a grid-line mask.
 * @param output Destination samples; `width * height` entries are written.
 * @param width Destination width in samples.
 * @param height Destination height in samples.
 * @param cellSize Cell edge in samples.
 * @param thickness Full width of the line in samples.
 * @throws std::invalid_argument When the destination span is too small.
 */
MH_EUPH_API void gridMask2D(std::span<float> output, std::uint32_t width, std::uint32_t height,
							float cellSize, float thickness);

/** @brief The four periodic waveforms a stripe or ripple recipe needs. */
enum class Waveform : std::uint8_t {
	Sine,     /**< Smooth, `0` at the start of each cycle. */
	Triangle, /**< Linear up then down. */
	Sawtooth, /**< Linear ramp, `0` to just under `1`. */
	Square    /**< Two levels, duty-cycle controlled. */
};

/**
 * @brief Evaluates a waveform at a phase measured in turns.
 * @param kind Waveform to evaluate.
 * @param phase Position in cycles; `1.0` is one full turn, negatives wrap.
 * @param dutyCycle High fraction of a square wave, in `(0, 1)`; ignored by the others.
 * @return The waveform value in `[0, 1]`.
 *
 * Everything is in **turns**, not radians: a recipe says "eight rings across this plank" and
 * writes `phase = distance * 8`, which is the arithmetic a texture wants. `std::sin` is used
 * only by the sine case.
 */
MH_EUPH_API float waveform(Waveform kind, float phase, float dutyCycle = 0.5f) noexcept;

/**
 * @brief Sine wave, `0` at every integer phase.
 * @param phase Position in cycles.
 * @return A value in `[0, 1]`.
 */
MH_EUPH_API float sineWave(float phase) noexcept;

/**
 * @brief Triangle wave, `0` at every integer phase.
 * @param phase Position in cycles.
 * @return A value in `[0, 1]`.
 */
MH_EUPH_API float triangleWave(float phase) noexcept;

/**
 * @brief Sawtooth wave, rising from `0` towards `1` over one cycle.
 * @param phase Position in cycles.
 * @return A value in `[0, 1)`.
 */
MH_EUPH_API float sawtoothWave(float phase) noexcept;

/**
 * @brief Square wave.
 * @param phase Position in cycles.
 * @param dutyCycle High fraction of the cycle, clamped into `(0, 1)`.
 * @return 1 during the high part, 0 otherwise.
 */
MH_EUPH_API float squareWave(float phase, float dutyCycle = 0.5f) noexcept;

/**
 * @brief Fills a span with a periodic waveform across its whole length.
 * @param output Destination samples.
 * @param kind Waveform to fill with.
 * @param cycles Number of full turns across the span; zero fills with the waveform at phase 0.
 * @param dutyCycle High fraction of a square wave, in `(0, 1)`.
 */
MH_EUPH_API void wavePattern1D(std::span<float> output, Waveform kind, float cycles,
							   float dutyCycle = 0.5f);

///@}

/// @name Voronoi / Worley noise over explicit points
///@{

/** @brief Returns a random 1D lattice offset in `[0, max)`; used by sector Voronoi. */
using RandomOffset1D = std::function<std::uint32_t(std::uint32_t max)>;

/** @brief Returns a random 2D lattice offset in `[0, max)` per axis. */
using RandomOffset2D = std::function<NoisePoint2D(NoisePoint2D max)>;

/**
 * @brief Builds a sector-offset callable over a caller-owned engine.
 * @tparam Engine Uniform engine type.
 * @param engine Engine advanced by every offset draw.
 * @return A callable suitable for @ref sectorVoronoi1D.
 * @warning The callable holds a reference to @p engine, so the engine must outlive it.
 */
template <Elv::Util::UniformRandomEngine Engine> RandomOffset1D seededOffset1D(Engine& engine)
{
	return [&engine](std::uint32_t max) {
		return max == 0 ? 0u : std::uniform_int_distribution<std::uint32_t>(0, max - 1)(engine);
	};
}

/**
 * @brief Builds a 2D sector-offset callable over a caller-owned engine.
 * @tparam Engine Uniform engine type.
 * @param engine Engine advanced by every offset draw.
 * @return A callable suitable for @ref sectorVoronoi2D.
 * @warning The callable holds a reference to @p engine, so the engine must outlive it.
 */
template <Elv::Util::UniformRandomEngine Engine> RandomOffset2D seededOffset2D(Engine& engine)
{
	return [&engine](NoisePoint2D max) {
		return NoisePoint2D {
			max.x == 0 ? 0u
					   : std::uniform_int_distribution<std::uint32_t>(0, max.x - 1)(engine),
			max.y == 0 ? 0u
					   : std::uniform_int_distribution<std::uint32_t>(0, max.y - 1)(engine) };
	};
}

/**
 * @brief Fills a span with the distance to the nearest of @p points.
 * @param output Destination samples.
 * @param points Point positions in sample units.
 * @param invert Mirror the normalized result (`1 - d`).
 * @note The result is normalized by its own maximum; a span with no in-range distance
 *       (no points) is zero-filled.
 */
MH_EUPH_API void voronoi1D(std::span<float> output, std::span<const std::uint32_t> points,
						bool invert = false);

/**
 * @brief Fills a flat, row-major destination with the distance to the nearest point.
 * @param output Destination samples; `width * height` entries are written.
 * @param width Destination width in samples.
 * @param height Destination height in samples.
 * @param points Point positions in sample units.
 * @param squared Keep the squared distance instead of the Euclidean one.
 * @param invert Mirror the normalized result (`1 - d`).
 * @note Distances are accumulated in 64-bit integers, so large coordinates cannot wrap.
 */
MH_EUPH_API void voronoi2D(std::span<float> output, std::uint32_t width, std::uint32_t height,
						std::span<const NoisePoint2D> points, bool squared = true,
						bool invert = false);

/**
 * @brief Fills a span with sector-based Voronoi noise.
 * @param output Destination samples.
 * @param sectorSize Width of one sector in samples.
 * @param offset Callable that returns a point offset inside a sector.
 * @param invert Mirror the normalized result.
 */
MH_EUPH_API void sectorVoronoi1D(std::span<float> output, std::uint32_t sectorSize,
								const RandomOffset1D& offset, bool invert = false);

/**
 * @brief Fills a flat destination with sector-based 2D Voronoi noise.
 * @param output Destination samples; `width * height` entries are written.
 * @param width Destination width in samples.
 * @param height Destination height in samples.
 * @param sectorWidth Width of one sector in samples.
 * @param sectorHeight Height of one sector in samples.
 * @param offset Callable that returns a point offset inside a sector.
 * @param squared Keep the squared distance instead of the Euclidean one.
 * @param invert Mirror the normalized result.
 */
MH_EUPH_API void sectorVoronoi2D(std::span<float> output, std::uint32_t width,
								std::uint32_t height, std::uint32_t sectorWidth,
								std::uint32_t sectorHeight, const RandomOffset2D& offset,
								bool squared = true, bool invert = false);

/**
 * @brief Seeded convenience overload of @ref sectorVoronoi1D.
 * @param output Destination samples.
 * @param sectorSize Width of one sector in samples.
 * @param seed Seed of the local `std::mt19937`.
 * @param invert Mirror the normalized result.
 */
MH_EUPH_API void sectorVoronoi1D(std::span<float> output, std::uint32_t sectorSize,
								std::uint32_t seed, bool invert = false);

/**
 * @brief Seeded convenience overload of @ref sectorVoronoi2D.
 * @param output Destination samples; `width * height` entries are written.
 * @param width Destination width in samples.
 * @param height Destination height in samples.
 * @param sectorWidth Width of one sector in samples.
 * @param sectorHeight Height of one sector in samples.
 * @param seed Seed of the local `std::mt19937`.
 * @param squared Keep the squared distance instead of the Euclidean one.
 * @param invert Mirror the normalized result.
 */
MH_EUPH_API void sectorVoronoi2D(std::span<float> output, std::uint32_t width,
								std::uint32_t height, std::uint32_t sectorWidth,
								std::uint32_t sectorHeight, std::uint32_t seed,
								bool squared = true, bool invert = false);

/**
 * @brief Seeded convenience overload of @ref sectorVoronoi1D, using a named engine type.
 * @tparam Engine Seeded engine type; the non-template overload uses `std::mt19937`.
 * @param output Destination samples.
 * @param sectorSize Width of one sector in samples.
 * @param seed Seed passed to the engine's constructor.
 * @param invert Mirror the normalized result.
 */
template <Elv::Util::SeededRandomEngine Engine>
void sectorVoronoi1D(std::span<float> output, std::uint32_t sectorSize, std::uint32_t seed,
					 bool invert = false)
{
	Engine engine(seed);
	sectorVoronoi1D(output, sectorSize, seededOffset1D(engine), invert);
}

/**
 * @brief Seeded convenience overload of @ref sectorVoronoi2D, using a named engine type.
 * @tparam Engine Seeded engine type; the non-template overload uses `std::mt19937`.
 * @param output Destination samples; `width * height` entries are written.
 * @param width Destination width in samples.
 * @param height Destination height in samples.
 * @param sectorWidth Width of one sector in samples.
 * @param sectorHeight Height of one sector in samples.
 * @param seed Seed passed to the engine's constructor.
 * @param squared Keep the squared distance instead of the Euclidean one.
 * @param invert Mirror the normalized result.
 */
template <Elv::Util::SeededRandomEngine Engine>
void sectorVoronoi2D(std::span<float> output, std::uint32_t width, std::uint32_t height,
					 std::uint32_t sectorWidth, std::uint32_t sectorHeight, std::uint32_t seed,
					 bool squared = true, bool invert = false)
{
	Engine engine(seed);
	sectorVoronoi2D(output, width, height, sectorWidth, sectorHeight, seededOffset2D(engine),
					squared, invert);
}

///@}

/// @name Tile Voronoi (block grid, wrapping)
///@{

/**
 * @brief Tile Voronoi over a `blockCount x blockSize` grid that wraps at the border.
 *
 * This is the warm-up algorithm of the Qt playground (`ProceduralGenerationTest`):
 * the field is cut into tiles, every tile owns one point at an offset inside it, and
 * each pixel searches the 3x3 neighbourhood of its own tile. The wrap is what makes
 * the result tile seamlessly.
 *
 * It is the *other* Voronoi shape on purpose, and both live in this header because
 * they answer different questions:
 *
 * - the explicit-point generators above (`voronoi1D`, `voronoi2D`, `sectorVoronoi*`)
 *   take the points the caller already has and return a float field;
 * - the tile generators below return a @ref VoronoiSample per pixel - `F1`, `F2`
 *   **and** the index of the nearest point - so one traversal can feed a distance
 *   ramp, a crack mask (`F2 - F1`) and a tile map (the cell index) at once.
 *
 * Normalization is a projection here, never a side effect of the raw fill: a caller
 * that wants `F1` and `F2` normalized together can do it itself.
 */
/** @brief Metric used to measure the distance from a pixel to a tile's point. */
enum class VoronoiDistance : std::uint8_t {
	Euclidean, /**< `sqrt(dx^2 + dy^2)`; the usual Worley look. */
	Manhattan  /**< `|dx| + |dy|`; diamond-shaped cells. */
};

/** @brief Geometry of the tile grid and the shape of the output. */
struct VoronoiSettings {
	/** @brief Width of one tile in pixels; must be non-zero. */
	std::uint32_t blockSizeX = 128;
	/** @brief Height of one tile in pixels; must be non-zero. */
	std::uint32_t blockSizeY = 128;
	/** @brief Number of tiles horizontally; must be non-zero. */
	std::uint32_t blockCountX = 8;
	/** @brief Number of tiles vertically; must be non-zero. */
	std::uint32_t blockCountY = 8;
	/** @brief Rescale the distance projection into `[0, 1]` (ignored by the cell output). */
	bool normalize = true;
	/** @brief Mirror the distance projection (`1 - d`) after normalization. */
	bool inverted = false;
	/** @brief Metric used for the distances. */
	VoronoiDistance distance = VoronoiDistance::Euclidean;
};

/** @brief Width in pixels of a @ref VoronoiSettings grid. */
constexpr std::uint32_t voronoiWidthPixels(const VoronoiSettings& settings) noexcept
{
	return settings.blockCountX * settings.blockSizeX;
}

/** @brief Height in pixels of a @ref VoronoiSettings grid. */
constexpr std::uint32_t voronoiHeightPixels(const VoronoiSettings& settings) noexcept
{
	return settings.blockCountY * settings.blockSizeY;
}

/** @brief A point offset inside one tile, in `[0, tileSize)` per axis. */
struct VoronoiOffset {
	/** @brief Horizontal offset inside the tile. */
	std::int32_t x = 0;
	/** @brief Vertical offset inside the tile. */
	std::int32_t y = 0;
};

/**
 * @brief Places the point of one tile.
 *
 * The tile coordinates are given so a generator can make the field non-repeating
 * (a hash of the tile index) or keep it uniform (a constant offset).
 */
using VoronoiOffsetGenerator =
	std::function<VoronoiOffset(std::uint32_t tileX, std::uint32_t tileY, std::uint32_t tileWidth,
								std::uint32_t tileHeight)>;

/**
 * @brief Builds the default random point placement over a caller-owned engine.
 * @tparam Engine Uniform engine type.
 * @param engine Engine advanced by every offset draw.
 * @return A generator that drops one random point inside every tile.
 * @warning The generator holds a reference to @p engine, so the engine must outlive it.
 */
template <Elv::Util::UniformRandomEngine Engine>
VoronoiOffsetGenerator seededVoronoiOffsets(Engine& engine)
{
	return [&engine](std::uint32_t, std::uint32_t, std::uint32_t tileWidth,
					 std::uint32_t tileHeight) {
		const auto pick = [&engine](std::uint32_t limit) -> std::int32_t {
			if (limit == 0) return 0;
			return static_cast<std::int32_t>(
				std::uniform_int_distribution<std::uint32_t>(0, limit - 1)(engine));
		};
		return VoronoiOffset { pick(tileWidth), pick(tileHeight) };
	};
}

/** @brief Everything one pixel needs to know about its neighbourhood. */
struct VoronoiSample {
	/** @brief Distance to the nearest point in the chosen metric (F1). */
	float firstDistance = 0.0f;
	/** @brief Distance to the second nearest point (F2); `F2 - F1` draws cell borders. */
	float secondDistance = 0.0f;
	/** @brief Index of the nearest point, `tileY * blockCountX + tileX`. */
	std::uint32_t cell = 0;
};

/**
 * @brief Fills a grid with the nearest/second-nearest point records.
 * @param output Destination samples; `blockCountX * blockSizeX * blockCountY * blockSizeY`
 *        entries are written starting at index 0.
 * @param settings Tile grid, metric and normalization.
 * @param generator Point placement; an empty callable centres every point in its tile.
 * @throws std::invalid_argument When the destination span is too small.
 */
MH_EUPH_API void voronoi(std::span<VoronoiSample> output, const VoronoiSettings& settings,
						const VoronoiOffsetGenerator& generator);

/**
 * @brief Fills a grid with point records placed by a local `std::mt19937`.
 * @param output Destination samples.
 * @param settings Tile grid, metric and normalization.
 * @param seed Seed of the local `std::mt19937`.
 * @throws std::invalid_argument When the destination span is too small.
 */
MH_EUPH_API void voronoi(std::span<VoronoiSample> output, const VoronoiSettings& settings,
						std::uint32_t seed);

/**
 * @brief Fills a grid with the normalized F1 distance.
 * @param output Destination samples; one per pixel.
 * @param settings Tile grid, metric and normalization.
 * @param generator Point placement; an empty callable centres every point in its tile.
 * @throws std::invalid_argument When the destination span is too small.
 */
MH_EUPH_API void voronoiDistance(std::span<float> output, const VoronoiSettings& settings,
								const VoronoiOffsetGenerator& generator);

/**
 * @brief Fills a grid with the normalized `F2 - F1` border field.
 * @param output Destination samples; one per pixel.
 * @param settings Tile grid, metric and normalization.
 * @param generator Point placement; an empty callable centres every point in its tile.
 * @throws std::invalid_argument When the destination span is too small.
 */
MH_EUPH_API void voronoiBorder(std::span<float> output, const VoronoiSettings& settings,
							const VoronoiOffsetGenerator& generator);

/**
 * @brief Fills a grid with the index of the nearest point of every pixel.
 * @param output Destination samples; one per pixel, in `[0, blockCountX * blockCountY)`.
 * @param settings Tile grid and metric; normalization and inversion are ignored.
 * @param generator Point placement; an empty callable centres every point in its tile.
 * @throws std::invalid_argument When the destination span is too small.
 */
MH_EUPH_API void voronoiCellIndices(std::span<std::uint32_t> output,
									const VoronoiSettings& settings,
									const VoronoiOffsetGenerator& generator);

/**
 * @brief Seeded convenience overload of @ref voronoiDistance.
 * @param output Destination samples; one per pixel.
 * @param settings Tile grid, metric and normalization.
 * @param seed Seed of the local `std::mt19937`.
 * @throws std::invalid_argument When the destination span is too small.
 */
MH_EUPH_API void voronoiDistance(std::span<float> output, const VoronoiSettings& settings,
								std::uint32_t seed);

/**
 * @brief Seeded convenience overload of @ref voronoiBorder.
 * @param output Destination samples; one per pixel.
 * @param settings Tile grid, metric and normalization.
 * @param seed Seed of the local `std::mt19937`.
 * @throws std::invalid_argument When the destination span is too small.
 */
MH_EUPH_API void voronoiBorder(std::span<float> output, const VoronoiSettings& settings,
							std::uint32_t seed);

/**
 * @brief Seeded convenience overload of @ref voronoiCellIndices.
 * @param output Destination samples; one per pixel.
 * @param settings Tile grid and metric.
 * @param seed Seed of the local `std::mt19937`.
 * @throws std::invalid_argument When the destination span is too small.
 */
MH_EUPH_API void voronoiCellIndices(std::span<std::uint32_t> output,
									const VoronoiSettings& settings, std::uint32_t seed);

/**
 * @brief Fills a grid with point records placed by a named engine type.
 * @tparam Engine Seeded engine type; the non-template overload uses `std::mt19937`.
 * @param output Destination samples.
 * @param settings Tile grid, metric and normalization.
 * @param seed Seed passed to the engine's constructor.
 * @throws std::invalid_argument When the destination span is too small.
 */
template <Elv::Util::SeededRandomEngine Engine>
void voronoi(std::span<VoronoiSample> output, const VoronoiSettings& settings,
			 std::uint32_t seed)
{
	Engine engine(seed);
	voronoi(output, settings, seededVoronoiOffsets(engine));
}

/**
 * @brief Seeded convenience overload of @ref voronoiDistance, using a named engine type.
 * @tparam Engine Seeded engine type; the non-template overload uses `std::mt19937`.
 * @param output Destination samples; one per pixel.
 * @param settings Tile grid, metric and normalization.
 * @param seed Seed passed to the engine's constructor.
 * @throws std::invalid_argument When the destination span is too small.
 */
template <Elv::Util::SeededRandomEngine Engine>
void voronoiDistance(std::span<float> output, const VoronoiSettings& settings,
					 std::uint32_t seed)
{
	Engine engine(seed);
	voronoiDistance(output, settings, seededVoronoiOffsets(engine));
}

/**
 * @brief Seeded convenience overload of @ref voronoiBorder, using a named engine type.
 * @tparam Engine Seeded engine type; the non-template overload uses `std::mt19937`.
 * @param output Destination samples; one per pixel.
 * @param settings Tile grid, metric and normalization.
 * @param seed Seed passed to the engine's constructor.
 * @throws std::invalid_argument When the destination span is too small.
 */
template <Elv::Util::SeededRandomEngine Engine>
void voronoiBorder(std::span<float> output, const VoronoiSettings& settings, std::uint32_t seed)
{
	Engine engine(seed);
	voronoiBorder(output, settings, seededVoronoiOffsets(engine));
}

/**
 * @brief Seeded convenience overload of @ref voronoiCellIndices, using a named engine type.
 * @tparam Engine Seeded engine type; the non-template overload uses `std::mt19937`.
 * @param output Destination samples; one per pixel.
 * @param settings Tile grid and metric.
 * @param seed Seed passed to the engine's constructor.
 * @throws std::invalid_argument When the destination span is too small.
 */
template <Elv::Util::SeededRandomEngine Engine>
void voronoiCellIndices(std::span<std::uint32_t> output, const VoronoiSettings& settings,
						std::uint32_t seed)
{
	Engine engine(seed);
	voronoiCellIndices(output, settings, seededVoronoiOffsets(engine));
}

///@}

/// @name Sum of sines / fractional Brownian motion
///@{

/** @brief Periodic shaping function of the 1D sum-of-sines generator. */
using PeriodicFunction1D = std::function<float(float)>;

/** @brief Periodic shaping function of the 2D sum-of-sines generator. */
using PeriodicFunction2D = std::function<float(float, float)>;

/**
 * @brief Fills a span with the sum of @p periods shaped by one periodic function.
 * @param output Destination samples.
 * @param periodicity Cycles of the first period across the span.
 * @param periods Number of harmonics.
 * @param perFunc Shaping function, called with the current phase.
 * @param periodicityBias Per-harmonic frequency multiplier.
 * @param amplitudeBias Per-harmonic amplitude multiplier; the reciprocal of
 *        @p periodicityBias keeps the result bounded, as the legacy header advised.
 */
MH_EUPH_API void sumOfSines1D(std::span<float> output, float periodicity, std::uint32_t periods,
							const PeriodicFunction1D& perFunc, float periodicityBias = 2.0f,
							float amplitudeBias = 0.5f);

/**
 * @brief Fills a span with the sum of @p perFuncs harmonics, one per function.
 * @param output Destination samples.
 * @param periodicity Cycles of the first harmonic across the span.
 * @param perFuncs Shaping functions in harmonic order.
 * @param periodicityBias Per-harmonic frequency multiplier.
 * @param amplitudeBias Per-harmonic amplitude multiplier.
 */
MH_EUPH_API void sumOfSines1D(std::span<float> output, float periodicity,
							std::span<const PeriodicFunction1D> perFuncs,
							float periodicityBias = 2.0f, float amplitudeBias = 0.5f);

/**
 * @brief Fills a flat destination with the 2D sum of @p periods of one function.
 * @param output Destination samples; `outWidth * outHeight` entries are written.
 * @param outWidth Destination width in samples.
 * @param outHeight Destination height in samples.
 * @param periodicity Cycles of the first harmonic across each axis.
 * @param periods Number of harmonics.
 * @param perFunc Shaping function, called with the current `(x, y)` phase.
 * @param periodicityBias Per-harmonic frequency multiplier.
 * @param amplitudeBias Per-harmonic amplitude multiplier.
 */
MH_EUPH_API void sumOfSines2D(std::span<float> output, std::uint32_t outWidth,
							std::uint32_t outHeight, float periodicity, std::uint32_t periods,
							const PeriodicFunction2D& perFunc, float periodicityBias = 2.0f,
							float amplitudeBias = 0.5f);

/**
 * @brief Fills a flat destination with one harmonic per shaping function.
 * @param output Destination samples; `outWidth * outHeight` entries are written.
 * @param outWidth Destination width in samples.
 * @param outHeight Destination height in samples.
 * @param periodicity Cycles of the first harmonic across each axis.
 * @param perFuncs Shaping functions in harmonic order.
 * @param periodicityBias Per-harmonic frequency multiplier.
 * @param amplitudeBias Per-harmonic amplitude multiplier.
 */
MH_EUPH_API void sumOfSines2D(std::span<float> output, std::uint32_t outWidth,
							std::uint32_t outHeight, float periodicity,
							std::span<const PeriodicFunction2D> perFuncs,
							float periodicityBias = 2.0f, float amplitudeBias = 0.5f);

///@}


} // namespace Noise
} // namespace Util
} // namespace Euph

#endif // EUPHNOISE_HPP
