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

} // namespace Util
} // namespace Elv

#endif // ELVBOUNDS_HPP
