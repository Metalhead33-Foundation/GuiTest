#ifndef ELVFFT_HPP
#define ELVFFT_HPP
/**
 * @file ElvFft.hpp
 * @brief In-place radix-2 Cooley-Tukey fast Fourier transform over `glm::fvec2` samples.
 *
 * The transform is the classic iterative decimation-in-time radix-2 kernel: bit-reversal
 * permutation, then `log2(N)` butterfly stages with the twiddle `e^{±i 2π k / N}`. It is
 * **unnormalised in both directions** - the forward transform is
 * `X[k] = Σ_n x[n] e^{-i 2π k n / N}` and the inverse is `x[k] = Σ_n X[n] e^{+i 2π k n / N}` -
 * so a forward followed by an inverse returns `N · x` (1D) or `N² · x` (2D). That is the
 * convention every spectral consumer in the tree already uses: an *inverse* of a spectrum
 * (`GFX/LteOcean.hpp`) carries the discrete-sum scale, while the *forward* reference
 * (`Gfx::forwardDft`) divides by `N²` itself.
 *
 * The samples are `glm::fvec2` pairs `(real, imaginary)`; the tree's shader twins
 * (`ocean_fft.comp.hlsl`) store complex numbers the same way, so a CPU reference and a GPU pass
 * compare field-for-field without a conversion layer.
 *
 * @section elv_fft_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | complex sample storage | `glm::fvec2` `(real, imaginary)` | a complex-number class |
 * | the power-of-two test | `isPowerOfTwo` (this header, the one owner) | `(n & (n-1)) == 0` in each caller |
 * | the transform itself | `fft1D` / `fft2D` (this header) | a direct DFT, a Bluestein/Rader path |
 *
 * The transform is deliberately **not** the vendored `audiofft` in `Euphemy/Media/Audio`: that one
 * is a link-time library over `double` PCM frames with its own allocation and no `glm::fvec2`
 * view, and audio must not depend on the renderer's vector type. This header is the
 * dependency-free half both could sit on if the audio path is ever revisited.
 */
#include <Elvavena/Util/Core/ElvUtilGlobals.hpp>
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>

namespace Elv {
namespace Util {

/** @brief Transform direction; the exponent's sign. */
enum class FftDirection : std::uint8_t {
	/// @brief `Σ x[n] e^{-i 2π k n / N}` (the analysis transform).
	Forward,
	/// @brief `Σ x[n] e^{+i 2π k n / N}` (the synthesis transform), unnormalised.
	Inverse,
};

/**
 * @brief True when @p value is a non-zero power of two.
 * @param value Candidate transform length.
 * @return @c true for 1, 2, 4, 8, ...; @c false for zero and non-powers.
 */
[[nodiscard]] constexpr bool isPowerOfTwo(std::size_t value) noexcept
{
	return value != 0 && (value & (value - 1)) == 0;
}

namespace detail {

/**
 * @brief One radix-2 pass over @p count samples spaced @p stride elements apart.
 * @param data Base of the range; `(count - 1) * stride` must stay inside it.
 * @param count Power-of-two sample count.
 * @param stride Element stride between consecutive samples (1 for a row, the row width for a
	 *        column).
 * @param direction Exponent sign.
 */
inline void fftRadix2(glm::fvec2* data, std::size_t count, std::size_t stride,
	FftDirection direction) noexcept
{
	// Bit-reversal permutation.
	for (std::size_t i = 1, j = 0; i < count; ++i) {
		std::size_t bit = count >> 1;
		for (; (j & bit) != 0; bit >>= 1) {
			j ^= bit;
		}
		j ^= bit;
		if (i < j) {
			std::swap(data[i * stride], data[j * stride]);
		}
	}
	const double sign = direction == FftDirection::Inverse ? 1.0 : -1.0;
	constexpr double kTwoPi = 6.28318530717958647692;
	for (std::size_t length = 2; length <= count; length <<= 1) {
		const std::size_t half = length >> 1;
		const double angle = sign * kTwoPi / double(length);
		for (std::size_t start = 0; start < count; start += length) {
			for (std::size_t k = 0; k < half; ++k) {
				// Computed per k rather than stepped: no twiddle drift, and this is a reference.
				const double phase = angle * double(k);
				const glm::fvec2 twiddle(static_cast<float>(std::cos(phase)),
					static_cast<float>(std::sin(phase)));
				const glm::fvec2 even = data[(start + k) * stride];
				const glm::fvec2 odd = data[(start + k + half) * stride];
				const glm::fvec2 rotated(odd.x * twiddle.x - odd.y * twiddle.y,
					odd.x * twiddle.y + odd.y * twiddle.x);
				data[(start + k) * stride] = even + rotated;
				data[(start + k + half) * stride] = even - rotated;
			}
		}
	}
}

} // namespace detail

/**
 * @brief In-place 1D radix-2 FFT of @p data.
 * @param data Samples `(real, imaginary)`; its size must be a power of two.
 * @param direction Exponent sign.
 * @return @c true when the transform ran; @c false (and @p data untouched) when the size is not
 *         a non-zero power of two.
 */
[[nodiscard]] inline bool fft1D(std::span<glm::fvec2> data,
	FftDirection direction = FftDirection::Forward) noexcept
{
	if (!isPowerOfTwo(data.size())) {
		return false;
	}
	detail::fftRadix2(data.data(), data.size(), 1, direction);
	return true;
}

/**
 * @brief In-place 2D radix-2 FFT of a row-major `size x size` grid.
 * @param data Row-major samples, `x` fastest; at least `size * size` entries.
 * @param size Side length; must be a non-zero power of two.
 * @param direction Exponent sign.
 * @return @c true when the transform ran; @c false (and @p data untouched) when @p size is not a
 *         non-zero power of two or @p data is too small.
 *
 * Rows are transformed first, then columns - the separable order that makes the 2D transform
 * `2N` 1D transforms over the grid with no scratch buffer. The result is
 * `Σ_{x,y} a[x,y] e^{±i 2π (u x + v y) / N}` (still unnormalised).
 */
[[nodiscard]] inline bool fft2D(std::span<glm::fvec2> data, std::uint32_t size,
	FftDirection direction = FftDirection::Forward) noexcept
{
	if (!isPowerOfTwo(size) || data.size() < std::size_t(size) * size) {
		return false;
	}
	const std::size_t n = size;
	for (std::size_t row = 0; row < n; ++row) {
		detail::fftRadix2(data.data() + row * n, n, 1, direction);
	}
	for (std::size_t column = 0; column < n; ++column) {
		detail::fftRadix2(data.data() + column, n, n, direction);
	}
	return true;
}

} // namespace Util
} // namespace Elv

#endif // ELVFFT_HPP
