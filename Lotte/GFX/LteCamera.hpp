#ifndef LTECAMERA_HPP
#define LTECAMERA_HPP
/**
 * @file LteCamera.hpp
 * @brief A view/projection pair, the frustum built from it, and screen rays for picking.
 *
 * This is the first of the three seams `docs/graphics/RENDERING_ROADMAP.md` §3 names: there
 * is no renderer without a camera, and there was no camera in the tree before this file. It is
 * deliberately *not* a scene node - no parent, no children, no dirty flags - and it does not
 * own a target, which is §3.2's job.
 *
 * @section lte_camera_conventions Where the backend goes
 *
 * The projection is stored in Lotte's canonical space (right-handed, `+y` up, depth in
 * `[0, 1]`) and adapted on the way out by the @ref Lotte::Gfx::ClipSpaceConventions the
 * camera was built with. Callers therefore get a matrix that is correct for the current
 * backend from plain arguments, exactly as `LteClipSpaceConventions.hpp` promises.
 *
 * **Depth has a convention too**, and it is a separate axis from the y mirror. The canonical
 * storage is `[0, 1]`, and `depthRange()` reports which form `projectionMatrix()` returns:
 *
 * - `ClipDepthRange::ZeroToOne` (the default) is what every drawing path uses - it is Vulkan's
 *   and Direct3D's clip space, and the GL backend rewrites `z` in the shader;
 * - `ClipDepthRange::MinusOneToOne` is OpenGL's, and it exists here for the consumers that
 *   *are* OpenGL-convention and predate the backend adaptation: `ClusterGrid::depthRange` and
 *   `HierarchicalDepthBuffer`, both of which take the enum and both of which would otherwise
 *   need a second matrix built by hand. Do not draw with it on Vulkan or D3D - use the default.
 *
 * The two forms differ only in clip `z`, so the switch is one row of the projection
 * (`z' = 2z - w`) and the picture, the frustum and the rays are unaffected by it.
 *
 * A **ray** is a property of the camera, not of the backend, so `Camera::rayThroughPixel`
 * unprojects in canonical space and returns the same world-space ray whether the picture is
 * drawn y-up or y-down. What differs per backend is only `projectionMatrix()` - and the fact
 * that a Vulkan picture is mirrored - never the geometry the ray describes.
 *
 * @section lte_camera_frustum The frustum
 *
 * `Camera::frustum` caches nothing: it extracts the six planes from `viewProjection()` on demand
 * with `Elv::Util::Frustum::fromViewProjection(..., depthRange())`. The canonical `[0, 1]` form is
 * the default, and handing it the OpenGL `[-1, 1]` range would put the near plane at the wrong
 * distance and read as "the level pops at the near plane"; the enum makes that mistake impossible
 * to make silently, and `depthRange()` is the one place the camera's choice is read from.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/GFX/LteClipSpaceConventions.hpp>
#include <Elvavena/Util/Math/ElvFrustum.hpp>
#include <Elvavena/Util/Math/ElvRay.hpp>
#include <glm/glm.hpp>
#include <cmath>

namespace Lotte {
namespace Gfx {

/**
 * @brief A world-space ray; `direction` is normalized.
 *
 * This is `Elv::Util::Ray` (the picking primitive); the spelling in this namespace is kept
 * for existing callers so the camera and the ray tests cannot drift into a second struct.
 */
using Ray = Elv::Util::Ray;

/**
 * @brief A view and a projection, adapted to one backend's clip-space conventions.
 *
 * Copyable and cheap. The default instance is an identity view with a 60-degree perspective
 * projection for a 16:9 target at `0.1 .. 1000`, which is a usable "something is on screen"
 * camera and not a degenerate one.
 */
class MH_LOTTE_API Camera {
public:
	/** @brief Builds the default camera for the OpenGL/Direct3D conventions. */
	Camera() noexcept;
	/**
	 * @brief Builds the default camera for a specific backend.
	 * @param conventions Convention object of the target device.
	 */
	explicit Camera(ClipSpaceConventions conventions) noexcept;
	/**
	 * @brief Builds the default camera for a backend and a clip depth range.
	 * @param conventions Convention object of the target device.
	 * @param depthRange Depth form the projection is returned in.
	 */
	Camera(ClipSpaceConventions conventions, Elv::Util::ClipDepthRange depthRange) noexcept;

