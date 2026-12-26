#ifndef ELVBOUNDS_HPP
#define ELVBOUNDS_HPP
/**
 * @file ElvBounds.hpp
 * @brief Axis-aligned boxes, spheres, planes and the three-state visibility vocabulary.
 *
 * Bounds are not a rendering concept, which is why they live in Elvavena and not in Lotte.
 * "Does this box touch that sphere" is asked by frustum culling, by a spatial hash, by a
 * future physics island builder and by a netcode interest query alike, and three subtly
 * different implementations of it is exactly the duplication this tree keeps paying down.
 *
 * The conventions, stated once:
 *
 * - **`Aabb` is two corners and may be empty.** An empty box (any `minimum > maximum`)
 *   intersects nothing, contains nothing and contributes nothing to a union. That is the
 *   useful identity for an accumulator, so `Aabb{}` starts empty rather than at the origin.
 * - **`Sphere` is a centre and a non-negative radius.** A zero radius is a point, not an
 *   empty volume; `isEmpty()` is a negative-radius test so the two stay distinguishable.
 * - **`Plane` stores a unit normal and a signed offset**, so `signedDistance()` is a real
 *   distance in world units. `normalized()` exists because a matrix extraction produces
 *   unnormalized planes and a half-space test only needs the sign.
 * - **`Visibility` is three-state on purpose.** "Outside" culls, "Inside" means the whole
 *   volume is in and a cheaper path may skip per-primitive tests, "Partial" means the
 *   volume straddles an edge. A boolean would throw the third answer away.
 *
 * Everything is `float` and `glm::vec3`: the tree's other geometry helpers already depend on
 * glm, and templating the scalar would push `Aabb<float>` spellings into every caller for no
 * benefit the project has needed.
 *
 * @note This header has no notion of a frustum; see @ref ElvFrustum.hpp for the plane
 *       extraction and the generic culler that consume these types.
 */
#include <Elvavena/Util/Core/ElvUtilGlobals.hpp>
#include <glm/glm.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace Elv {
namespace Util {

/**
 * @brief Three-state answer of an overlap or containment test.
 *
 * The names read from the point of view of the *first* volume: a box against a frustum is
 * `Outside` when no part is inside, `Partial` when it straddles an edge, and `Inside` when
 * the whole box is contained.
 */
enum class Visibility : std::uint8_t {
	Outside, ///< The volumes do not overlap.
	Partial, ///< The volumes overlap without containment.
	Inside   ///< The first volume is fully contained in the second.
};

/**
 * @brief An axis-aligned bounding box.
 *
 * Stored as two corners rather than centre/extent because that is what a builder accumulates:
 * `expandToInclude` a point per vertex, then hand the result to a culler.
 */
struct Aabb {
	/// @brief Corner with the smallest coordinates; `+inf` on a default-constructed box.
	glm::vec3 minimum { std::numeric_limits<float>::infinity() };
	/// @brief Corner with the largest coordinates; `-inf` on a default-constructed box.
	glm::vec3 maximum { -std::numeric_limits<float>::infinity() };

	/**
	 * @brief Reports whether the box holds no volume.
	 * @return True when any axis has `minimum > maximum`.
	 */
	[[nodiscard]] bool isEmpty() const noexcept
	{
		return minimum.x > maximum.x || minimum.y > maximum.y || minimum.z > maximum.z;
	}

	/**
	 * @brief Centre of the box.
	 * @return The midpoint of the two corners; the origin for an empty box.
	 */
	[[nodiscard]] glm::vec3 centre() const noexcept
	{
		return isEmpty() ? glm::vec3(0.0f) : (minimum + maximum) * 0.5f;
	}

	/**
	 * @brief Half the size of the box on every axis.
	 * @return The extent from the centre to a corner; zero for an empty box.
	 */
	[[nodiscard]] glm::vec3 halfExtent() const noexcept
	{
		return isEmpty() ? glm::vec3(0.0f) : (maximum - minimum) * 0.5f;
	}

