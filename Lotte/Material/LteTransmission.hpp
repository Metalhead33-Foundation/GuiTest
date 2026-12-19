#ifndef LTETRANSMISSION_HPP
#define LTETRANSMISSION_HPP
/**
 * @file LteTransmission.hpp
 * @brief The bounded screen-space transmission/refraction reference.
 *
 * Transmission, volume and dispersion are core material surface features. Their GPU half is a
 * bounded screen-space march over the opaque scene colour/depth buffers; this header is the CPU
 * contract the shader transcribes. Hardware ray tracing is forbidden (RENDERING_ROADMAP.md §8):
 * the march has a fixed step bound, samples only the resolved screen-space buffers and falls back
 * to the unrefracted colour on a miss.
 */
#include <Lotte/LotteLib.hpp>
#include <Elvavena/Util/Math/ElvMathUtil.hpp>
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <span>

namespace Lotte {
namespace Material {

/** @brief Bounds and tolerances of the screen-space refraction march. */
struct RefractionSettings {
	std::uint32_t maxSteps = 24;  ///< Hard bound on screen-space samples per ray.
	float stepLength = 0.05f;     ///< World-space distance between samples.
	float hitTolerance = 0.01f;   ///< Depth margin that separates a background hit from the entry surface.
	float thicknessScale = 1.0f;  ///< Multiplier on the material's thickness texture/factor.
};

/** @brief The result of one screen-space refraction march. */
struct RefractionResult {
	glm::vec3 colour { 0.0f, 0.0f, 0.0f }; ///< Sampled scene colour, or the unrefracted fallback.
	bool hit = false;                      ///< True when the march found geometry behind the entry surface.
	glm::vec2 uv { 0.0f, 0.0f };           ///< Final (clamped) screen coordinate.
	float travelled = 0.0f;                ///< Fraction of the requested screen offset travelled.
};

/**
 * @brief Refracts an incident ray entering a medium.
 * @param incident Normalized direction from the camera into the surface.
 * @param outwardNormal Surface normal pointing toward the incident side.
 * @param ior Index of refraction of the medium (`>= 1`).
 * @return The refracted direction, or the reflected direction for total internal reflection.
 */
[[nodiscard]] inline glm::vec3 refractionDirection(const glm::vec3& incident,
												   const glm::vec3& outwardNormal,
												   float ior) noexcept
{
	const float safeIor = std::max(ior, 1.0f);
	const float eta = 1.0f / safeIor;
	const glm::vec3 result = glm::refract(incident, outwardNormal, eta);
	if (glm::dot(result, result) < 1e-8f)
		return glm::reflect(incident, outwardNormal);
	return result;
}

/**
 * @brief A CPU screen-space colour/depth frame for the refraction reference.
 *
 * `depths` and `colours` are row-major, row 0 at the top, matching the render target and
 * `DepthNormalSource` conventions. Coordinates outside are clamped.
 */
struct RefractionFrame {
	std::span<const float> depths;       ///< Normalized `[0, 1]` scene depth.
	std::span<const glm::vec3> colours;  ///< Linear scene colour.
	std::uint32_t width = 0;             ///< Frame width in pixels.
	std::uint32_t height = 0;            ///< Frame height in pixels.

	[[nodiscard]] float depthAt(const glm::vec2& uv) const noexcept
	{
		if (width == 0 || height == 0 || depths.empty())
			return 1.0f;
		const std::uint32_t x = std::min<std::uint32_t>(
			static_cast<std::uint32_t>(std::clamp(uv.x, 0.0f, 1.0f) * float(width)),
			width - 1);
		const std::uint32_t y = std::min<std::uint32_t>(
			static_cast<std::uint32_t>(std::clamp(uv.y, 0.0f, 1.0f) * float(height)),
			height - 1);
		const std::size_t index = std::size_t(y) * width + x;
		return index < depths.size() ? depths[index] : 1.0f;
	}