	/**
	 * @brief Places the camera at @p eye looking towards @p target.
	 * @param eye World-space eye position.
	 * @param target World-space point to look at.
	 * @param up Up vector; must not be parallel to the view direction.
	 *
	 * The view is right-handed and looks down `-z`, matching the canonical space the
	 * projection is built in.
	 */
	void lookAt(glm::vec3 eye, glm::vec3 target, glm::vec3 up = glm::vec3(0.0f, 1.0f, 0.0f));
	/**
	 * @brief Sets the view matrix directly.
	 * @param view World-to-view matrix as `glm::lookAt` produces it.
	 */
	void setViewMatrix(const glm::mat4& view) noexcept { view_ = view; }

	/**
	 * @brief Sets a perspective projection.
	 * @param fovYRadians Vertical field of view; clamped to `[1e-4, pi - 1e-4]`.
	 * @param aspect Width/height ratio; clamped to at least `1e-4`.
	 * @param nearPlane Near distance; clamped to at least `1e-4`.
	 * @param farPlane Far distance; forced above @p nearPlane.
	 *
	 * Clamping rather than asserting keeps a resize storm (a zero-width window, a first frame
	 * before the first resize) from producing NaNs that poison every later matrix.
	 */
	void setPerspective(float fovYRadians, float aspect, float nearPlane, float farPlane);
	/**
	 * @brief Sets an orthographic projection.
	 * @param left Left edge in view space.
	 * @param right Right edge in view space.
	 * @param bottom Bottom edge in view space.
	 * @param top Top edge in view space.
	 * @param nearPlane Near distance; clamped to at least `1e-4`.
	 * @param farPlane Far distance; forced above @p nearPlane.
	 */
	void setOrthographic(float left, float right, float bottom, float top, float nearPlane,
						 float farPlane);

	/** @brief The view matrix (world to view). */
	[[nodiscard]] const glm::mat4& viewMatrix() const noexcept { return view_; }
	/** @brief The projection adapted to the camera's conventions (view to clip). */
	[[nodiscard]] glm::mat4 projectionMatrix() const noexcept;
	/** @brief `projectionMatrix() * viewMatrix()`, what a vertex shader multiplies by. */
	[[nodiscard]] glm::mat4 viewProjection() const noexcept;
	/** @brief The same view-projection without the temporal sub-pixel jitter. */
	[[nodiscard]] glm::mat4 unjitteredViewProjection() const noexcept;
	/** @brief The adapted projection without the temporal sub-pixel jitter. */
	[[nodiscard]] glm::mat4 unjitteredProjectionMatrix() const noexcept;
	/** @brief The canonical (y-up, `[0, 1]`) projection, before the backend adaptation. */
	[[nodiscard]] const glm::mat4& canonicalProjection() const noexcept { return projection_; }
	/**
	 * @brief `canonicalProjection() * viewMatrix()`, with any sub-pixel jitter applied.
	 *
	 * The screen-space passes - SSAO, transmission, fog, TAA, SSR and the skybox - unproject the
	 * depth buffer into world space and project rays back onto the screen. Both halves must run
	 * in *canonical* clip space (`+y` up, `[0, 1]` depth, no backend mirror): that is the space a
	 * top-left uv maps into and the space the depth attachment stores. Feeding them
	 * `viewProjection()` instead mirrors the reconstruction on a y-down backend, which shows up
	 * as upside-down screen-space reflections (and misplaced AO/refraction) on Vulkan only. The
	 * jitter is included, so the reconstruction agrees with the frame that was rasterised.
	 */
	[[nodiscard]] glm::mat4 canonicalViewProjection() const noexcept;

