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
 *
 * ## The refraction tiers (roadmap §5.6)
 *
 * `RefractionMode` and `RefractionType` (`LteMaterialModel.hpp`) pick the tier and say what
 * `thickness` means; `refractionOffsetLength` and `refractionAbsorptionLength`
 * (`LteMaterialSurface.hpp`) are the rules:
 *
 * - **screen-space, solid** (the default): this march over `refractionOffsetLength(sample)` metres,
 *   Beer-Lambert over the same length;
 * - **screen-space, thin**: a shell - no offset (the offset length is `0`, so the march returns the
 *   entry pixel's colour) and `thickness` is a micro thickness the absorption alone runs over;
 * - **cubemap** (`RefractionMode::Cubemap`): the forward shader samples the environment cube along
 *   the refracted direction at the roughness mip (`lambert.frag`) and zeroes the pass's transmission
 *   record - no march, no scene geometry, no transmission pass work for the pixel. Without a bound
 *   environment the material falls back to the screen-space tier.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/GFX/LteOcclusion.hpp>
#include <Elvavena/Util/Math/ElvMathUtil.hpp>
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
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
	/**
	 * @brief Optional Hi-Z pyramid built from @p depths; null runs the bounded march.
	 *
	 * With a built hierarchy @ref marchScreenSpaceRefraction traverses its **farthest** channel:
	 * a hit needs a depth behind the entry plane (`depth > entryDepth + hitTolerance`), and no
	 * depth in a tile exceeds the tile's farthest value, so a tile whose farthest depth is not
	 * behind that plane is skipped in one iteration. Where the reflection march reads the
	 * *nearest* channel to skip the tiles the ray passes in front of (`marchHierarchy`,
	 * `GFX/LteReflection.hpp`), this traversal reads the dual channel - the same pyramid.
	 * Build the hierarchy from this frame's @p depths: its level 0 is the depth image.
	 */
	const Gfx::HierarchicalDepthBuffer* hierarchy = nullptr;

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

namespace TransmissionDetail {

/// @brief The texel a top-left UV falls in (`RefractionFrame::depthAt`'s clamping rule).
[[nodiscard]] inline glm::uvec2 refractionPixelOf(const glm::vec2& uv, std::uint32_t width,
		std::uint32_t height) noexcept
{
	if (width == 0u || height == 0u)
		return glm::uvec2(0u);
	const std::uint32_t x = std::min(static_cast<std::uint32_t>(
		std::clamp(uv.x, 0.0f, 1.0f) * float(width)), width - 1u);
	const std::uint32_t y = std::min(static_cast<std::uint32_t>(
		std::clamp(uv.y, 0.0f, 1.0f) * float(height)), height - 1u);
	return glm::uvec2(x, y);
}

/**
 * @brief Distance at which the UV-linear ray leaves its cell of one mip level.
 * @param origin Entry uv of the ray (`entryUv`).
 * @param direction UV displacement per unit distance (`screenDirection`).
 * @param distance Current distance along the ray.
 * @param tilesX,tilesY Texel counts of the level (`HierarchicalDepthBuffer::width/height`).
 * @return The exit distance (strictly greater than @p distance), or a negative value when the
 *         ray does not leave the cell - one that does not move in an axis, or leaves the screen.
 *
 * The refraction march walks the UV-linear model `uv(d) = origin + direction * d` on both twins,
 * so the cell boundary is the plain line crossing `origin + direction * d = edge` in each axis,
 * not the projection of a clip-space segment.
 */
[[nodiscard]] inline float cellExitDistanceUv(const glm::vec2& origin, const glm::vec2& direction,
		float distance, std::uint32_t tilesX, std::uint32_t tilesY) noexcept
{
	const glm::vec2 uv = origin + direction * distance;
	if (tilesX == 0u || tilesY == 0u || uv.x < 0.0f || uv.x > 1.0f || uv.y < 0.0f || uv.y > 1.0f)
		return -1.0f;
	float exit = std::numeric_limits<float>::infinity();
	if (std::abs(direction.x) > 1.0e-9f) {
		const float cell = std::min(std::floor(uv.x * float(tilesX)), float(tilesX - 1u));
		const float edge = (direction.x > 0.0f ? cell + 1.0f : cell) / float(tilesX);
		const float crossed = (edge - origin.x) / direction.x;
		if (crossed > distance)
			exit = std::min(exit, crossed);
	}
	if (std::abs(direction.y) > 1.0e-9f) {
		const float cell = std::min(std::floor(uv.y * float(tilesY)), float(tilesY - 1u));
		const float edge = (direction.y > 0.0f ? cell + 1.0f : cell) / float(tilesY);
		const float crossed = (edge - origin.y) / direction.y;
		if (crossed > distance)
			exit = std::min(exit, crossed);
	}
	return std::isfinite(exit) ? exit : -1.0f;
}

/// @brief The Hi-Z traversal: the bounded march with the tiles that cannot hide a hit skipped.
[[nodiscard]] inline RefractionResult marchRefractionHierarchy(const RefractionFrame& frame,
		const glm::vec2& entryUv, float entryDepth, const glm::vec2& screenDirection,
		float travel, const RefractionSettings& settings,
		const Gfx::HierarchicalDepthBuffer& hierarchy) noexcept
{
	RefractionResult result;
	result.uv = glm::clamp(entryUv, glm::vec2(0.0f), glm::vec2(1.0f));
	result.colour = frame.colourAt(result.uv);
	const std::uint32_t steps = std::max<std::uint32_t>(settings.maxSteps, 1u);
	const float stepLength = std::max(settings.stepLength, 1e-4f);
	const float hitTolerance = std::max(settings.hitTolerance, 0.0f);
	const std::uint32_t maxLevel = hierarchy.levelCount() > 0u ? hierarchy.levelCount() - 1u : 0u;
	float distance = std::min(stepLength, travel);
	for (std::uint32_t step = 0u; step < steps; ++step) {
		const glm::vec2 uv = entryUv + screenDirection * distance;
		if (uv.x < 0.0f || uv.x > 1.0f || uv.y < 0.0f || uv.y > 1.0f)
			break;
		// Level 0 of the pyramid is the depth image, so the hit criterion is the bounded march's.
		const glm::uvec2 texel = refractionPixelOf(uv, hierarchy.width(), hierarchy.height());
		const float scene = hierarchy.conservativeDepth(0u, texel.x, texel.y);
		if (scene >= 0.999999f || scene > entryDepth + hitTolerance) {
			result.hit = true;
			result.uv = uv;
			result.travelled = distance / travel;
			result.colour = frame.colourAt(uv);
			return result;
		}
		if (distance >= travel)
			break;
		// Skip the coarsest tile whose every depth is at or in front of the entry surface: a hit
		// needs a background behind `entryDepth + hitTolerance`, every depth in the tile is at
		// most its farthest value, so a tile whose farthest value is not behind that plane cannot
		// hold one. No exit (a ray that does not move in an axis, or leaves the screen) means no
		// skip and the bounded step is taken.
		float advance = stepLength;
		for (std::uint32_t level = maxLevel; level >= 1u; --level) {
			const std::uint32_t tilesX = std::max(1u, hierarchy.width(level));
			const std::uint32_t tilesY = std::max(1u, hierarchy.height(level));
			const glm::uvec2 tile = refractionPixelOf(uv, tilesX, tilesY);
			const float tileFarthest = hierarchy.conservativeDepth(level, tile.x, tile.y);
			if (tileFarthest > entryDepth + hitTolerance)
				continue;
			const float exit =
				cellExitDistanceUv(entryUv, screenDirection, distance, tilesX, tilesY);
			if (!(exit > distance))
				continue;
			advance = std::max(advance, std::min(exit, travel) - distance);
			break;
		}
		distance = std::min(distance + advance, travel);
	}
	if (!result.hit)
		result.colour = frame.colourAt(result.uv);
	return result;
}

} // namespace TransmissionDetail


/**
 * @brief Bounded screen-space march for one refracted ray.
 * @param frame Scene colour and depth, plus the optional Hi-Z pyramid.
 * @param entryUv Screen coordinate of the transmitting fragment.
 * @param entryDepth Depth at the transmitting fragment.
 * @param screenDirection Refraction displacement per unit thickness, in UV space.
 * @param thickness The offset length in world units: `refractionOffsetLength(sample)` - a solid
 *        volume's `thickness`, `0` for a thin shell or a thin-walled surface - scaled internally
 *        by `thicknessScale`. `0` returns the entry colour (no offset).
 * @param settings Step bound and hit tolerance.
 * @return The sampled colour; on a miss the unrefracted entry colour is returned.
 *
 * Two traversals share one hit criterion (`depth >= 0.999999 || depth > entryDepth +
 * hitTolerance`, `travelled` as a fraction of the scaled thickness, the entry colour on a miss):
 *
 * - **bounded**: uniform steps of `stepLength` along the UV-linear ray, one depth sample per
 *   iteration;
 * - **Hi-Z** (when @p frame carries a built `hierarchy`): the coarsest tile of the pyramid's
 *   farthest channel whose farthest depth is not behind the entry plane is skipped in one
 *   iteration (nothing inside could be the background a hit needs); where no tile can be skipped
 *   the bounded step of `stepLength` is taken.
 */
[[nodiscard]] inline RefractionResult marchScreenSpaceRefraction(
	const RefractionFrame& frame, const glm::vec2& entryUv, float entryDepth,
	const glm::vec2& screenDirection, float thickness,
	const RefractionSettings& settings = {}) noexcept
{
	const float travel = std::max(thickness, 0.0f) * std::max(settings.thicknessScale, 0.0f);
	if (!(travel > 0.0f)) {
		RefractionResult result;
		result.uv = glm::clamp(entryUv, glm::vec2(0.0f), glm::vec2(1.0f));
		result.colour = frame.colourAt(result.uv);
		return result;
	}
	if (frame.hierarchy != nullptr && frame.hierarchy->isBuilt())
		return TransmissionDetail::marchRefractionHierarchy(frame, entryUv, entryDepth,
			screenDirection, travel, settings, *frame.hierarchy);
	RefractionResult result;
	result.uv = glm::clamp(entryUv, glm::vec2(0.0f), glm::vec2(1.0f));
	const std::uint32_t steps = std::max<std::uint32_t>(settings.maxSteps, 1u);
	const float stepLength = std::max(settings.stepLength, 1e-4f);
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
