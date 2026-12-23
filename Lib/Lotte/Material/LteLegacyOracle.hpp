#ifndef LTELEGACYORACLE_HPP
#define LTELEGACYORACLE_HPP
/**
 * @file LteLegacyOracle.hpp
 * @brief CPU test oracle for legacy fixed-function feature math (fog, vertex light, detail, lightmap).
 *
 * Not a shipping rasterizer: `legacyFogFactor`/`legacyVertexLight` are closed-form references and
 * `rasterizeLegacyTriangle` samples a single triangle at pixel centres with perspective-correct
 * interpolation, nearest texel fetch, lightmap multiply, `blendDetail` and the fog formula, so a
 * test can pin the legacy math without a GPU.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Material/LteDetail.hpp>
#include <glm/glm.hpp>
#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace Lotte {
namespace Material {

/** @brief Linear fog parameters: colour, start and end distances and density scale. */
struct LegacyFog {
	glm::vec3 colour { 0.5f, 0.5f, 0.5f }; ///< Fog colour.
	float start = 0.0f;                     ///< Distance where fog begins.
	float end = 100.0f;                     ///< Distance where fog is total.
	float density = 1.0f;                   ///< Multiplier in `[0, 1]`.
};

/// @brief `clamp((distance - start) / (end - start), 0, 1) * clamp(density, 0, 1)`.
[[nodiscard]] MH_LOTTE_API float legacyFogFactor(float distance,
const LegacyFog& fog) noexcept;
/// @brief `mix(base, fog.colour, legacyFogFactor(distance, fog))`.
[[nodiscard]] MH_LOTTE_API glm::vec3 legacyFogColour(const glm::vec3& base, float distance,
		const LegacyFog& fog) noexcept;

/** @brief One directional light for @ref legacyVertexLight. */
struct LegacyLight {
	glm::vec3 direction { 0.0f, -1.0f, 0.0f }; ///< Direction the light travels.
	glm::vec3 colour { 1.0f };                 ///< Linear light colour.
	float intensity = 1.0f;                    ///< Scale on @ref colour.
};

/// @brief `baseColour * (ambient + sum(colour * intensity * max(dot(n, -dir), 0)))`.
[[nodiscard]] MH_LOTTE_API glm::vec3 legacyVertexLight(const glm::vec3& baseColour,
		const glm::vec3& normal, std::span<const LegacyLight> lights,
		const glm::vec3& ambient) noexcept;

/** @brief One triangle vertex for @ref rasterizeLegacyTriangle. */
struct OracleVertex {
	glm::fvec2 position { 0.0f };  ///< Window-space position (y down).
	float clipW = 1.0f;            ///< Clip-space w for perspective correction.
	float cameraDistance = 0.0f;   ///< World-space distance for fog.
	glm::fvec2 uv { 0.0f };        ///< Base/detail UV.
	glm::fvec2 lightmapUv { 0.0f }; ///< Lightmap UV.
	glm::vec3 colour { 1.0f };     ///< Vertex colour.
};

/** @brief Nearest-sampled RGB texture view; texels are row-major, top-left origin. */
struct OracleTexture {
	std::uint32_t width = 0;
	std::uint32_t height = 0;
	std::span<const glm::vec3> texels;
};

/** @brief Settings for @ref rasterizeLegacyTriangle. */
struct OracleSettings {
	DetailSettings detail;          ///< Detail strength and tiling.
	LegacyFog fog;                  ///< Fog parameters.
	glm::vec3 clearColour { 0.0f }; ///< Background colour outside the triangle.
	bool sampleDetail = true;       ///< Blend a detail sample.
	bool sampleLightmap = false;    ///< Multiply by a lightmap sample.
};

/// @brief Nearest fetch with wrapping; transparent black for a missing texture.
[[nodiscard]] MH_LOTTE_API glm::vec3 sampleOracleTexture(const OracleTexture& texture,
		const glm::fvec2& uv) noexcept;

/**
 * @brief Rasterizes one triangle into a `width x height` RGB image at pixel centres.
 * @return Row-major pixels (top-left origin); pixels outside the triangle hold @ref
 *         OracleSettings::clearColour and edge pixels use a consistent top-left fill rule.
 */
[[nodiscard]] MH_LOTTE_API std::vector<glm::vec3> rasterizeLegacyTriangle(
const std::array<OracleVertex, 3>& vertices, std::uint32_t width, std::uint32_t height,
		const OracleTexture& base, const OracleTexture& detail, const OracleTexture& lightmap,
		const OracleSettings& settings);

} // namespace Material
} // namespace Lotte
#endif // LTELEGACYORACLE_HPP
