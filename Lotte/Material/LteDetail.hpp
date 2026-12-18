#ifndef LTEDETAIL_HPP
#define LTEDETAIL_HPP
/**
 * @file LteDetail.hpp
 * @brief Detail-texture CPU reference: the tiling multiplier over the base albedo.
 *
 * A detail texture is a high-frequency, seamlessly tiling multiplier laid over the base colour
 * so a large wall does not look flat up close. The two formulas are here so the CPU reference
 * and the forward shader (`Lotte/Shaders/lambert.frag.hlsl`) state the same arithmetic:
 *
 * - `detailUv` tiles the base UV coordinates by `DetailSettings::scale`;
 * - `blendDetail` multiplies the albedo by `mix(1, detail, strength)` - white is the identity,
 *   so an unbound slot (the pass binds a 1x1 white fallback) changes nothing, and a strength of
 *   zero disables the layer.
 *
 * The sample is a linear multiplier: the detail texture is not sRGB-decoded, because it is a
 * ratio map rather than a colour map. The material slot is `TextureSlot::Detail` and the
 * forward pass binds it at sampled-texture slot 30 (`materialSampler`, `uvFor(19) * scale`).
 */
#include <Lotte/LotteLib.hpp>
#include <glm/glm.hpp>
#include <algorithm>

namespace Lotte {
namespace Material {

/** @brief Detail layer strength and tiling multiplier. */
struct DetailSettings {
	/** @brief Blend strength in `[0, 1]`; `0` disables the layer, `1` is the full sample. */
	float strength = 0.5f;
	/** @brief Tiling multiplier applied to the base UVs; must be positive. */
	float scale = 8.0f;
};

/**
 * @brief The detail-texture coordinates for a base UV.
 * @param baseUv Base-colour UV coordinates, already passed through the slot's UV transform.
 * @param settings Tiling multiplier.
 * @return `baseUv * settings.scale`; the forward shader computes the same product.
 */
[[nodiscard]] inline glm::fvec2 detailUv(const glm::fvec2& baseUv,
		const DetailSettings& settings) noexcept
{
	return baseUv * settings.scale;
}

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
