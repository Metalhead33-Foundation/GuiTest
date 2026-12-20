#ifndef ELVMATHUTIL_HPP
#define ELVMATHUTIL_HPP
/**
 * @file ElvMathUtil.hpp
 * @brief Declares the ElvMathUtil API in the Elvavena/Util module.
 *
 * This header is part of the public declaration surface for Elvavena/Util.
 * It exposes types, functions, constants, and helpers used by clients
 * and backend implementations that include this module.
 */
#include <cstdint>
#include <cmath>
#include <type_traits>
#include <Elvavena/Util/Math/ElvNormDenorm.hpp>
namespace Elv {
namespace Util {

/**
 * @brief Calculates the ceiling of the division of two integers.
 *
 * This function performs integer division and returns the smallest integer that is greater than or equal to the result.
 *
 * @tparam T The type of the integers to divide. Must be an integral type (e.g., int, long, size_t, etc.).
 *
 * @param a The dividend.
 * @param b The divisor. Must be non-zero.
 *
 * @return The ceiling of the division of `a` by `b`.
 *
 * @throws None (constexpr function, evaluated at compile-time if possible)
 *
 * @example
 *   @code
 *	 int result1 = div_ceil(10, 2);  // result1 == 5
 *	 int result2 = div_ceil(11, 2);  // result2 == 6
 *	 int result3 = div_ceil(10, 5);  // result3 == 2
 *   @endcode
 *
 * @note This function uses SFINAE (Substitution Failure Is Not An Error) to ensure `T` is an integral type.
 *	   If `T` is not an integral type, the function will not be available for overload resolution.
 */
template<typename T>
constexpr
typename std::enable_if<std::is_integral<T>::value, T>::type
div_ceil(T a, T b) {
	/**
	 * If the remainder of `a` divided by `b` is 0, the division is exact, so return the quotient.
	 * Otherwise, return the quotient plus one to round up to the nearest whole number.
	 */
	return (a % b == 0)? (a / b) : (a / b) + 1;
}

/**
 * @brief Clamps a floating-point value into `[0, 1]`.
 * @param value Value to clamp.
 * @return 0 below zero, 1 above one, and @p value in between.
 *
 * Three modules had written this same four-line helper (`Lotte/Gui/Controls/LteSlider.cpp`,
 * `Lotte/Procedural/LteGuiMaterials.cpp`, `Lotte/Procedural/LteSurfaceCanvas.cpp`) before
 * it moved here; a colour, a coverage or a shading term is meaningless outside the unit
 * range, so the clamp belongs next to the quantisation helpers rather than in each caller.
 */
inline constexpr float clamp01(float value) noexcept {
	return value < 0.0f ? 0.0f : (value > 1.0f ? 1.0f : value);
}

/**
 * @brief Quantizes a `[0, 1]` value to an 8-bit unorm channel.
 * @param value Value to quantize; clamped into `[0, 1]` first.
 * @return `round(clamp01(value) * 255)` as an unsigned byte.
 *
 * A forwarder, not an encoder: `Elv::Util::fdenormalize<std::uint8_t>(..., Rounding::Nearest)`
 * is the implementation, so the 255, the clamp and the rounding live in
 * `ElvNormDenorm.hpp` where every other `[0, 1] ⇄ value` conversion lives.
 *
 * The rounding is the reason this spelling exists at all: `static_cast<uint8_t>(value * 255)`
 * truncates, which turns 1.0 into 255 (fine) but 0.5 into 127 (half a step dark) and accumulates
 * a visible bias when a whole image is packed through it. The *dithered* pixel path does want
 * truncation - `OrderedDither` puts its threshold in the fractional part - which is exactly why
 * the rounding is a policy on `fdenormalize` rather than a hard-coded `+ 0.5f` here.
 */
inline std::uint8_t toUnorm8(float value) noexcept {
	return fdenormalize<std::uint8_t>(clamp01(value), Rounding::Nearest);
}

/**
 * @brief Dequantizes an 8-bit unorm channel to `[0, 1]`.
 * @param value Byte to decode.
 * @return `value / 255`.
 *
 * This is `fnormalize(std::uint8_t)` spelled for a channel, and it is implemented with that
 * function's own reciprocal (`_fnorm_fdenorm<std::uint8_t>::recMaxF`), so the `255` exists once
 * in the tree. It stays `constexpr` because a channel constant built from a literal is common;
 * `fnormalize` itself cannot be, since it is generic over a template that also handles `half`.
 */
inline constexpr float fromUnorm8(std::uint8_t value) noexcept {
	return static_cast<float>(value) * _fnorm_fdenorm<std::uint8_t>::recMaxF;
}

/**
 * @brief Hermite smoothstep between two edges.
 * @param edge0 Lower edge; equal to @p edge1 gives a hard step there instead of a NaN.
 * @param edge1 Upper edge.
 * @param value Value to ease.
 * @return 0 below @p edge0, 1 above @p edge1, and a smooth ramp in between.
 *
 * This is the shared easing of the procedural recipes: `Euph::Util::Noise::smoothStep`
 * forwards to it, so a material cannot drift from a shader or from another material.
 * A degenerate range (both edges equal) is a step at that edge rather than a division by
 * zero, because a NaN that reaches an albedo turns the whole quad black on some drivers.
 */
inline constexpr float smoothStep(float edge0, float edge1, float value) noexcept {
	const float span = edge1 - edge0;
	if (span == 0.0f) return value < edge0 ? 0.0f : 1.0f;
	float t = (value - edge0) / span;
	t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
	return t * t * (3.0f - 2.0f * t);
}

/**
 * @brief Exponential approach of @p current towards @p target with a time constant.
 * @param current Value to move from (the previous frame's state).
 * @param target Value to converge to (the new measurement).
 * @param dt Elapsed time in seconds; zero or negative leaves @p current untouched.
 * @param timeConstant Time to cover ~63% of the remaining gap, in seconds; clamped to a small
 *        positive value so a zero or negative constant does not divide by zero.
 * @return `current + (target - current) * (1 - exp(-dt / timeConstant))`.
 *
 * The frame-rate independent smoother: a fixed per-frame weight is wrong at another refresh
 * rate, while this is the exact solution of `dx/dt = (target - x) / tau`. `Gfx::adaptExposure`
 * (`GFX/LteAutoExposure.hpp`) is its exposure-specific caller; the shader transcribes the same
 * arithmetic for the GPU half.
 */
inline float exponentialSmooth(float current, float target, float dt, float timeConstant) noexcept {
	if (!(dt > 0.0f)) return current;
	const float tau = timeConstant > 1e-4f ? timeConstant : 1e-4f;
	const float blend = 1.0f - std::exp(-dt / tau);
	return current + (target - current) * blend;
}

}
}
#endif // ELVMATHUTIL_HPP