	/**
	 * @brief Full size of the box on every axis.
	 * @return `maximum - minimum`; zero for an empty box.
	 */
	[[nodiscard]] glm::vec3 size() const noexcept
	{
		return isEmpty() ? glm::vec3(0.0f) : maximum - minimum;
	}

	/**
	 * @brief Volume of the box.
	 * @return The product of the three axis lengths; zero for an empty box.
	 */
	[[nodiscard]] float volume() const noexcept
	{
		if (isEmpty()) return 0.0f;
		const glm::vec3 extent = maximum - minimum;
		return extent.x * extent.y * extent.z;
	}

	/**
	 * @brief The eight corners, indexed by the bit pattern `x`, `y`, `z` (index 0 is `minimum`).
	 * @return The corners, ready for a projection loop.
	 */
	[[nodiscard]] std::array<glm::vec3, 8> corners() const noexcept
	{
		std::array<glm::vec3, 8> result {};
		for (int index = 0; index < 8; ++index) {
			result[std::size_t(index)] = glm::vec3((index & 1) ? maximum.x : minimum.x,
												   (index & 2) ? maximum.y : minimum.y,
												   (index & 4) ? maximum.z : minimum.z);
		}
		return result;
	}

	/**
	 * @brief Point containment, boundary included.
	 * @param point Point in the same space as the box.
	 * @return True when the point is inside or on the boundary.
	 */
	[[nodiscard]] bool contains(const glm::vec3& point) const noexcept
	{
		return !isEmpty() && point.x >= minimum.x && point.x <= maximum.x &&
			   point.y >= minimum.y && point.y <= maximum.y && point.z >= minimum.z &&
			   point.z <= maximum.z;
	}

	/**
	 * @brief Box containment, touching faces included.
	 * @param other Box to test.
	 * @return True when @p other lies entirely inside this box.
	 */
	[[nodiscard]] bool contains(const Aabb& other) const noexcept
	{
		if (isEmpty() || other.isEmpty()) return false;
		return other.minimum.x >= minimum.x && other.maximum.x <= maximum.x &&
			   other.minimum.y >= minimum.y && other.maximum.y <= maximum.y &&
			   other.minimum.z >= minimum.z && other.maximum.z <= maximum.z;
	}

	/**
	 * @brief Grows the box into the smallest box containing both.
	 * @param other Box to include.
	 * @return A reference to this box.
	 */
	Aabb& unionWith(const Aabb& other) noexcept
	{
		if (other.isEmpty()) return *this;
		if (isEmpty()) {
			*this = other;
			return *this;
		}
		minimum = glm::min(minimum, other.minimum);
		maximum = glm::max(maximum, other.maximum);
		return *this;
	}

	/**
	 * @brief Grows the box to include a point.
	 * @param point Point to include.
	 * @return A reference to this box.
	 */
	Aabb& expandToInclude(const glm::vec3& point) noexcept
	{
		minimum = glm::min(minimum, point);
		maximum = glm::max(maximum, point);
		return *this;
	}

	/**
	 * @brief Grows the box by a margin on every axis.
	 * @param margin Distance to add to both sides; negative shrinks and may empty the box.
	 * @return The expanded box.
	 */
	[[nodiscard]] Aabb expanded(float margin) const noexcept
	{
		if (isEmpty()) return *this;
		Aabb result = *this;
		result.minimum -= glm::vec3(margin);
		result.maximum += glm::vec3(margin);
		return result;
	}
};

/**
 * @brief A sphere, for cheap distance tests and for the bounds of a rotated box.
 */
struct Sphere {
	/// @brief Centre in world space.
	glm::vec3 centre { 0.0f };
	/// @brief Radius; negative values are treated as empty by every test.
	float radius = 0.0f;

	/**
	 * @brief Reports whether the sphere holds no volume.
	 * @return True when the radius is negative.
	 */
	[[nodiscard]] bool isEmpty() const noexcept { return radius < 0.0f; }

	/**
	 * @brief Point containment, the surface included.
	 * @param point Point to test.
	 * @return True when the point is inside or on the surface.
	 */
	[[nodiscard]] bool contains(const glm::vec3& point) const noexcept
	{
		const glm::vec3 offset = point - centre;
		return glm::dot(offset, offset) <= radius * radius;
	}

