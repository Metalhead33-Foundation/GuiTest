#ifndef ELVRAY_HPP
#define ELVRAY_HPP
/**
 * @file ElvRay.hpp
 * @brief The ray primitive, and the two intersection tests `ElvBounds` deliberately did not carry.
 *
 * `docs/graphics/RENDERING_ROADMAP.md` §5.8 names this as the seam 3D picking waits for: "a screen
 * point becomes a world-space ray through the inverse view-projection, then ray vs AABB/sphere.
 * `ElvBounds` has the volumes and the sphere/AABB overlap tests but **no ray primitive**". This
 * header is that primitive, and it lives in Elvavena for the same reason the volumes do - a picking
 * query, a spatial hash and a future physics sweep all ask it, and none of them is a renderer.
 *
 * @section elv_ray_conventions Conventions, stated once
 *
 * - **`direction` need not be unit length**, and a hit's `distance` is measured in units of
 *   `|direction|`. That is what lets a caller build a ray from two points (`target - eye`) without
 *   normalising first; `Ray::unitDirection()` is there for the callers that want world metres.
 * - **A degenerate ray hits nothing.** A zero-length direction has no parametric solution, so every
 *   test reports a miss instead of dividing by zero.
 * - **Only forward hits count** (`distance >= 0`). A ray that starts inside a sphere or a box hits
 *   at `0`, not at a point behind the origin: "I am in it" is the useful answer, and a negative
 *   distance would silently break a `min` over several casters.
 * - **`Aabb` still starts empty**, so an empty box is a miss and never a hit at infinity.
 *
 * @section elv_ray_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the volumes a ray is tested against | `Aabb`, `Sphere` (`ElvBounds.hpp`) | a second bounding-box type |
 * | the empty-box identity | `Aabb::isEmpty` | a private `minimum > maximum` check per caller |
 * | vectors and dot products | `glm` | a hand-rolled vector type |
 *
 * The camera half of picking is *not* here: `Gfx::Camera::rayThroughPixel` builds a world-space ray
 * from a screen point (with the projection already adapted to the backend), and hands its result to
 * these tests. Keeping the two apart is what lets the math be tested without a viewport.
 */
#include <Elvavena/Util/Math/ElvBounds.hpp>
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <limits>

namespace Elv {
namespace Util {

/** @brief What one ray/volume query found. */
struct RayHit {
	/// @brief True when the ray met the surface within the allowed distance.
	bool hit = false;
	/// @brief Distance along the ray, in units of `|direction|`; zero when there is no hit.
	float distance = 0.0f;
	/// @brief World-space point of the hit; the ray origin when there is none.
	glm::vec3 point { 0.0f };
	/// @brief Outward surface normal at the hit; zero when there is none.
	glm::vec3 normal { 0.0f };
};

/**
 * @brief A parametric half-line: `origin + t * direction`, `t >= 0`.
 *
 * The default is a ray looking down `-z` from the origin, which is the canonical camera's forward
 * direction - so a default-constructed ray is a usable "nothing aimed at anything yet" value.
 */
struct Ray {
	/// @brief Start of the ray, world space.
	glm::vec3 origin { 0.0f };
	/// @brief Direction of travel; need not be unit length.
	glm::vec3 direction { 0.0f, 0.0f, -1.0f };

	/** @brief The point at parameter @p t; `t` is not clamped. */
	[[nodiscard]] glm::vec3 pointAt(float t) const noexcept { return origin + direction * t; }

	/**
	 * @brief The direction as a unit vector.
	 * @return The normalised direction, or `(0, 0, -1)` for a degenerate ray.
	 */
	[[nodiscard]] glm::vec3 unitDirection() const noexcept
	{
		const float length = glm::length(direction);
		return length > 1e-20f ? direction / length : glm::vec3(0.0f, 0.0f, -1.0f);
	}

