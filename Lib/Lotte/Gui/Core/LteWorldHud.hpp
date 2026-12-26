#ifndef LTEWORLDHUD_HPP
#define LTEWORLDHUD_HPP
/**
 * @file LteWorldHud.hpp
 * @brief Backend-independent world-to-HUD projection, off-screen clamping, and compass bearing helpers.
 *
 * Projects 3D world positions (nameplates, objective markers, IFF/waypoint tags, directional hit
 * indicators) through @ref Lotte::Gfx::Camera::canonicalViewProjection() so screen coordinates
 * (`+y` down) match identically on Vulkan and OpenGL. Points behind the camera are projected onto
 * the correct edge without perspective sign-flip mirroring.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/GFX/LteCamera.hpp>
#include <Lotte/GFX/LteClipSpaceConventions.hpp>
#include <glm/glm.hpp>

namespace Lotte {
namespace Gui {

/** @brief Result of projecting one 3D world position into viewport HUD coordinates. */
struct ProjectedHudPoint {
	/** @brief Unclamped position in top-left screen pixels (guaranteed outside viewport when behind camera). */
	glm::fvec2 screenPosition = glm::fvec2(0.0f);
	/** @brief Position clamped to the inset viewport border (for edge-pinned markers). */
	glm::fvec2 clampedPosition = glm::fvec2(0.0f);
	/** @brief Unit screen-space direction from viewport center toward the target (`+x` right, `+y` down). */
	glm::fvec2 edgeNormal = glm::fvec2(0.0f);
	/** @brief Screen-space angle `atan2(edgeNormal.y, edgeNormal.x)` in radians. */
	float edgeAngleRadians = 0.0f;
	/** @brief Canonical NDC depth `[0, 1]` when @ref inFront is true, or `-1` when behind. */
	float clipDepth = 0.0f;
	/** @brief True when `clip.w > 0` (strictly in front of the camera plane). */
	bool inFront = false;
	/** @brief True when @ref inFront and @ref screenPosition lies inside the viewport bounds. */
	bool onScreen = false;
	/** @brief False only when the input viewport has non-positive width or height. */
	bool valid = false;
};

/**
 * @brief Projects @p worldPos through a canonical (`+y` up, `[0, 1]` depth) view-projection matrix.
 * @param worldPos Target world-space position.
 * @param canonicalViewProjection Matrix matching @ref Lotte::Gfx::Camera::canonicalViewProjection().
 * @param viewport Target viewport rectangle in top-left pixels.
 * @param edgeMargin Inset margin in pixels used for @ref ProjectedHudPoint::clampedPosition.
 * @return Projected screen coordinates, visibility flags, and edge indicator direction.
 */
MH_LOTTE_API ProjectedHudPoint projectWorldToHud(const glm::fvec3& worldPos,
						 const glm::fmat4& canonicalViewProjection,
						 const Gfx::PixelRect& viewport,
						 float edgeMargin = 16.0f) noexcept;

/**
 * @brief Projects @p worldPos through @p camera in backend-independent screen coordinates.
 * @param worldPos Target world-space position.
 * @param camera Active scene camera (`canonicalViewProjection()` is used).
 * @param viewport Target viewport rectangle in top-left pixels.
 * @param edgeMargin Inset margin in pixels used for @ref ProjectedHudPoint::clampedPosition.
 * @return Projected screen coordinates, visibility flags, and edge indicator direction.
 */
MH_LOTTE_API ProjectedHudPoint projectWorldToHud(const glm::fvec3& worldPos,
						 const Gfx::Camera& camera,
						 const Gfx::PixelRect& viewport,
						 float edgeMargin = 16.0f) noexcept;

/**
 * @brief Computes the signed horizontal bearing from @p cameraForward toward @p targetPos.
 * @param cameraPos World-space camera position.
 * @param cameraForward World-space camera forward vector.
 * @param targetPos World-space point of interest.
 * @param worldUp World up axis (defaults to `+Y`).
 * @return Angle in radians within `[-pi, +pi]` (`0` ahead, `+pi/2` right, `-pi/2` left, `±pi` behind).
 */
MH_LOTTE_API float computeRelativeBearingRadians(const glm::fvec3& cameraPos,
						 const glm::fvec3& cameraForward,
						 const glm::fvec3& targetPos,
						 const glm::fvec3& worldUp = glm::fvec3(0.0f, 1.0f, 0.0f)) noexcept;

} // namespace Gui
} // namespace Lotte

#endif // LTEWORLDHUD_HPP
