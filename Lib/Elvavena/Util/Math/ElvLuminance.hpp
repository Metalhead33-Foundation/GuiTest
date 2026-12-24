#ifndef ELVLUMINANCE_HPP
#define ELVLUMINANCE_HPP
/**
 * @file ElvLuminance.hpp
 * @brief Rec. 709 luminance: the one luma dot product the tree's CPU references share.
 *
 * @section elv_luminance_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | linear RGB to luma | this header, the single owner | a dot product in every caller |
 * | the colour type | `glm::fvec3` | a hand-written vector type |
 *
 * Six Lotte call sites (`LteColorGrading`, `LtePostChain`, `LteBokehDof`, `LteThemeContrast`,
 * `LteIconRenderer`, `LteIconGpuRenderer`) each carried the same three coefficients; the shaders
 * transcribe the same values through `Lotte/Shaders/luminance.hlsl`.
 */
#include <glm/glm.hpp>

namespace Elv {
namespace Util {

/**
 * @brief Rec. 709 luma of a linear RGB triple: `0.2126 r + 0.7152 g + 0.0722 b`.
 * @param r Linear red.
 * @param g Linear green.
 * @param b Linear blue.
 * @return The luminance, positive for any component above zero; `0` for black.
 */
inline constexpr float rec709Luminance(float r, float g, float b) noexcept
{
	return 0.2126f * r + 0.7152f * g + 0.0722f * b;
}

/**
 * @brief Rec. 709 luma of a linear RGB colour.
 * @param colour Linear radiance; the input is not clamped, so HDR values stay meaningful.
 * @return @ref rec709Luminance of the three components.
 */
inline constexpr float rec709Luminance(const glm::fvec3& colour) noexcept
{
	return rec709Luminance(colour.r, colour.g, colour.b);
}

} // namespace Util
} // namespace Elv

#endif // ELVLUMINANCE_HPP
