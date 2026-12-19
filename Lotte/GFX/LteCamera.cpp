#include <Lotte/GFX/LteCamera.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>
#include <limits>

namespace Lotte {
namespace Gfx {

namespace {

/// @brief Smallest near plane and fov the camera will accept, to keep matrices finite.
constexpr float kMinNear = 1e-4f;

/// @brief Smallest aspect ratio accepted (a square-ish minimum, not a divide by zero).
constexpr float kMinAspect = 1e-4f;

/// @brief Default vertical field of view: 60 degrees.
constexpr float kDefaultFovY = 1.0471975511965976f;

/// @brief Default aspect ratio: 16:9.
constexpr float kDefaultAspect = 16.0f / 9.0f;

/// @brief Clamps the far plane above the near plane without letting NaNs through.
float sanitizeFar(float nearPlane, float farPlane) noexcept
{
	if (!std::isfinite(farPlane) || farPlane <= nearPlane)
		return nearPlane + 1e-4f;
	return farPlane;
}

/**
 * @brief Rewrites a `[0, 1]`-depth projection into `[-1, 1]`.
 * @param zeroToOne Projection built with `glm::perspectiveRH_ZO`/`glm::orthoRH_ZO`.
 * @return The same matrix with `z' = 2z - w`, and nothing else changed.
 *
 * Both right-handed builders are affine in view `z`, so the two depth conventions differ by
 * exactly this one row: the near plane moves from `z = 0` to `-1` and the far plane stays at
 * `+1`. Doing it as a matrix rather than rebuilding means the camera stores one projection and
 * `setDepthRange` cannot drift from `setPerspective`.
 */
glm::mat4 toMinusOneToOne(const glm::mat4& zeroToOne) noexcept
{
	glm::mat4 remap(1.0f);
	remap[2][2] = 2.0f;
	remap[3][2] = -1.0f;
	return remap * zeroToOne;
}

} // namespace

Camera::Camera() noexcept
{
	setPerspective(kDefaultFovY, kDefaultAspect, 0.1f, 1000.0f);
}

Camera::Camera(ClipSpaceConventions conventions) noexcept
	: space_(conventions)
{
	setPerspective(kDefaultFovY, kDefaultAspect, 0.1f, 1000.0f);
}

Camera::Camera(ClipSpaceConventions conventions, Elv::Util::ClipDepthRange depthRange) noexcept
	: space_(conventions)
	, depthRange_(depthRange)
{
	setPerspective(kDefaultFovY, kDefaultAspect, 0.1f, 1000.0f);
}

void Camera::lookAt(glm::vec3 eye, glm::vec3 target, glm::vec3 up)
{
	const glm::vec3 toTarget = target - eye;
	const float lengthSquared = glm::dot(toTarget, toTarget);
	if (lengthSquared < 1e-12f) {
		// Coincident eye and target: keep the orientation and only move the eye, which is what
		// a first frame with an uninitialised target produces.
		view_ = glm::translate(glm::mat4(1.0f), -eye);
		return;
	}
	const glm::vec3 forward = toTarget / std::sqrt(lengthSquared);
	if (std::abs(glm::dot(forward, glm::normalize(up))) > 0.999f) {
		// A straight-down/up view with the default up vector is degenerate for lookAt; nudging
		// the reference axis keeps the view defined instead of producing NaNs.
		up = std::abs(forward.y) > 0.9f ? glm::vec3(0.0f, 0.0f, 1.0f)
										: glm::vec3(0.0f, 1.0f, 0.0f);
	}
	view_ = glm::lookAt(eye, target, up);
}

void Camera::setPerspective(float fovYRadians, float aspect, float nearPlane, float farPlane)
{
	const float fov = std::clamp(std::isfinite(fovYRadians) ? fovYRadians : kDefaultFovY,
								 kMinNear, 3.1415926535897932f - kMinNear);
	const float ratio = std::max(std::isfinite(aspect) ? aspect : kDefaultAspect, kMinAspect);
	near_ = std::max(std::isfinite(nearPlane) ? nearPlane : 0.1f, kMinNear);
	far_ = sanitizeFar(near_, farPlane);
	projection_ = glm::perspectiveRH_ZO(fov, ratio, near_, far_);
	orthographic_ = false;
}

void Camera::setOrthographic(float left, float right, float bottom, float top, float nearPlane,
							 float farPlane)
{
	near_ = std::max(std::isfinite(nearPlane) ? nearPlane : 0.1f, kMinNear);
	far_ = sanitizeFar(near_, farPlane);
	projection_ = glm::orthoRH_ZO(left, right, bottom, top, near_, far_);
	orthographic_ = true;
}

void Camera::setProjectionJitter(glm::fvec2 ndcOffset) noexcept
{
	jitter_ = glm::fvec2(std::isfinite(ndcOffset.x) ? ndcOffset.x : 0.0f,
		std::isfinite(ndcOffset.y) ? ndcOffset.y : 0.0f);
}

void Camera::setProjectionJitterPixels(glm::fvec2 pixelOffset, glm::fvec2 viewport) noexcept
{
	if (!(viewport.x > 0.0f) || !(viewport.y > 0.0f)) {
		jitter_ = glm::fvec2(0.0f);
		return;
	}
	// Pixel y grows downwards while canonical NDC y grows upwards.
	setProjectionJitter(glm::fvec2(2.0f * pixelOffset.x / viewport.x,
			-2.0f * pixelOffset.y / viewport.y));
}

glm::mat4 Camera::unjitteredProjectionMatrix() const noexcept
{
	const glm::mat4 canonical = space_.projection(projection_);
	return depthRange_ == Elv::Util::ClipDepthRange::ZeroToOne ? canonical
		: toMinusOneToOne(canonical);
}

glm::mat4 Camera::projectionMatrix() const noexcept
{
	glm::mat4 jittered = projection_;
	if (jitter_.x != 0.0f || jitter_.y != 0.0f) {
		glm::mat4 jitter(1.0f);
		jitter[3][0] = jitter_.x;
		jitter[3][1] = jitter_.y;
		jittered = jitter * jittered;
	}
	const glm::mat4 canonical = space_.projection(jittered);
	return depthRange_ == Elv::Util::ClipDepthRange::ZeroToOne ? canonical
		: toMinusOneToOne(canonical);
}

glm::mat4 Camera::canonicalViewProjection() const noexcept
{
	glm::mat4 jittered = projection_;
	if (jitter_.x != 0.0f || jitter_.y != 0.0f) {
		glm::mat4 jitter(1.0f);
		jitter[3][0] = jitter_.x;
		jitter[3][1] = jitter_.y;
		jittered = jitter * jittered;
	}
	return jittered * view_;
}

glm::mat4 Camera::viewProjection() const noexcept
{
	return projectionMatrix() * view_;
}

glm::mat4 Camera::unjitteredViewProjection() const noexcept
{
	return unjitteredProjectionMatrix() * view_;
}

glm::vec3 Camera::position() const noexcept
{
	return glm::vec3(glm::inverse(view_)[3]);
}

glm::vec3 Camera::forward() const noexcept
{
	// The third column of the rotation is the world-space "backwards" axis; the view looks down
	// its negation, which is the canonical -z.
	const glm::vec3 backwards(view_[0][2], view_[1][2], view_[2][2]);
	const float length = glm::length(backwards);
	if (length < 1e-12f)
		return glm::vec3(0.0f, 0.0f, -1.0f);
	return -backwards / length;
}

Elv::Util::Frustum Camera::frustum() const noexcept
{
	// Culling is geometry, not a sub-pixel sample: temporal jitter never changes the frustum.
	return Elv::Util::Frustum::fromViewProjection(unjitteredViewProjection(), depthRange_);
}

Ray Camera::rayThroughPixel(glm::fvec2 pixel, glm::fvec2 viewport) const noexcept
{
	if (!(viewport.x > 0.0f) || !(viewport.y > 0.0f)) {
		return Ray { position(), forward() };
	}
	// Canonical NDC: +1 at the top, so pixel y grows downwards here exactly as it does in the
	// 2D contract. The backend's y axis plays no part in the resulting ray.
	const float ndcX = 2.0f * pixel.x / viewport.x - 1.0f;
	const float ndcY = 1.0f - 2.0f * pixel.y / viewport.y;
	// `projection_` is the canonical matrix, so `0` and `1` are the near and far planes even when
	// `depthRange_` asks for `[-1, 1]` on the way out: the ray is geometry, not a depth value.
	const glm::mat4 inverse = glm::inverse(projection_ * view_);
	const auto unproject = [&inverse, ndcX, ndcY](float depth) {
		const glm::vec4 point = inverse * glm::vec4(ndcX, ndcY, depth, 1.0f);
		return glm::vec3(point) / point.w;
	};
	const glm::vec3 nearPoint = unproject(0.0f);
	const glm::vec3 farPoint = unproject(1.0f);
	Ray ray;
	ray.origin = orthographic_ ? nearPoint : position();
	const glm::vec3 direction = farPoint - nearPoint;
	const float length = glm::length(direction);
	ray.direction = length > 1e-12f ? direction / length : forward();
	return ray;
}

} // namespace Gfx
} // namespace Lotte