	/**
	 * @brief Grows the radius by a margin.
	 * @param margin Distance to add; negative shrinks.
	 * @return The grown sphere.
	 */
	[[nodiscard]] Sphere expanded(float margin) const noexcept
	{
		return Sphere { centre, radius + margin };
	}

	/**
	 * @brief The smallest axis-aligned box around the sphere.
	 * @return The box, empty for an empty sphere.
	 */
	[[nodiscard]] Aabb bounds() const noexcept
	{
		if (isEmpty()) return Aabb {};
		Aabb result;
		result.minimum = centre - glm::vec3(radius);
		result.maximum = centre + glm::vec3(radius);
		return result;
	}
};

/**
 * @brief A half-space, `normal · p + offset >= 0` inside.
 *
 * A unit normal turns `signedDistance` into a world-space distance, which is what makes the
 * sphere test one comparison per plane.
 */
struct Plane {
	/// @brief Outward normal of the half-space.
	glm::vec3 normal { 0.0f, 1.0f, 0.0f };
	/// @brief Signed offset from the origin along @ref normal.
	float offset = 0.0f;

	/**
	 * @brief Signed distance from a point to the plane.
	 * @param point Point to measure.
	 * @return Positive inside the half-space, negative outside, in world units.
	 */
	[[nodiscard]] float signedDistance(const glm::vec3& point) const noexcept
	{
		return glm::dot(normal, point) + offset;
	}

	/**
	 * @brief Reports whether the plane carries a usable normal.
	 * @return False for a zero or degenerate normal.
	 */
	[[nodiscard]] bool isValid() const noexcept { return glm::dot(normal, normal) > 1.0e-12f; }

	/**
	 * @brief Returns the same plane with a unit normal.
	 * @return The normalized plane; an invalid plane is returned unchanged.
	 * @note Matrix extraction produces unnormalized planes; normalizing is what makes
	 *       `signedDistance` comparable to a sphere radius.
	 */
	[[nodiscard]] Plane normalized() const noexcept
	{
		const float length = glm::length(normal);
		if (!(length > 1.0e-12f)) return *this;
		return Plane { normal / length, offset / length };
	}
};

/**
 * @brief Overlap test of two boxes, touching faces included.
 * @param first First box.
 * @param second Second box.
 * @return True when the boxes share at least one point.
 */
inline bool intersects(const Aabb& first, const Aabb& second) noexcept
{
	if (first.isEmpty() || second.isEmpty()) return false;
	return first.minimum.x <= second.maximum.x && first.maximum.x >= second.minimum.x &&
		   first.minimum.y <= second.maximum.y && first.maximum.y >= second.minimum.y &&
		   first.minimum.z <= second.maximum.z && first.maximum.z >= second.minimum.z;
}

/**
 * @brief Overlap test of two spheres, touching surfaces included.
 * @param first First sphere.
 * @param second Second sphere.
 * @return True when the spheres share at least one point.
 */
inline bool intersects(const Sphere& first, const Sphere& second) noexcept
{
	if (first.isEmpty() || second.isEmpty()) return false;
	const glm::vec3 offset = first.centre - second.centre;
	const float sum = first.radius + second.radius;
	return glm::dot(offset, offset) <= sum * sum;
}

/**
 * @brief Overlap test of a box and a sphere, using the closest point of the box.
 * @param box Box to test.
 * @param sphere Sphere to test.
 * @return True when they share at least one point.
 */
inline bool intersects(const Aabb& box, const Sphere& sphere) noexcept
{
	if (box.isEmpty() || sphere.isEmpty()) return false;
	const glm::vec3 closest = glm::clamp(sphere.centre, box.minimum, box.maximum);
	const glm::vec3 offset = sphere.centre - closest;
	return glm::dot(offset, offset) <= sphere.radius * sphere.radius;
}

/**
 * @brief The point of a box closest to a query point.
 * @param box Box to clamp against; must not be empty.
 * @param point Query point.
 * @return The closest point on or inside the box.
 */
inline glm::vec3 closestPoint(const Aabb& box, const glm::vec3& point) noexcept
{
	return glm::clamp(point, box.minimum, box.maximum);
}

/**
 * @brief Squared distance from a point to a box.
 * @param box Box to measure against; an empty box reports infinity.
 * @param point Query point.
 * @return The squared distance; zero inside the box.
 */
inline float squaredDistance(const Aabb& box, const glm::vec3& point) noexcept
{
	if (box.isEmpty()) return std::numeric_limits<float>::infinity();
	const glm::vec3 offset = point - closestPoint(box, point);
	return glm::dot(offset, offset);
}

/**
 * @brief An oriented bounding box (centre, orthonormal local axes, half-extents).
 *
 * The columns of @ref axes are the local X, Y and Z unit directions in world space.
 * Negative half-extents mark an empty box, matching the identity convention of @ref Aabb
 * and @ref Sphere.
 */
struct Obb {
	/// @brief Centre of the box in world space.
	glm::vec3 centre { 0.0f };
	/// @brief Orthonormal column matrix whose columns are the local X, Y and Z axes.
	glm::mat3 axes { 1.0f };
	/// @brief Half-length along each local axis; any negative component marks the box empty.
	glm::vec3 halfExtent { -1.0f };

