#ifndef ELVFRUSTUM_HPP
#define ELVFRUSTUM_HPP
/**
 * @file ElvFrustum.hpp
 * @brief Frustum-plane extraction, the three-state box/sphere tests, and the generic culler.
 *
 * A culling pass needs exactly two things: six planes in world space and a cheap verdict per
 * candidate. It does **not** need to know how the candidates were stored - a BSP leaf, a
 * sector, a chunk of a voxel world, a skinned mesh or a single billboard are all "something
 * with bounds" to this file. That is why `cullByFrustum` is a template over the volume
 * type and finds `classify(frustum, volume)` by argument-dependent lookup: a game type opts
 * in by declaring its own overload next to itself, and the same culler and the same frustum
 * serve it without an adapter class or a virtual call.
 *
 * @section elv_frustum_depth Clip-space depth
 *
 * Six planes come out of a view-projection matrix by adding and subtracting its rows
 * (Gribb-Hartmann), and the **near/far pair depends on the depth convention**:
 *
 * | Convention | `ClipDepthRange` | Near plane | Far plane |
 * |---|---|---|---|
 * | OpenGL, `z` in `[-1, 1]` | `MinusOneToOne` | `row3 + row2` | `row3 - row2` |
 * | Direct3D/Vulkan-style `[0, 1]` | `ZeroToOne` | `row2` | `row3 - row2` |
 *
 * In the `[0, 1]` case clip `z = 0` *is* the near plane, so only the `z` row takes part;
 * `row3` alone would be the `w = 0` plane through the eye, which keeps geometry the projection
 * clips away.
 *
 * Lotte's canonical 3D space is right-handed, y-up, `[0, 1]` depth, so a Lotte camera passes
 * `ZeroToOne`. Passing the wrong one does not crash: it produces a frustum whose near plane
 * sits at the wrong distance, which reads as "half the level pops at the near plane".
 *
 * @section elv_frustum_conservatism Conservative in the safe direction
 *
 * Every test here errs towards `Visibility::Partial`. A box whose positive vertex is
 * outside a plane is reported outside; otherwise the box is kept whenever *any* part of it
 * may be inside. For frustum or occlusion rejection the safe direction is always "keep it":
 * a false positive costs one draw, a false negative is a hole in the picture.
 *
 * @note The culler is single-threaded and allocation-free. Splitting the candidate list
 *       across threads is a `std::span` split away; nothing here holds global state.
 */
#include <Elvavena/Util/Math/ElvBounds.hpp>
#include <Elvavena/Util/Core/ElvUtilGlobals.hpp>
#include <glm/glm.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace Elv {
namespace Util {

/** @brief Which end of the clip-space depth range is the near plane. */
enum class ClipDepthRange : std::uint8_t {
	MinusOneToOne, ///< OpenGL clip space, `z` in `[-1, 1]`.
	ZeroToOne      ///< Direct3D and Vulkan-style clip space, `z` in `[0, 1]`.
};

/**
 * @brief A view frustum as six inward half-spaces.
 *
 * A default-constructed frustum is *not* a valid volume (every plane has a zero normal);
 * build one with @ref fromViewProjection. That is deliberate: a default frustum classifies
 * every box as `Inside`, which is the safe direction for a culler (a black screen is worse
 * than a slow frame), and @ref isValid is how a caller detects the case.
 */
struct MH_UTIL_API Frustum {
	/// @brief Plane order, which the extraction and the tests both rely on.
	enum Side : std::size_t {
		Left = 0, ///< `x` lower bound.
		Right,    ///< `x` upper bound.
		Bottom,   ///< `y` lower bound.
		Top,      ///< `y` upper bound.
		Near,     ///< Depth lower bound.
		Far,      ///< Depth upper bound.
		SideCount ///< Number of planes.
	};

	/// @brief The six half-spaces, normals pointing inwards.
	std::array<Plane, SideCount> planes {};

	/// @brief Constructs an unset frustum whose planes all have a zero normal.
	Frustum() noexcept { planes.fill(Plane { glm::vec3(0.0f), 0.0f }); }

	/**
	 * @brief Extracts the six planes from a view-projection matrix.
	 * @param viewProjection Combined view and projection matrix.
	 * @param depthRange Depth convention the projection was built for.
	 * @return The normalized frustum.
	 *
	 * Normalizing matters: the sphere test compares `signedDistance` against a radius, and an
	 * unnormalized plane would need the radius scaled by the plane's length instead.
	 */
	[[nodiscard]] static Frustum fromViewProjection(
		const glm::mat4& viewProjection,
		ClipDepthRange depthRange = ClipDepthRange::ZeroToOne) noexcept;

	/**
	 * @brief Reports whether all six planes carry usable normals.
	 * @return False for a default-constructed frustum.
	 */
	[[nodiscard]] bool isValid() const noexcept;

	/**
	 * @brief Classifies an axis-aligned box against the frustum.
	 * @param box Box to test.
	 * @return `Outside` when the box is fully out, `Partial` when it straddles an edge,
	 *         `Inside` when all eight corners are in.
	 */
	[[nodiscard]] Visibility classify(const Aabb& box) const noexcept;

