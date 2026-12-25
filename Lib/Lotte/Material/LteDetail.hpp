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
 * forward pass binds it at sampled-texture slot 30 (`detailSampler`, `uvFor(19) * scale`).
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Material/LteShading.hpp>
#include <glm/glm.hpp>
#include <algorithm>
#include <string_view>

namespace Lotte {
namespace Material {

/** @brief Cost/quality policy for the detail layer; independent of strength. */
enum class DetailQuality : std::uint8_t { Off = 0, Cheap = 1, Full = 2 };

/// @brief Stable name (`"off"`, `"cheap"`, `"full"`).
[[nodiscard]] inline constexpr std::string_view detailQualityName(DetailQuality quality) noexcept
{
	switch (quality) {
	case DetailQuality::Off: return "off";
	case DetailQuality::Cheap: return "cheap";
	case DetailQuality::Full: return "full";
	}
	return "full";
}

/// @brief Parses `off`, `cheap` or `full`; false when unknown.
[[nodiscard]] inline bool parseDetailQuality(std::string_view name, DetailQuality& quality) noexcept
{
	if (name == "off") { quality = DetailQuality::Off; return true; }
	if (name == "cheap") { quality = DetailQuality::Cheap; return true; }
	if (name == "full") { quality = DetailQuality::Full; return true; }
	return false;
}

/** @brief Detail layer strength, tiling multiplier and quality policy. */
struct DetailSettings {
	/** @brief Blend strength in `[0, 1]`; `0` disables the layer, `1` is the full sample. */
	float strength = 0.5f;
	/** @brief Tiling multiplier applied to the base UVs; must be positive. */
	float scale = 8.0f;
	/** @brief Quality policy; @ref DetailQuality::Off disables sampling even when strength is nonzero. */
	DetailQuality quality = DetailQuality::Full;
	/** @brief How far the detail normal map tilts the shading normal, `[0, 1]`; `0` is no detail
	 *         normal (the texture is @ref TextureSlot::DetailNormal). */
	float normalStrength = 0.0f;
	/** @brief How the detail normal combines with the base normal (§5.1, @ref blendDetailNormal). */
	DetailNormalBlend normalBlend = DetailNormalBlend::Reoriented;
};

/// @brief True when the layer is sampled: quality is not Off and strength is above zero.
[[nodiscard]] inline bool detailEnabled(const DetailSettings& settings) noexcept
{
	return settings.quality != DetailQuality::Off && settings.strength > 0.0f;
}

/// @brief True when the detail normal map is read: quality is not Off and
///        @ref DetailSettings::normalStrength is
///        above zero (the forward shader's gate).
[[nodiscard]] inline bool detailNormalEnabled(const DetailSettings& settings) noexcept
{
	return settings.quality != DetailQuality::Off && settings.normalStrength > 0.0f;
}

/// @brief Strength after the quality switch (zero when Off).
[[nodiscard]] inline float detailEffectiveStrength(const DetailSettings& settings) noexcept
{
	return detailEnabled(settings) ? std::clamp(settings.strength, 0.0f, 1.0f) : 0.0f;
}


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
	const float strength = detailEffectiveStrength(settings);
	return base * glm::mix(glm::fvec3(1.0f), glm::max(detail, glm::fvec3(0.0f)), strength);
}

/** @brief Macro-variation layer: low-frequency multiplier over the base colour. */
struct MacroSettings {
	float strength = 0.0f; ///< Blend strength in `[0, 1]`; `0` disables the layer.
	float scale = 1.0f;   ///< Tiling multiplier applied to the base UVs.
};

/// @brief Macro-texture coordinates: `baseUv * settings.scale`.
[[nodiscard]] inline glm::fvec2 macroUv(const glm::fvec2& baseUv,
		const MacroSettings& settings) noexcept
{
	return baseUv * settings.scale;
}

/// @brief Multiplies @p base by `mix(1, macroSample, strength)`; white is the identity.
[[nodiscard]] inline glm::fvec3 blendMacro(const glm::fvec3& base, const glm::fvec3& macroSample,
		const MacroSettings& settings) noexcept
{
	const float strength = std::clamp(settings.strength, 0.0f, 1.0f);
	return base * glm::mix(glm::fvec3(1.0f), glm::max(macroSample, glm::fvec3(0.0f)), strength);
}

} // namespace Material
} // namespace Lotte

#endif // LTEDETAIL_HPP
