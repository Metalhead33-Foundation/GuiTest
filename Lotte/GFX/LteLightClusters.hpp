#ifndef LTELIGHTCLUSTERS_HPP
#define LTELIGHTCLUSTERS_HPP
/**
 * @file LteLightClusters.hpp
 * @brief CPU reference of the clustered light assignment salvaged from `Buzhum/Unreal/light.cpp`.
 *
 * The legacy file was a twenty-line scatter loop inside an Unreal project: for every light,
 * project its bounds through the camera frustum into the tile grid, cull what falls outside,
 * and append the light index to every tile it covers. That is the whole of clustered forward
 * lighting's assignment pass, and it is worth keeping because it is *cheap* - one pass over
 * the lights, not one pass over every (cluster, light) pair.
 *
 * This port keeps the algorithm and fixes the four things that made the original unsafe:
 *
 * - **Clip-space Z had no convention.** The legacy loop was correct only because Unreal
 *   hands out zero-to-one depth and the tile grid happened to match; Vulkan and OpenGL both
 *   use minus-one-to-one. `ClusterGrid::depthRange` makes the choice explicit, and the
 *   range mapping honours it.
 * - **The end index was both `floor`ed and clamped inclusively.** `floor` for a start is
 *   right (a partial cell belongs to the cell it starts in), but `floor` for an end drops the
 *   cell the box actually reaches into. Here starts are floored, ends are ceiled, and the
 *   range is half-open, so `[begin, end)` cannot double-count a cell or lose one.
 * - **Capacity overflow overwrote a light.** `indices[cluster * perCell + count % perCell]`
 *   is a ring buffer, while the count the shader reads kept growing past `perCell`; a shader
 *   that trusted the count indexed out of bounds. `ClusterLightLists` caps the count at
 *   the capacity and reports the drops separately.
 * - **A box crossing the eye plane disappeared.** Projection divides by `w`, which is zero at
 *   the eye; the legacy code did not test for it. `ClipBounds::unbounded` reports that
 *   case, and the range mapping turns it into the full grid, which is conservative and always
 *   correct.
 *
 * The GPU half of the same algorithm is a compute shader: the canonical authoring source and
 * its CPU/GPU correspondence are recorded in `docs/graphics/CLUSTERED_LIGHTS.md`, and the WGSL
 * asset `UnitTests/shaders/light_cluster.comp.wgsl` is compiled and cross-compiled by the test
 * suite. This header is the reference implementation the shader is checked against.
 *
 * @note The per-cluster light order is not part of the contract. The CPU pass appends in light
 *       order, a GPU scatter appends in completion order, and a renderer must therefore treat
 *       a cluster's list as a set. Determinism *is* promised for the set and for the counts.
 */
#include <Lotte/LotteLib.hpp>
#include <Elvavena/Util/ElvFrustum.hpp>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>
#include <glm/glm.hpp>
namespace Lotte {
namespace Gfx {

/**
 * @brief An axis-aligned light volume in world space.
 *
 * A point light uses the cube around its position; a spot light uses the box of its cone; a
 * directional light is not clustered at all (it belongs to every cell, so a renderer keeps it
 * in a separate list).
 */
struct LightBounds {
	glm::vec3 minimum { 0.0f }; ///< Corner with the smallest coordinates.
	glm::vec3 maximum { 0.0f }; ///< Corner with the largest coordinates.
};

/**
 * @brief Which depth convention the projection matrix uses.
 *
 * The enum itself lives in Elvavena (`Elv::Util::ClipDepthRange`) because the frustum
 * extraction needs the same answer and two enums with the same two enumerators is how a
 * driver bug gets written twice. This alias keeps the existing spelling in this namespace.
 */
using ClipDepthRange = Elv::Util::ClipDepthRange;

/**
 * @brief The cluster grid's dimensions and depth convention.
 *
 * The grid is a regular lattice over the clip volume: `x` and `y` across the screen and `z`
 * along the view direction. Equal-sized cells in normalized device coordinates are *not*
 * equal-sized in world space (which is why production renderers use logarithmic slices), but
 * the assignment math is identical, so this port keeps the simple grid and documents the
 * trade-off rather than pretending it does not exist.
 */
struct ClusterGrid {
	std::uint32_t x = 16; ///< Cells across the screen; must be non-zero.
	std::uint32_t y = 8;  ///< Cells down the screen; must be non-zero.
	std::uint32_t z = 24; ///< Cells along the view direction; must be non-zero.
	ClipDepthRange depthRange = ClipDepthRange::MinusOneToOne; ///< Depth convention of the grid.

	/**
	 * @brief Number of cells in the grid.
	 * @return `x * y * z`.
	 */
	[[nodiscard]] std::size_t clusterCount() const noexcept
	{
		return std::size_t(x) * y * z;
	}
};

/**
 * @brief A light's bounds after projection into clip space.
 *
 * `unbounded` marks a volume that crosses the eye plane, where the projected extent is
 * infinite; the range mapping turns it into the whole grid instead of inventing numbers.
 */
struct ClipBounds {
	glm::vec3 minimum { 0.0f }; ///< Smallest projected `(x, y, z)`.
	glm::vec3 maximum { 0.0f }; ///< Largest projected `(x, y, z)`.
	bool unbounded = false;     ///< True when the volume crosses the eye plane.
};

/**
 * @brief Half-open cluster index range covered by one light.
 *
 * Every `*End` is exclusive, so an empty axis satisfies `begin == end`. The mapping from a
 * clip-space box to this range is what the whole pass exists to compute.
 */
struct ClusterRange {
	std::uint32_t xBegin = 0; ///< First covered cell along X.
	std::uint32_t xEnd = 0;   ///< One past the last covered cell along X.
	std::uint32_t yBegin = 0; ///< First covered cell along Y.
	std::uint32_t yEnd = 0;   ///< One past the last covered cell along Y.
	std::uint32_t zBegin = 0; ///< First covered cell along Z.
	std::uint32_t zEnd = 0;   ///< One past the last covered cell along Z.