	/** @brief True when the direction has no usable length. */
	[[nodiscard]] bool isDegenerate() const noexcept
	{
		return glm::dot(direction, direction) <= 1e-20f;
	}
};

/**
 * @brief The slab test: does @p ray meet @p box?
 * @param ray Ray to cast.
 * @param box Box to test; an empty box never intersects.
 * @param nearDistance Optional out-parameter: entry distance (0 when the origin is inside).
 * @param farDistance Optional out-parameter: exit distance.
 * @return True when some `t >= 0` places the ray inside the box.
 *
 * The parametric test, with the division handled by treating a zero direction component as "always
 * inside that slab" rather than by special-casing each axis: `1/0 = inf` and the min/max of the
 * resulting half-open interval is the correct answer, including the axis-aligned cases a caller
 * hits constantly.
 */
[[nodiscard]] inline bool intersects(const Ray& ray, const Aabb& box, float* nearDistance = nullptr,
									 float* farDistance = nullptr) noexcept
{
	if (nearDistance != nullptr) {
		*nearDistance = 0.0f;
	}
	if (farDistance != nullptr) {
		*farDistance = 0.0f;
	}
	if (box.isEmpty() || ray.isDegenerate()) {
		return false;
	}
	float enter = 0.0f;
	float exit = std::numeric_limits<float>::infinity();
	for (int axis = 0; axis < 3; ++axis) {
		const float direction = ray.direction[axis];
		const float origin = ray.origin[axis];
		if (std::abs(direction) < 1e-20f) {
			// Parallel to this pair of planes: either inside the slab for every t, or never.
			if (origin < box.minimum[axis] || origin > box.maximum[axis]) {
				return false;
			}
			continue;
		}
		const float inverse = 1.0f / direction;
		float near = (box.minimum[axis] - origin) * inverse;
		float far = (box.maximum[axis] - origin) * inverse;
		if (near > far) {
			std::swap(near, far);
		}
		enter = std::max(enter, near);
		exit = std::min(exit, far);
		if (enter > exit) {
			return false;
		}
	}
	if (nearDistance != nullptr) {
		*nearDistance = enter;
	}
	if (farDistance != nullptr) {
		*farDistance = exit;
	}
	return true;
}

/**
 * @brief Casts a ray at a box and reports the entry point and its face normal.
 * @param ray Ray to cast.
 * @param box Box to test.
 * @param maxDistance Longest distance that still counts; the default is unbounded.
 * @return The hit; `hit` is false when the ray misses, is degenerate, or the entry is too far.
 *
 * The normal is the box face the ray entered through - the axis whose slab set the entry distance -
 * which is what a picking outline or an editor gizmo needs. A ray that starts inside reports the
 * origin, a distance of zero, and the axis-aligned normal of the nearest face.
 */
[[nodiscard]] inline RayHit intersect(const Ray& ray, const Aabb& box,
									  float maxDistance = std::numeric_limits<float>::infinity()) noexcept
{
	RayHit result;
	result.point = ray.origin;
	float enter = 0.0f;
	float exit = 0.0f;
	if (!intersects(ray, box, &enter, &exit) || enter > maxDistance) {
		return result;
	}
	result.hit = true;
	result.distance = enter;
	result.point = ray.pointAt(enter);
	// The entry axis is the one whose slab set the bound; a point inside is reported against the
	// nearest face so that the normal is never zero.
	const glm::vec3 offset = result.point - box.centre();
	const glm::vec3 half = (box.maximum - box.minimum) * 0.5f;
	int axis = 0;
	float best = std::abs(std::abs(offset.x) - half.x);
	if (std::abs(std::abs(offset.y) - half.y) < best) {
		axis = 1;
		best = std::abs(std::abs(offset.y) - half.y);
	}
	if (std::abs(std::abs(offset.z) - half.z) < best) {
		axis = 2;
	}
	result.normal = glm::vec3(0.0f);
	result.normal[axis] = offset[axis] >= 0.0f ? 1.0f : -1.0f;
	return result;
}

/**
 * @brief Casts a ray at a sphere and reports the nearest forward entry point.
 * @param ray Ray to cast.
 * @param sphere Sphere to test; a negative radius never intersects.
 * @param maxDistance Longest distance that still counts.
 * @return The hit, with the outward normal `(point - centre) / radius`.
 *
 * The closed-form quadratic, with the "origin inside" case reported as a zero-distance hit whose
 * normal points outwards from the centre - the answer an editor's click-through needs, and the
 * reason this is not simply the smaller root.
 */
[[nodiscard]] inline RayHit intersect(const Ray& ray, const Sphere& sphere,
									  float maxDistance = std::numeric_limits<float>::infinity()) noexcept
{
	RayHit result;
	result.point = ray.origin;
	if (sphere.isEmpty() || ray.isDegenerate()) {
		return result;
	}
	const glm::vec3 offset = ray.origin - sphere.centre;
	const float a = glm::dot(ray.direction, ray.direction);
	const float b = 2.0f * glm::dot(offset, ray.direction);
	const float c = glm::dot(offset, offset) - sphere.radius * sphere.radius;
	const float discriminant = b * b - 4.0f * a * c;
	if (discriminant < 0.0f) {
		return result;
	}
	const float root = std::sqrt(discriminant);
	const float first = (-b - root) / (2.0f * a);
	const float second = (-b + root) / (2.0f * a);
	float distance = 0.0f;
	if (first >= 0.0f) {
		distance = first;
	} else if (second >= 0.0f) {
		// The origin is inside: report the origin itself, not a point behind it.
		distance = 0.0f;
	} else {
		return result;
	}
	if (distance > maxDistance) {
		return result;
	}
	result.hit = true;
	result.distance = distance;
	result.point = ray.pointAt(distance);
	const glm::vec3 normal = result.point - sphere.centre;
	const float length = glm::length(normal);
	result.normal = length > 1e-20f ? normal / length : glm::vec3(0.0f, 1.0f, 0.0f);
	return result;
}

/** @brief What one ray/triangle query found, including barycentric coordinates. */
struct TriangleRayHit {
	/// @brief True when the ray met the triangle within the allowed distance.
	bool hit = false;
	/// @brief Distance along the ray, in units of `|direction|`; zero when there is no hit.
	float distance = 0.0f;
	/// @brief Barycentric coordinate weighting vertex `v1`.
	float u = 0.0f;
	/// @brief Barycentric coordinate weighting vertex `v2` (`w = 1 - u - v` weights `v0`).
	float v = 0.0f;
	/// @brief World-space intersection point; the ray origin when there is none.
	glm::vec3 point { 0.0f };
	/// @brief Counter-clockwise unit geometric face normal; zero when there is no hit.
	glm::vec3 normal { 0.0f };
	/// @brief True when the ray struck the positive (counter-clockwise) side of the triangle.
	bool frontFace = true;
};

/**
 * @brief Casts a ray at a triangle using the Möller–Trumbore algorithm.
 * @param ray Ray to cast.
 * @param v0 First triangle vertex.
 * @param v1 Second triangle vertex.
 * @param v2 Third triangle vertex.
 * @param doubleSided When false, back-facing triangles (negative determinant) are culled.
 * @param maxDistance Longest distance that still counts; the default is unbounded.
 * @return Hit record with barycentric coordinates `(u, v)` and the CCW geometric normal.
 */
[[nodiscard]] inline TriangleRayHit intersectTriangle(
	const Ray& ray, const glm::vec3& v0, const glm::vec3& v1, const glm::vec3& v2,
	bool doubleSided = true,
	float maxDistance = std::numeric_limits<float>::infinity()) noexcept
{
	TriangleRayHit result;
	result.point = ray.origin;
	if (ray.isDegenerate()) {
		return result;
	}
	constexpr float kEps = 1.0e-12f;
	const glm::vec3 e1 = v1 - v0;
	const glm::vec3 e2 = v2 - v0;
	const glm::vec3 pvec = glm::cross(ray.direction, e2);
	const float det = glm::dot(e1, pvec);
	if (std::abs(det) < kEps) {
		return result;
	}
	if (!doubleSided && det < 0.0f) {
		return result;
	}
	const float invDet = 1.0f / det;
	const glm::vec3 tvec = ray.origin - v0;
	const float u = glm::dot(tvec, pvec) * invDet;
	if (u < 0.0f || u > 1.0f) {
		return result;
	}
	const glm::vec3 qvec = glm::cross(tvec, e1);
	const float v = glm::dot(ray.direction, qvec) * invDet;
	if (v < 0.0f || u + v > 1.0f) {
		return result;
	}
	const float t = glm::dot(e2, qvec) * invDet;
	if (t < 0.0f || t > maxDistance) {
		return result;
	}
	result.hit = true;
	result.distance = t;
	result.u = u;
	result.v = v;
	result.point = ray.pointAt(t);
	result.frontFace = det > 0.0f;
	const glm::vec3 faceNormal = glm::cross(e1, e2);
	const float normalLength = glm::length(faceNormal);
	result.normal = normalLength > 1.0e-20f ? faceNormal / normalLength : glm::vec3(0.0f, 1.0f, 0.0f);
	return result;
}

/**
 * @brief Casts a ray at an oriented bounding box by transforming into the box's local frame.
 * @param ray Ray to cast.
 * @param box Oriented bounding box; an empty box never intersects.
 * @param maxDistance Longest distance that still counts; the default is unbounded.
 * @return The hit in world space, with the outward normal of the struck face.
 */
[[nodiscard]] inline RayHit intersect(
	const Ray& ray, const Obb& box,
	float maxDistance = std::numeric_limits<float>::infinity()) noexcept
{
	RayHit result;
	result.point = ray.origin;
	if (box.isEmpty() || ray.isDegenerate()) {
		return result;
	}
	const glm::mat3 invAxes = glm::transpose(box.axes);
	const Ray localRay { invAxes * (ray.origin - box.centre), invAxes * ray.direction };
	const Aabb localBox { -box.halfExtent, box.halfExtent };
	const RayHit localHit = intersect(localRay, localBox, maxDistance);
	if (!localHit.hit) {
		return result;
	}
	result.hit = true;
	result.distance = localHit.distance;
	result.point = box.centre + box.axes * localHit.point;
	const glm::vec3 worldNormal = box.axes * localHit.normal;
	const float normalLength = glm::length(worldNormal);
	result.normal = normalLength > 1.0e-20f ? worldNormal / normalLength : glm::vec3(0.0f, 1.0f, 0.0f);
	return result;
}

/**
 * @brief Casts a ray at a capsule and reports the nearest forward entry point.
 * @param ray Ray to cast.
 * @param capsule Capsule to test; an empty capsule never intersects.
 * @param maxDistance Longest distance that still counts; the default is unbounded.
 * @return The hit with outward unit normal; origin inside reports distance zero.
 */
[[nodiscard]] inline RayHit intersect(
	const Ray& ray, const Capsule& capsule,
	float maxDistance = std::numeric_limits<float>::infinity()) noexcept
{
	RayHit result;
	result.point = ray.origin;
	if (capsule.isEmpty() || ray.isDegenerate()) {
		return result;
	}
	const glm::vec3 seg = capsule.end - capsule.start;
	const float segLenSq = glm::dot(seg, seg);
	if (segLenSq <= 1.0e-20f) {
		return intersect(ray, Sphere { capsule.start, capsule.radius }, maxDistance);
	}
	if (capsule.contains(ray.origin)) {
		result.hit = true;
		result.distance = 0.0f;
		result.point = ray.origin;
		const glm::vec3 spine = closestPointOnSegment(capsule.start, capsule.end, ray.origin);
		const glm::vec3 out = ray.origin - spine;
		const float outLen = glm::length(out);
		result.normal = outLen > 1.0e-20f ? out / outLen : glm::vec3(0.0f, 1.0f, 0.0f);
		return result;
	}

	const float segLen = std::sqrt(segLenSq);
	const glm::vec3 axis = seg / segLen;
	bool found = false;
	float bestT = maxDistance;
	glm::vec3 bestNormal { 0.0f, 1.0f, 0.0f };

	// Finite cylinder body test: project ray origin offset and direction perpendicular to axis.
	const glm::vec3 m = ray.origin - capsule.start;
	const float dDotA = glm::dot(ray.direction, axis);
	const float mDotA = glm::dot(m, axis);
	const glm::vec3 dPerp = ray.direction - axis * dDotA;
	const glm::vec3 mPerp = m - axis * mDotA;
	const float a = glm::dot(dPerp, dPerp);
	const float b = 2.0f * glm::dot(mPerp, dPerp);
	const float c = glm::dot(mPerp, mPerp) - capsule.radius * capsule.radius;
	if (a > 1.0e-20f) {
		const float disc = b * b - 4.0f * a * c;
		if (disc >= 0.0f) {
			const float root = std::sqrt(disc);
			const float t = (-b - root) / (2.0f * a);
			if (t >= 0.0f && t <= bestT) {
				const float proj = mDotA + t * dDotA;
				if (proj >= 0.0f && proj <= segLen) {
					const glm::vec3 hitPoint = ray.pointAt(t);
					const glm::vec3 spinePoint = capsule.start + axis * proj;
					const glm::vec3 out = hitPoint - spinePoint;
					const float outLen = glm::length(out);
					bestT = t;
					bestNormal = outLen > 1.0e-20f ? out / outLen : glm::vec3(0.0f, 1.0f, 0.0f);
					found = true;
				}
			}
		}
	}

	// Hemispherical end caps.
	for (const glm::vec3& capCentre : { capsule.start, capsule.end }) {
		const RayHit capHit = intersect(ray, Sphere { capCentre, capsule.radius }, bestT);
		if (capHit.hit && (!found || capHit.distance < bestT)) {
			bestT = capHit.distance;
			bestNormal = capHit.normal;
			found = true;
		}
	}

	if (!found) {
		return result;
	}
	result.hit = true;
	result.distance = bestT;
	result.point = ray.pointAt(bestT);
	result.normal = bestNormal;
	return result;
}

} // namespace Util
} // namespace Elv

#endif // ELVRAY_HPP

