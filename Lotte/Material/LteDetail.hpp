#ifndef LTEDETAIL_HPP
#define LTEDETAIL_HPP
/**
 * @file LteDetail.hpp
 * @brief Detail-texture blend helper (the bounded non-checklist texture layer).
 */
#include <Lotte/LotteLib.hpp>
#include <glm/glm.hpp>
#include <algorithm>

namespace Lotte {
namespace Material {

/** @brief Detail layer strength and tiling multiplier. */
struct DetailSettings {
	float strength = 0.5f;
	float scale = 8.0f;
};

/**
 * @brief Multiplies a base colour by a neutral-preserving detail sample.
 * @param base Base surface albedo.
 * @param detail Detail sample (white is identity).
 * @param settings Blend strength, clamped to `[0, 1]`.
 * @return `base * mix(1, detail, strength)`; a white detail sample leaves the base unchanged.
 */
[[nodiscard]] inline glm::fvec3 blendDetail(const glm::fvec3& base, const glm::fvec3& detail,
		const DetailSettings& settings) noexcept
{
	const float strength = std::clamp(settings.strength, 0.0f, 1.0f);
	return base * glm::mix(glm::fvec3(1.0f), glm::max(detail, glm::fvec3(0.0f)), strength);
}

} // namespace Material
} // namespace Lotte

#endif // LTEDETAIL_HPP