	[[nodiscard]] glm::vec3 colourAt(const glm::vec2& uv) const noexcept
	{
		if (width == 0 || height == 0 || colours.empty())
			return glm::vec3(0.0f);
		const std::uint32_t x = std::min<std::uint32_t>(
			static_cast<std::uint32_t>(std::clamp(uv.x, 0.0f, 1.0f) * float(width)),
			width - 1);
		const std::uint32_t y = std::min<std::uint32_t>(
			static_cast<std::uint32_t>(std::clamp(uv.y, 0.0f, 1.0f) * float(height)),
			height - 1);
		const std::size_t index = std::size_t(y) * width + x;
		return index < colours.size() ? colours[index] : glm::vec3(0.0f);
	}
};

/**
 * @brief Bounded screen-space march for one refracted ray.
 * @param frame Scene colour and depth.
 * @param entryUv Screen coordinate of the transmitting fragment.
 * @param entryDepth Depth at the transmitting fragment.
 * @param screenDirection Refraction displacement per unit thickness, in UV space.
 * @param thickness Material thickness in world units (scaled internally by `thicknessScale`).
 * @param settings Step bound and hit tolerance.
 * @return The sampled colour; on a miss the unrefracted entry colour is returned.
 */
[[nodiscard]] inline RefractionResult marchScreenSpaceRefraction(
	const RefractionFrame& frame, const glm::vec2& entryUv, float entryDepth,
	const glm::vec2& screenDirection, float thickness,
	const RefractionSettings& settings = {}) noexcept
{
	RefractionResult result;
	result.uv = glm::clamp(entryUv, glm::vec2(0.0f), glm::vec2(1.0f));
	const std::uint32_t steps = std::max<std::uint32_t>(settings.maxSteps, 1u);
	const float travel = std::max(thickness, 0.0f) * std::max(settings.thicknessScale, 0.0f);
	const float stepLength = std::max(settings.stepLength, 1e-4f);
	if (!(travel > 0.0f)) {
		result.colour = frame.colourAt(result.uv);
		return result;
	}
	for (std::uint32_t step = 1; step <= steps; ++step) {
		const float distance = std::min(stepLength * float(step), travel);
		if (step > 1 && stepLength * float(step - 1) >= travel)
			break;
		const glm::vec2 uv = entryUv + screenDirection * distance;
		if (uv.x < 0.0f || uv.x > 1.0f || uv.y < 0.0f || uv.y > 1.0f)
			break;
		const float depth = frame.depthAt(uv);
		if (depth >= 0.999999f
			|| depth > entryDepth + std::max(settings.hitTolerance, 0.0f)) {
			result.hit = true;
			result.uv = uv;
			result.travelled = distance / travel;
			result.colour = frame.colourAt(uv);
			// The first background the ray reaches is what is seen through the surface. Keeping
			// the furthest accepted sample instead let a `thickness` that is large against the
			// screen (KHR_materials_volume is in scene units: ABeautifulGame's orb declares
			// 0.22 around a 0.022-wide ball) carry the sample to the far side of the frame, which
			// is what turned a glass ball's refraction into an upside-down copy of the picture.
			break;
		}
	}
	if (!result.hit)
		result.colour = frame.colourAt(result.uv);
	return result;
}

/**
 * @brief Composes reflected surface radiance with the screen-space transmitted radiance.
 * @param reflected Scene colour already written by the forward pass (reflection + diffuse).
 * @param refracted Colour sampled through the refraction march.
 * @param transmission Transmission factor in `[0, 1]`.
 * @param volumeTransmittance Beer-Lambert tint for the path.
 * @return `reflected + transmission * refracted * volumeTransmittance`.
 */
[[nodiscard]] inline glm::vec3 compositeTransmission(const glm::vec3& reflected,
													  const glm::vec3& refracted,
													  float transmission,
													  const glm::vec3& volumeTransmittance) noexcept
{
	return reflected + std::max(transmission, 0.0f) * refracted * volumeTransmittance;
}

}
}
#endif // LTETRANSMISSION_HPP
