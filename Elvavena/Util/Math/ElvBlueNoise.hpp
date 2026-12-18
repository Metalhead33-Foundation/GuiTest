#ifndef ELVBLUENOISE_HPP
#define ELVBLUENOISE_HPP
/**
 * @file ElvBlueNoise.hpp
 * @brief Deterministic spatial blue-noise dithering alongside `ElvDither.hpp`'s ordered table.
 *
 * The threshold is the interleaved-gradient pattern: a cheap, spatially distributed `[0, 1)`
 * value whose low-byte offset has no visible grid period. The shader in
 * `Lotte/Shaders/grading.frag.hlsl` transcribes the same constants so the CPU reference and the
 * composite stay one arithmetic.
 */
#include <algorithm>
#include <cmath>
#include <glm/glm.hpp>

namespace Elv {
namespace Util {

/** @brief Blue-noise-style threshold and dither helpers. */
struct BlueNoiseDither {
	/**
	 * @brief The deterministic threshold at a pixel.
	 * @param coords Pixel coordinate; negative coordinates are valid.
	 * @return A value in `[0, 1)`.
	 */
	[[nodiscard]] static float threshold(const glm::ivec2& coords) noexcept
	{
		const float x = static_cast<float>(coords.x);
		const float y = static_cast<float>(coords.y);
		const float inner = 0.06711056f * x + 0.00583715f * y;
		const float wrapped = inner - std::floor(inner);
		const float value = 52.9829189f * wrapped;
		return value - std::floor(value);
	}

	/** @brief Eight-bit spacing of the zero-mean dither offset. */
	static constexpr float step = 1.0f / 255.0f;

	/// @brief Dithers one channel with a zero-mean threshold offset.
	[[nodiscard]] static float ditherUp(float value, const glm::ivec2& coords) noexcept
	{
		return std::clamp(value + (threshold(coords) - 0.5f) * step, 0.0f, 1.0f);
	}

	/// @brief Dithers three channels with the same pixel threshold.
	[[nodiscard]] static glm::fvec3 ditherUp(const glm::fvec3& value,
			const glm::ivec2& coords) noexcept
	{
		const float offset = (threshold(coords) - 0.5f) * step;
		return glm::clamp(value + glm::fvec3(offset), glm::fvec3(0.0f), glm::fvec3(1.0f));
	}
};

} // namespace Util
} // namespace Elv

#endif // ELVBLUENOISE_HPP