	/**
	 * @brief Reports whether the box holds no volume.
	 * @return True when any half-extent component is negative.
	 */
	[[nodiscard]] bool isEmpty() const noexcept
	{
		return halfExtent.x < 0.0f || halfExtent.y < 0.0f || halfExtent.z < 0.0f;
	}

	/**
	 * @brief The eight world-space corners, indexed by the bit pattern `x`, `y`, `z`.
	 * @return The eight corners of the box.
	 */
	[[nodiscard]] std::array<glm::vec3, 8> corners() const noexcept
	{
		std::array<glm::vec3, 8> result {};
		if (isEmpty()) return result;
		for (int index = 0; index < 8; ++index) {
			const float sx = (index & 1) ? halfExtent.x : -halfExtent.x;
			const float sy = (index & 2) ? halfExtent.y : -halfExtent.y;
			const float sz = (index & 4) ? halfExtent.z : -halfExtent.z;
			result[std::size_t(index)] = centre + axes[0] * sx + axes[1] * sy + axes[2] * sz;
		}
		return result;
	}

	/**
	 * @brief Tightest world-space axis-aligned box enclosing this oriented box.
	 * @return The enclosing @ref Aabb, or an empty box when this box is empty.
	 */
	[[nodiscard]] Aabb bounds() const noexcept
	{
		if (isEmpty()) return Aabb {};
		const glm::vec3 worldExtent =
			glm::abs(axes[0]) * halfExtent.x +
			glm::abs(axes[1]) * halfExtent.y +
			glm::abs(axes[2]) * halfExtent.z;
		Aabb result;
		result.minimum = centre - worldExtent;
		result.maximum = centre + worldExtent;
		return result;
	}