	/**
	 * @brief Sets a sub-pixel NDC projection jitter for temporal anti-aliasing.
	 * @param ndcOffset Offset in canonical NDC, positive x right and positive y up.
	 *
	 * The jitter is applied to `projectionMatrix()`/`viewProjection()` but not to
	 * `frustum()`, `rayThroughPixel()` or the picking/frustum geometry, which stay unjittered.
	 */
	void setProjectionJitter(glm::fvec2 ndcOffset) noexcept;
	/**
	 * @brief Sets the jitter from a pixel offset and viewport extent.
	 * @param pixelOffset Offset in pixels, with y positive downwards (the pixel convention).
	 * @param viewport Viewport size in pixels; non-positive extents clear the jitter.
	 */
	void setProjectionJitterPixels(glm::fvec2 pixelOffset, glm::fvec2 viewport) noexcept;
	/** @brief The current jitter in canonical NDC. */
	[[nodiscard]] glm::fvec2 projectionJitter() const noexcept { return jitter_; }

	/**
	 * @brief Sets the clip depth form the projection is returned in.
	 * @param depthRange `ZeroToOne` to draw, `MinusOneToOne` for an OpenGL-convention consumer.
	 *
	 * Cheap and reversible: the canonical projection is stored once, and this only decides
	 * whether one extra row (`z' = 2z - w`) is applied on the way out. The picture, the frustum
	 * and `rayThroughPixel` are identical either way.
	 */
	void setDepthRange(Elv::Util::ClipDepthRange depthRange) noexcept { depthRange_ = depthRange; }
	/** @brief The clip depth form `projectionMatrix()` currently returns. */
	[[nodiscard]] Elv::Util::ClipDepthRange depthRange() const noexcept { return depthRange_; }

	/** @brief Eye position in world space. */
	[[nodiscard]] glm::vec3 position() const noexcept;
	/** @brief Normalized view direction in world space. */
	[[nodiscard]] glm::vec3 forward() const noexcept;
	/** @brief True when the projection is orthographic. */
	[[nodiscard]] bool isOrthographic() const noexcept { return orthographic_; }
	/** @brief Near distance used by the current projection. */
	[[nodiscard]] float nearPlane() const noexcept { return near_; }
	/** @brief Far distance used by the current projection. */
	[[nodiscard]] float farPlane() const noexcept { return far_; }
	/** @brief The conventions the camera was built for. */
	[[nodiscard]] const ClipSpaceConventions& conventions() const noexcept { return space_; }

	/**
	 * @brief The six frustum planes of the current view-projection.
	 * @return A normalized frustum in world space, ready for `Elv::Util::cullByFrustum`.
	 */
	[[nodiscard]] Elv::Util::Frustum frustum() const noexcept;

	/**
	 * @brief Builds a world-space ray through a pixel.
	 * @param pixel Pixel position, origin at the target's **top-left** corner.
	 * @param viewport Target size in pixels; a non-positive size yields the view direction.
	 * @return A ray whose origin is the eye (perspective) or the near-plane point (ortho).
	 *
	 * The unprojection happens in canonical space, so the result does not depend on the
	 * backend's y axis or on the y-mirrored projection a Vulkan swapchain needs.
	 */
	[[nodiscard]] Ray rayThroughPixel(glm::fvec2 pixel, glm::fvec2 viewport) const noexcept;

private:
	ClipSpaceConventions space_;    ///< Backend conventions, applied in `projectionMatrix()`.
	Elv::Util::ClipDepthRange depthRange_ = Elv::Util::ClipDepthRange::ZeroToOne; ///< Clip z form.
	glm::mat4 view_ { 1.0f };       ///< World to view.
	glm::mat4 projection_ { 1.0f }; ///< View to clip, canonical (`+y` up, `[0, 1]` depth).
	glm::fvec2 jitter_ { 0.0f, 0.0f }; ///< Sub-pixel NDC jitter; zero for a still/unjittered camera.
	bool orthographic_ = false;     ///< Which builder produced `projection_`.
	float near_ = 0.1f;             ///< Near distance of the current projection.
	float far_ = 1000.0f;           ///< Far distance of the current projection.
};

} // namespace Gfx
} // namespace Lotte

#endif // LTECAMERA_HPP
