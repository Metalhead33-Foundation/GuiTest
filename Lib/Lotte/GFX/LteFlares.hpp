#ifndef LTEFLARES_HPP
#define LTEFLARES_HPP
/**
 * @file LteFlares.hpp
 * @brief Lens-flare / light visibility: project flares, fade at the screen edge, occlude with the
 *        existing depth pyramid.
 *
 * The occlusion source is @ref Lotte::Gfx::HierarchicalDepthBuffer - the same conservative depth
 * pyramid the culling gate uses - so a flare is only hidden when the pyramid proves it is behind
 * geometry (`Occluded`); `Visible` and `Unknown` both draw it, exactly like the occlusion gate.
 * The pyramid's depth polarity is its own business: this module only calls `test()` with a small
 * world box around the light.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/GFX/LteOcclusion.hpp>
#include <glm/glm.hpp>
#include <span>
#include <vector>

namespace Lotte {
namespace Gfx {

/** @brief One light or flare the frame wants to draw as a screen-space sprite. */
struct LensFlare {
	/** @brief World-space position of the light/flare. */
	glm::vec3 worldPosition { 0.0f };
	/** @brief World-space half-size; also scales the screen size and the occlusion box. */
	float worldSize = 1.0f;
	/** @brief Linear colour of the flare. */
	glm::vec3 colour { 1.0f };
	/** @brief False keeps the flare in the output (invisible) instead of dropping it. */
	bool enabled = true;
};

/** @brief Screen-space fade and occlusion tuning for @ref resolveScreenFlares. */
struct FlareSettings {
	/** @brief Largest view distance (clip `w`) at which a flare still draws. */
	float maxDistance = 500.0f;
	/** @brief Lowest screen size in pixels. */
	float minScreenSize = 2.0f;
	/** @brief Highest screen size in pixels. */
	float maxScreenSize = 64.0f;
	/** @brief Fraction of the NDC half-width over which the edge fade ramps (0 = no fade). */
	float edgeFadeMargin = 0.1f;
	/** @brief Occlusion box radius floor in world units; larger than the flare's own size wins. */
	float occlusionBias = 0.02f;
	/** @brief Multiplier on the projected size before clamping. */
	float baseSizeScale = 1.0f;
};

/** @brief One resolved screen-space flare. */
struct ScreenFlare {
	/** @brief Projected NDC position (`x`, `y` in `[-1, 1]` when visible). */
	glm::vec2 ndc { 0.0f };
	/** @brief Clamped screen size in pixels. */
	float sizePixels = 0.0f;
	/** @brief Final visibility in `[0, 1]`: edge fade, zero when occluded or failed. */
	float visibility = 0.0f;
	/** @brief The flare's colour, copied through. */
	glm::vec3 colour { 0.0f };
	/** @brief True when the flare should be drawn. */
	bool visible = false;
};

/**
 * @brief Ramps visibility to zero at the viewport edge.
 * @param ndc Normalised device coordinates.
 * @param margin Fraction of the half-width used for the ramp.
 * @return `clamp((1 - max(|x|, |y|)) / margin, 0, 1)`; `1` inside when @p margin is zero.
 */
[[nodiscard]] MH_LOTTE_API float screenEdgeFade(const glm::vec2& ndc, float margin) noexcept;

/**
 * @brief Resolves every flare into screen space, with occlusion against @p depth.
 * @param flares Input flares; one output per input, in order.
 * @param viewProjection Projection that produced the depth image and the screen.
 * @param viewportSize Target size in pixels; a non-positive height falls back to width, then 1.
 * @param depth Optional conservative depth pyramid; null or unbuilt means no occlusion test.
 * @param settings Fade, size and occlusion bounds.
 * @return Screen flares; size is `clamp(baseSizeScale * worldSize / w * 0.5 * height,
 *         minScreenSize, maxScreenSize)`.
 */
[[nodiscard]] MH_LOTTE_API std::vector<ScreenFlare> resolveScreenFlares(
		std::span<const LensFlare> flares, const glm::mat4& viewProjection,
		const glm::vec2& viewportSize, const HierarchicalDepthBuffer* depth,
		const FlareSettings& settings = {});

} // namespace Gfx
} // namespace Lotte

#endif // LTEFLARES_HPP