	/**
	 * @brief Reports whether the range covers no cell.
	 * @return True when any axis is empty.
	 */
	[[nodiscard]] bool empty() const noexcept
	{
		return xBegin >= xEnd || yBegin >= yEnd || zBegin >= zEnd;
	}
};

/**
 * @brief Per-cluster light index lists with bounded capacity.
 *
 * The layout matches what a shader expects: one count per cluster, one counter of dropped
 * lights per cluster, and a rectangular `clusterCount * maxLightsPerCluster` index array. The
 * count never exceeds the capacity, which is the invariant the legacy ring buffer broke.
 */
class ClusterLightLists
{
public:
	/// @brief Constructs an empty list set (no clusters, no capacity).
	ClusterLightLists() = default;

	/**
	 * @brief Allocates the counts and the index array for a grid.
	 * @param grid Grid whose cells are being filled.
	 * @param maxLightsPerCluster Capacity per cell; zero means "count only".
	 */
	ClusterLightLists(const ClusterGrid& grid, std::uint32_t maxLightsPerCluster);

	/**
	 * @brief Capacity of one cluster's index list.
	 * @return The value passed to the constructor.
	 */
	[[nodiscard]] std::uint32_t maxLightsPerCluster() const noexcept { return capacity_; }

	/**
	 * @brief Number of clusters in this set.
	 * @return The allocated cluster count.
	 */
	[[nodiscard]] std::size_t clusterCount() const noexcept { return counts_.size(); }

	/**
	 * @brief Number of lights stored in one cluster.
	 * @param cluster Cluster index, in `[0, clusterCount())`.
	 * @return The stored count, never larger than `maxLightsPerCluster`.
	 */
	[[nodiscard]] std::uint32_t count(std::size_t cluster) const noexcept
	{
		return counts_[cluster];
	}

	/**
	 * @brief Number of lights that did not fit into one cluster.
	 * @param cluster Cluster index, in `[0, clusterCount())`.
	 * @return The drop count; a renderer can use it to grow the capacity or flag the frame.
	 */
	[[nodiscard]] std::uint32_t dropped(std::size_t cluster) const noexcept
	{
		return dropped_[cluster];
	}

	/**
	 * @brief The stored light indices of one cluster.
	 * @param cluster Cluster index, in `[0, clusterCount())`.
	 * @return A span of `count` entries.
	 */
	[[nodiscard]] std::span<const std::uint32_t> lights(std::size_t cluster) const noexcept
	{
		const std::size_t begin = cluster * capacity_;
		return std::span<const std::uint32_t>(indices_.data() + begin, counts_[cluster]);
	}

	/**
	 * @brief Adds a light to a cluster, or counts the drop when it is full.
	 * @param cluster Cluster index, in `[0, clusterCount())`.
	 * @param light Light index to append.
	 */
	void add(std::size_t cluster, std::uint32_t light);

	/**
	 * @brief Sums the drops over every cluster.
	 * @return The total number of lights that did not fit.
	 */
	[[nodiscard]] std::uint32_t totalDropped() const noexcept;

private:
	std::uint32_t capacity_ = 0;         ///< Capacity of each cluster's index list.
	std::vector<std::uint32_t> counts_;  ///< Stored lights per cluster.
	std::vector<std::uint32_t> dropped_; ///< Dropped lights per cluster.
	std::vector<std::uint32_t> indices_; ///< `clusterCount * capacity` light indices.
};

/**
 * @brief Projects a world-space AABB through a view-projection matrix into clip space.
 * @param viewProjection The camera's view-projection matrix.
 * @param bounds World-space box to project.
 * @return The projected bounds; `unbounded` is set when a corner lies on or behind the eye.
 *
 * All eight corners are transformed and divided by their `w`, so the result is the box that
 * contains the projected volume rather than the projection of the two extreme corners (which
 * is only equal for an axis-aligned, orthographic case).
 */
[[nodiscard]] MH_LOTTE_API ClipBounds projectBounds(const glm::mat4& viewProjection,
													  const LightBounds& bounds);

/**
 * @brief Maps a clip-space box onto a half-open cluster index range.
 * @param grid Grid to map into.
 * @param clipBounds Projected bounds; `unbounded` maps to the whole grid.
 * @return The covered range; `ClusterRange::empty` is true when the box is off-screen.
 */
[[nodiscard]] MH_LOTTE_API ClusterRange clusterRangeFor(const ClusterGrid& grid,
														  const ClipBounds& clipBounds);

/**
 * @brief Assigns every light to every cluster it overlaps.
 * @param grid Grid to fill.
 * @param lights World-space light volumes, in light-index order.
 * @param viewProjection The camera's view-projection matrix.
 * @param maxLightsPerCluster Capacity per cluster; zero counts overlaps without storing them.
 * @return The per-cluster light lists.
 * @throws std::invalid_argument When a grid dimension is zero.
 *
 * This is the salvaged scatter loop: one pass over the lights, a range per light, an append
 * per covered cell. It replaces the legacy loop's `for (light) for (cluster in range)` triple
 * loop with the same traversal, minus the ring-buffer overwrite and with the clip-space depth
 * convention made explicit.
 */
[[nodiscard]] MH_LOTTE_API ClusterLightLists assignLightsToClusters(
	const ClusterGrid& grid, std::span<const LightBounds> lights, const glm::mat4& viewProjection,
	std::uint32_t maxLightsPerCluster);

} // namespace Gfx
} // namespace Lotte

#endif // LTELIGHTCLUSTERS_HPP