	/**
	 * @brief Classifies a sphere against the frustum.
	 * @param sphere Sphere to test.
	 * @return `Outside` when fully out, `Partial` when it crosses a plane, `Inside` when
	 *         the whole sphere is in.
	 */
	[[nodiscard]] Visibility classify(const Sphere& sphere) const noexcept;

	/**
	 * @brief Reports whether any part of a box may be visible.
	 * @param box Box to test.
	 * @return True unless the box is fully outside.
	 */
	[[nodiscard]] bool intersects(const Aabb& box) const noexcept
	{
		return classify(box) != Visibility::Outside;
	}

	/**
	 * @brief Reports whether any part of a sphere may be visible.
	 * @param sphere Sphere to test.
	 * @return True unless the sphere is fully outside.
	 */
	[[nodiscard]] bool intersects(const Sphere& sphere) const noexcept
	{
		return classify(sphere) != Visibility::Outside;
	}
};

/**
 * @brief Reports whether an axis-aligned box intersects the clip volume, with an optional NDC
 *        margin.
 * @param viewProjection Combined view and projection matrix the GPU will use.
 * @param box World-space box to test.
 * @param ndcMargin Extra NDC extent added on **both sides of x and y** (`0` is the exact clip
 *        volume, `0.2` makes the tested window `-1.2..1.2`); negative values are clamped to zero.
 *        Near and far are never padded: clip `z` is still tested against `[0, 1]` (the `[0, 1]`
 *        depth convention every Lotte projection uses).
 * @return @c true when the box may intersect the padded clip volume.
 *
 * This is the clip-space twin of `Frustum::fromViewProjection`: the plane extraction is the
 * world-space test, this is the test the *compute* culler performs, because a padded NDC window
 * (the vote a GPU-driven scatter/cull uses so a box just off-screen still counts) cannot be
 * expressed by moving perspective planes. The rule is conservative in the safe direction:
 *
 * - a box with a corner behind (or on) the eye plane (`clip.w <= 1e-6`) is **kept**;
 * - a box is outside only when all eight corners are outside the *same* one of the six clip
 *   half-spaces (that is the frustum's separating-plane test, evaluated from the projected
 *   corners rather than from extracted planes).
 *
 * `Lotte/Shaders/clip_volume.hlsl` (`procClipBoxVisible`) transcribes the same rule for the GPU
 * cull, and `UnitTests "[elvavena][frustum]"` pins both the margin and the behind-eye case.
 */
[[nodiscard]] MH_UTIL_API bool clipBoxVisible(const glm::mat4& viewProjection, const Aabb& box,
		float ndcMargin = 0.0f) noexcept;

/**
 * @brief Classifies a box against a frustum (the overload the generic culler finds by ADL).
 * @param frustum Frustum to test against.
 * @param box Box to classify.
 * @return The three-state visibility of @p box.
 */
inline Visibility classify(const Frustum& frustum, const Aabb& box) noexcept
{
	return frustum.classify(box);
}

/**
 * @brief Classifies a sphere against a frustum (the overload the generic culler finds by ADL).
 * @param frustum Frustum to test against.
 * @param sphere Sphere to classify.
 * @return The three-state visibility of @p sphere.
 */
inline Visibility classify(const Frustum& frustum, const Sphere& sphere) noexcept
{
	return frustum.classify(sphere);
}

/**
 * @brief Writes the indices of the volumes that are not fully outside a frustum.
 * @tparam Volume Volume type; `classify(const Frustum&, const Volume&)` must be reachable by
 *         argument-dependent lookup (the two overloads above cover `Aabb` and
 *         `Sphere`; a project type adds its own next to itself).
 * @param frustum Frustum to cull against.
 * @param volumes Candidate volumes, in whatever order the caller stores them.
 * @param visible Destination for the surviving indices; its length caps the result.
 * @return The number of indices written.
 *
 * The output is a list of **indices into @p volumes**, not a copy of the volumes: the caller
 * keeps ownership of its own storage (a mesh array, a sector table, a `std::pmr` arena) and
 * the culler never allocates. When @p visible is shorter than @p volumes the surplus is
 * dropped rather than overrun, so a caller can size it to its draw budget on purpose.
 *
 * `Partial` and `Inside` both count as visible. A caller that wants to skip a second test for
 * a volume fully inside the frustum calls `classify` itself; the common case does not need
 * the distinction and paying for it in the hot loop would be the wrong default.
 */
template <typename Volume>
std::size_t cullByFrustum(const Frustum& frustum, std::span<const Volume> volumes,
						  std::span<std::uint32_t> visible) noexcept
{
	const std::size_t limit = std::min(volumes.size(), visible.size());
	std::size_t count = 0;
	for (std::size_t index = 0; index < limit; ++index) {
		if (classify(frustum, volumes[index]) != Visibility::Outside) {
			visible[count++] = static_cast<std::uint32_t>(index);
		}
	}
	return count;
}

} // namespace Util
} // namespace Elv

#endif // ELVFRUSTUM_HPP