	/**
	 * @brief Point containment, boundary included.
	 * @param point Point in world space.
	 * @return True when @p point lies inside or on the surface of the box.
	 */
	[[nodiscard]] bool contains(const glm::vec3& point) const noexcept
	{
		if (isEmpty()) return false;
		const glm::vec3 d = point - centre;
		for (int axis = 0; axis < 3; ++axis) {
			const float projection = glm::dot(d, axes[axis]);
			if (std::abs(projection) > halfExtent[axis]) return false;
		}
		return true;
	}
};

/**
 * @brief Builds an axis-aligned @ref Obb matching @p box.
 * @param box Source axis-aligned box.
 * @return Equivalent @ref Obb; empty when @p box is empty.
 */
[[nodiscard]] inline Obb obbFromAabb(const Aabb& box) noexcept
{
	if (box.isEmpty()) return Obb {};
	return Obb { box.centre(), glm::mat3(1.0f), box.halfExtent() };
}

/**
 * @brief The point on or inside an oriented box closest to @p point.
 * @param box Oriented box to clamp against.
 * @param point Query point in world space.
 * @return The closest point; returns @p point unchanged when @p box is empty.
 */
[[nodiscard]] inline glm::vec3 closestPoint(const Obb& box, const glm::vec3& point) noexcept
{
	if (box.isEmpty()) return point;
	const glm::vec3 d = point - box.centre;
	glm::vec3 result = box.centre;
	for (int axis = 0; axis < 3; ++axis) {
		const float projection = glm::clamp(glm::dot(d, box.axes[axis]), -box.halfExtent[axis],
											box.halfExtent[axis]);
		result += box.axes[axis] * projection;
	}
	return result;
}

/**
 * @brief Squared distance from a point to an oriented box.
 * @param box Oriented box to measure against; an empty box reports infinity.
 * @param point Query point in world space.
 * @return Squared distance; zero inside or on the box.
 */
[[nodiscard]] inline float squaredDistance(const Obb& box, const glm::vec3& point) noexcept
{
	if (box.isEmpty()) return std::numeric_limits<float>::infinity();
	const glm::vec3 offset = point - closestPoint(box, point);
	return glm::dot(offset, offset);
}

/**
 * @brief Overlap test of two oriented boxes using the 15-axis Separating Axis Theorem.
 * @param first First oriented box.
 * @param second Second oriented box.
 * @return True when the boxes share at least one point (touching faces included).
 */
[[nodiscard]] inline bool intersects(const Obb& first, const Obb& second) noexcept
{
	if (first.isEmpty() || second.isEmpty()) return false;

	constexpr float kAxisEpsilon = 1.0e-6f;
	float r[3][3] {};
	float absR[3][3] {};
	for (int i = 0; i < 3; ++i) {
		for (int j = 0; j < 3; ++j) {
			r[i][j] = glm::dot(first.axes[i], second.axes[j]);
			absR[i][j] = std::abs(r[i][j]) + kAxisEpsilon;
		}
	}

	const glm::vec3 tWorld = second.centre - first.centre;
	const float t[3] {
		glm::dot(tWorld, first.axes[0]),
		glm::dot(tWorld, first.axes[1]),
		glm::dot(tWorld, first.axes[2])
	};
	const float a[3] { first.halfExtent.x, first.halfExtent.y, first.halfExtent.z };
	const float b[3] { second.halfExtent.x, second.halfExtent.y, second.halfExtent.z };

	// Axes of first box.
	for (int i = 0; i < 3; ++i) {
		const float ra = a[i];
		const float rb = b[0] * absR[i][0] + b[1] * absR[i][1] + b[2] * absR[i][2];
		if (std::abs(t[i]) > ra + rb) return false;
	}
	// Axes of second box.
	for (int j = 0; j < 3; ++j) {
		const float ra = a[0] * absR[0][j] + a[1] * absR[1][j] + a[2] * absR[2][j];
		const float rb = b[j];
		const float proj = std::abs(t[0] * r[0][j] + t[1] * r[1][j] + t[2] * r[2][j]);
		if (proj > ra + rb) return false;
	}
	// Cross-product axes A[i] x B[j].
	const auto testCross = [&](int i, int j, float dist, float ra, float rb) {
		(void)i;
		(void)j;
		return dist <= ra + rb;
	};
	if (!testCross(0, 0, std::abs(t[2] * r[1][0] - t[1] * r[2][0]),
				   a[1] * absR[2][0] + a[2] * absR[1][0],
				   b[1] * absR[0][2] + b[2] * absR[0][1])) return false;
	if (!testCross(0, 1, std::abs(t[2] * r[1][1] - t[1] * r[2][1]),
				   a[1] * absR[2][1] + a[2] * absR[1][1],
				   b[0] * absR[0][2] + b[2] * absR[0][0])) return false;
	if (!testCross(0, 2, std::abs(t[2] * r[1][2] - t[1] * r[2][2]),
				   a[1] * absR[2][2] + a[2] * absR[1][2],
				   b[0] * absR[0][1] + b[1] * absR[0][0])) return false;

	if (!testCross(1, 0, std::abs(t[0] * r[2][0] - t[2] * r[0][0]),
				   a[0] * absR[2][0] + a[2] * absR[0][0],
				   b[1] * absR[1][2] + b[2] * absR[1][1])) return false;
	if (!testCross(1, 1, std::abs(t[0] * r[2][1] - t[2] * r[0][1]),
				   a[0] * absR[2][1] + a[2] * absR[0][1],
				   b[0] * absR[1][2] + b[2] * absR[1][0])) return false;
	if (!testCross(1, 2, std::abs(t[0] * r[2][2] - t[2] * r[0][2]),
				   a[0] * absR[2][2] + a[2] * absR[0][2],
				   b[0] * absR[1][1] + b[1] * absR[1][0])) return false;

	if (!testCross(2, 0, std::abs(t[1] * r[0][0] - t[0] * r[1][0]),
				   a[0] * absR[1][0] + a[1] * absR[0][0],
				   b[1] * absR[2][2] + b[2] * absR[2][1])) return false;
	if (!testCross(2, 1, std::abs(t[1] * r[0][1] - t[0] * r[1][1]),
				   a[0] * absR[1][1] + a[1] * absR[0][1],
				   b[0] * absR[2][2] + b[2] * absR[2][0])) return false;
	if (!testCross(2, 2, std::abs(t[1] * r[0][2] - t[0] * r[1][2]),
				   a[0] * absR[1][2] + a[1] * absR[0][2],
				   b[0] * absR[2][1] + b[1] * absR[2][0])) return false;

	return true;
}

/**
 * @brief Overlap test of an oriented box and an axis-aligned box.
 * @param obb Oriented box.
 * @param box Axis-aligned box.
 * @return True when they share at least one point.
 */
[[nodiscard]] inline bool intersects(const Obb& obb, const Aabb& box) noexcept
{
	return intersects(obb, obbFromAabb(box));
}

/**
 * @brief Overlap test of an oriented box and a sphere.
 * @param obb Oriented box.
 * @param sphere Sphere.
 * @return True when they share at least one point.
 */
[[nodiscard]] inline bool intersects(const Obb& obb, const Sphere& sphere) noexcept
{
	if (obb.isEmpty() || sphere.isEmpty()) return false;
	return squaredDistance(obb, sphere.centre) <= sphere.radius * sphere.radius;
}

/**
 * @brief Closest point on the closed line segment `[a, b]` to @p point.
 * @param a First endpoint.
 * @param b Second endpoint.
 * @param point Query point.
 * @return Clamped projection onto `[a, b]`; returns @p a when the segment is degenerate.
 */
[[nodiscard]] inline glm::vec3 closestPointOnSegment(const glm::vec3& a, const glm::vec3& b,
													 const glm::vec3& point) noexcept
{
	const glm::vec3 ab = b - a;
	const float denom = glm::dot(ab, ab);
	if (!(denom > 1.0e-20f)) return a;
	const float t = glm::clamp(glm::dot(point - a, ab) / denom, 0.0f, 1.0f);
	return a + ab * t;
}

/**
 * @brief Minimum squared distance between closed segments `[a0, a1]` and `[b0, b1]`.
 * @param a0 Start of first segment.
 * @param a1 End of first segment.
 * @param b0 Start of second segment.
 * @param b1 End of second segment.
 * @return Squared Euclidean distance between the closest pair of points.
 */
[[nodiscard]] inline float segmentSegmentSquaredDistance(const glm::vec3& a0, const glm::vec3& a1,
														 const glm::vec3& b0,
														 const glm::vec3& b1) noexcept
{
	constexpr float kEps = 1.0e-12f;
	const glm::vec3 d1 = a1 - a0;
	const glm::vec3 d2 = b1 - b0;
	const glm::vec3 r = a0 - b0;
	const float a = glm::dot(d1, d1);
	const float e = glm::dot(d2, d2);
	const float f = glm::dot(d2, r);
	float s = 0.0f;
	float t = 0.0f;

	if (a <= kEps && e <= kEps) {
		return glm::dot(r, r);
	}
	if (a <= kEps) {
		t = glm::clamp(f / e, 0.0f, 1.0f);
	} else {
		const float c = glm::dot(d1, r);
		if (e <= kEps) {
			s = glm::clamp(-c / a, 0.0f, 1.0f);
		} else {
			const float b = glm::dot(d1, d2);
			const float denom = a * e - b * b;
			if (denom > kEps) {
				s = glm::clamp((b * f - c * e) / denom, 0.0f, 1.0f);
			} else {
				s = 0.0f;
			}
			t = (b * s + f) / e;
			if (t < 0.0f) {
				t = 0.0f;
				s = glm::clamp(-c / a, 0.0f, 1.0f);
			} else if (t > 1.0f) {
				t = 1.0f;
				s = glm::clamp((b - c) / a, 0.0f, 1.0f);
			}
		}
	}
	const glm::vec3 c1 = a0 + d1 * s;
	const glm::vec3 c2 = b0 + d2 * t;
	const glm::vec3 diff = c1 - c2;
	return glm::dot(diff, diff);
}

/**
 * @brief A capsule (swept sphere along a closed line segment).
 *
 * A negative radius marks the capsule empty, matching @ref Sphere; a zero radius reduces
 * to the line segment `[start, end]`, and `start == end` reduces to a sphere.
 */
struct Capsule {
	/// @brief First endpoint of the central segment in world space.
	glm::vec3 start { 0.0f };
	/// @brief Second endpoint of the central segment in world space.
	glm::vec3 end { 0.0f };
	/// @brief Radius around the central segment; negative values mark the capsule empty.
	float radius = -1.0f;

