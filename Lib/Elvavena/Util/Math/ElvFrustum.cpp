/**
 * @file ElvFrustum.cpp
 * @brief Implements the Gribb-Hartmann extraction and the box/sphere classification.
 *
 * The two classifications are deliberately the classic "positive vertex / negative vertex"
 * pair rather than an exact separating-axis test. A frustum is convex and its planes are the
 * only separating axes that matter for the shapes a renderer culls, so the p/n-vertex test is
 * exact for spheres and conservative-but-tight for boxes - which is what every production
 * culler does.
 */
#include <Elvavena/Util/Math/ElvFrustum.hpp>

namespace Elv {
namespace Util {

namespace {

/// @brief Builds a normalized plane from a row combination.
Plane planeFrom(const glm::vec4& coefficients) noexcept
{
	return Plane { glm::vec3(coefficients), coefficients.w }.normalized();
}

} // namespace

Frustum Frustum::fromViewProjection(const glm::mat4& viewProjection,
									ClipDepthRange depthRange) noexcept
{
	// glm stores columns, while the extraction needs rows: row i is
	// (m[0][i], m[1][i], m[2][i], m[3][i]).
	const auto row = [&viewProjection](int index) {
		return glm::vec4(viewProjection[0][index], viewProjection[1][index],
						 viewProjection[2][index], viewProjection[3][index]);
	};
	const glm::vec4 row0 = row(0);
	const glm::vec4 row1 = row(1);
	const glm::vec4 row2 = row(2);
	const glm::vec4 row3 = row(3);

	Frustum frustum;
	frustum.planes[Left] = planeFrom(row3 + row0);
	frustum.planes[Right] = planeFrom(row3 - row0);
	frustum.planes[Bottom] = planeFrom(row3 + row1);
	frustum.planes[Top] = planeFrom(row3 - row1);
	// The near plane is the only row combination the depth convention changes:
	// `-1 <= z <= 1` needs `row3 + row2`, while `0 <= z <= 1` needs `row2` alone, because
	// clip `z = 0` *is* the near plane. `row3` is the `w = 0` plane through the eye, which
	// rejects nothing in front of the camera - using it here leaves the near plane at the
	// eye and silently keeps geometry the projection clips away.
	frustum.planes[Near] = planeFrom(depthRange == ClipDepthRange::ZeroToOne ? row2 : row3 + row2);
	frustum.planes[Far] = planeFrom(row3 - row2);
	return frustum;
}

bool Frustum::isValid() const noexcept
{
	for (const Plane& plane : planes) {
		if (!plane.isValid()) return false;
	}
	return true;
}

Visibility Frustum::classify(const Aabb& box) const noexcept
{
	if (box.isEmpty()) return Visibility::Outside;

	Visibility result = Visibility::Inside;
	for (const Plane& plane : planes) {
		// The positive vertex is the corner furthest along the plane's normal: if even that
		// one is outside, the whole box is outside.
		const glm::vec3 positive((plane.normal.x >= 0.0f) ? box.maximum.x : box.minimum.x,
								 (plane.normal.y >= 0.0f) ? box.maximum.y : box.minimum.y,
								 (plane.normal.z >= 0.0f) ? box.maximum.z : box.minimum.z);
		if (plane.signedDistance(positive) < 0.0f) return Visibility::Outside;

		// The negative vertex is the opposite corner: when it is outside too, the box crosses
		// the plane, which is `Partial` rather than `Outside`.
		const glm::vec3 negative((plane.normal.x >= 0.0f) ? box.minimum.x : box.maximum.x,
								 (plane.normal.y >= 0.0f) ? box.minimum.y : box.maximum.y,
								 (plane.normal.z >= 0.0f) ? box.minimum.z : box.maximum.z);
		if (plane.signedDistance(negative) < 0.0f) result = Visibility::Partial;
	}
	return result;
}

Visibility Frustum::classify(const Sphere& sphere) const noexcept
{
	if (sphere.isEmpty()) return Visibility::Outside;

	Visibility result = Visibility::Inside;
	for (const Plane& plane : planes) {
		const float distance = plane.signedDistance(sphere.centre);
		// The normal is unit length, so the distance is comparable to the radius directly.
		if (distance < -sphere.radius) return Visibility::Outside;
		if (distance < sphere.radius) result = Visibility::Partial;
	}
	return result;
}

bool clipBoxVisible(const glm::mat4& viewProjection, const Aabb& box, float ndcMargin) noexcept
{
	if (box.isEmpty()) return false;
	// Only x and y are padded: the vote expands the tested window so a box just off-screen still
	// draws (its shadow or its own geometry may enter with the next camera move).
	const float extent = 1.0f + (ndcMargin > 0.0f ? ndcMargin : 0.0f);
	bool anyInside = false;
	bool outsideLeft = true;
	bool outsideRight = true;
	bool outsideBottom = true;
	bool outsideTop = true;
	bool outsideNear = true;
	bool outsideFar = true;
	for (const glm::vec3& corner : box.corners()) {
		const glm::vec4 clip = viewProjection * glm::vec4(corner, 1.0f);
		// Behind or on the eye plane: the projected corners are not a usable test, so keep.
		if (clip.w <= 1.0e-6f) return true;
		outsideLeft = outsideLeft && clip.x < -extent * clip.w;
		outsideRight = outsideRight && clip.x > extent * clip.w;
		outsideBottom = outsideBottom && clip.y < -extent * clip.w;
		outsideTop = outsideTop && clip.y > extent * clip.w;
		outsideNear = outsideNear && clip.z < 0.0f;
		outsideFar = outsideFar && clip.z > clip.w;
		if (!outsideLeft && !outsideRight && !outsideBottom && !outsideTop && !outsideNear
				&& !outsideFar) {
			anyInside = true;
		}
	}
	return anyInside
		|| !(outsideLeft || outsideRight || outsideBottom || outsideTop || outsideNear
				|| outsideFar);
}

} // namespace Util
} // namespace Elv