	/**
	 * @brief Reports whether the capsule holds no volume.
	 * @return True when @ref radius is negative.
	 */
	[[nodiscard]] bool isEmpty() const noexcept { return radius < 0.0f; }

	/**
	 * @brief Tightest axis-aligned box enclosing the capsule.
	 * @return The enclosing @ref Aabb, or an empty box when empty.
	 */
	[[nodiscard]] Aabb bounds() const noexcept
	{
		if (isEmpty()) return Aabb {};
		Aabb result;
		result.minimum = glm::min(start, end) - glm::vec3(radius);
		result.maximum = glm::max(start, end) + glm::vec3(radius);
		return result;
	}

	/**
	 * @brief Point containment, boundary included.
	 * @param point Query point in world space.
	 * @return True when @p point lies inside or on the capsule.
	 */
	[[nodiscard]] bool contains(const glm::vec3& point) const noexcept
	{
		if (isEmpty()) return false;
		const glm::vec3 closest = closestPointOnSegment(start, end, point);
		const glm::vec3 offset = point - closest;
		return glm::dot(offset, offset) <= radius * radius;
	}
};

/**
 * @brief Closest point on or inside a capsule to @p point.
 * @param capsule Capsule to query.
 * @param point Query point in world space.
 * @return The closest point; returns @p point unchanged when @p capsule is empty.
 */
[[nodiscard]] inline glm::vec3 closestPoint(const Capsule& capsule, const glm::vec3& point) noexcept
{
	if (capsule.isEmpty()) return point;
	const glm::vec3 spine = closestPointOnSegment(capsule.start, capsule.end, point);
	const glm::vec3 offset = point - spine;
	const float distSq = glm::dot(offset, offset);
	if (distSq <= capsule.radius * capsule.radius) return point;
	const float dist = std::sqrt(distSq);
	return spine + offset * (capsule.radius / dist);
}

/**
 * @brief Squared distance from @p point to the capsule surface.
 * @param capsule Capsule to measure against; an empty capsule reports infinity.
 * @param point Query point in world space.
 * @return Squared distance; zero inside or on the capsule.
 */
[[nodiscard]] inline float squaredDistance(const Capsule& capsule, const glm::vec3& point) noexcept
{
	if (capsule.isEmpty()) return std::numeric_limits<float>::infinity();
	const glm::vec3 spine = closestPointOnSegment(capsule.start, capsule.end, point);
	const float dist = glm::length(point - spine) - capsule.radius;
	return dist > 0.0f ? dist * dist : 0.0f;
}

/**
 * @brief Overlap test of two capsules.
 * @param first First capsule.
 * @param second Second capsule.
 * @return True when they share at least one point.
 */
[[nodiscard]] inline bool intersects(const Capsule& first, const Capsule& second) noexcept
{
	if (first.isEmpty() || second.isEmpty()) return false;
	const float sum = first.radius + second.radius;
	return segmentSegmentSquaredDistance(first.start, first.end, second.start, second.end) <=
		   sum * sum;
}

/**
 * @brief Overlap test of a capsule and a sphere.
 * @param capsule Capsule to test.
 * @param sphere Sphere to test.
 * @return True when they share at least one point.
 */
[[nodiscard]] inline bool intersects(const Capsule& capsule, const Sphere& sphere) noexcept
{
	if (capsule.isEmpty() || sphere.isEmpty()) return false;
	const glm::vec3 spine = closestPointOnSegment(capsule.start, capsule.end, sphere.centre);
	const glm::vec3 offset = sphere.centre - spine;
	const float sum = capsule.radius + sphere.radius;
	return glm::dot(offset, offset) <= sum * sum;
}

/**
 * @brief Exact overlap test of a capsule and an axis-aligned box.
 * @param capsule Capsule to test.
 * @param box Axis-aligned box to test.
 * @return True when they share at least one point.
 *
 * `squaredDistance(box, lerp(start, end, t))` is a piecewise-quadratic convex function on
 * `[0, 1]` whose pieces are separated by the six box-face plane crossings. Evaluating the
 * breakpoints and each piece's unconstrained minimizer yields the exact minimum distance in
 * closed form without iterative sampling.
 */
[[nodiscard]] inline bool intersects(const Capsule& capsule, const Aabb& box) noexcept
{
	if (capsule.isEmpty() || box.isEmpty()) return false;
	const float radiusSq = capsule.radius * capsule.radius;
	const glm::vec3 d = capsule.end - capsule.start;

	// Fast check for endpoints and midpoint inside the expanded box.
	if (squaredDistance(box, capsule.start) <= radiusSq ||
		squaredDistance(box, capsule.end) <= radiusSq) {
		return true;
	}

	// Collect t breakpoints in [0, 1] where the segment crosses the six slab planes.
	std::array<float, 8> breaks {};
	std::size_t count = 0;
	breaks[count++] = 0.0f;
	breaks[count++] = 1.0f;
	for (int axis = 0; axis < 3; ++axis) {
		if (std::abs(d[axis]) <= 1.0e-12f) continue;
		const float inv = 1.0f / d[axis];
		const float t0 = (box.minimum[axis] - capsule.start[axis]) * inv;
		const float t1 = (box.maximum[axis] - capsule.start[axis]) * inv;
		if (t0 > 0.0f && t0 < 1.0f) breaks[count++] = t0;
		if (t1 > 0.0f && t1 < 1.0f) breaks[count++] = t1;
	}
	std::sort(breaks.begin(), breaks.begin() + std::ptrdiff_t(count));

	// Check each breakpoint and the exact quadratic minimum inside each sub-interval.
	for (std::size_t i = 0; i < count; ++i) {
		if (squaredDistance(box, capsule.start + d * breaks[i]) <= radiusSq) return true;
		if (i + 1 >= count) continue;
		const float lo = breaks[i];
		const float hi = breaks[i + 1];
		if (hi - lo <= 1.0e-12f) continue;
		const glm::vec3 mid = capsule.start + d * ((lo + hi) * 0.5f);
		float num = 0.0f;
		float den = 0.0f;
		for (int axis = 0; axis < 3; ++axis) {
			float bound = 0.0f;
			if (mid[axis] < box.minimum[axis]) {
				bound = box.minimum[axis];
			} else if (mid[axis] > box.maximum[axis]) {
				bound = box.maximum[axis];
			} else {
				continue;
			}
			num += (bound - capsule.start[axis]) * d[axis];
			den += d[axis] * d[axis];
		}
		if (den > 1.0e-12f) {
			const float tStar = glm::clamp(num / den, lo, hi);
			if (squaredDistance(box, capsule.start + d * tStar) <= radiusSq) return true;
		}
	}
	return false;
}

} // namespace Util
} // namespace Elv

#endif // ELVBOUNDS_HPP
