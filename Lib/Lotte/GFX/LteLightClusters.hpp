#ifndef LTELIGHTCLUSTERS_HPP
#define LTELIGHTCLUSTERS_HPP
/**
 * @file LteLightClusters.hpp
 * @brief CPU reference of the clustered light assignment.
 *
 * The assignment is a short scatter loop: for every light, project its bounds through the
 * camera frustum into the tile grid, cull what falls outside, and append the light index to
 * every tile it covers. That is the whole of clustered forward lighting's assignment pass,
 * and it is cheap - one pass over the lights, not one pass over every (cluster, light) pair.
 *
 * Four rules make the scatter safe, and each one is a case a naive version gets wrong:
 *
 * - **Clip-space Z is an explicit convention.** A tile grid is built on either zero-to-one or
 *   minus-one-to-one depth, and the two disagree by a factor of two. `ClusterGrid::depthRange`
 *   makes the choice explicit, and the range mapping honours it.
 * - **Starts are floored, ends are ceiled, and the range is half-open.** `floor` for a start
 *   is right (a partial cell belongs to the cell it starts in), but `floor` for an end drops
 *   the cell the box actually reaches into. Here `[begin, end)` cannot double-count a cell or
 *   lose one.
 * - **Capacity overflow is counted, not overwritten.** A ring buffer over `indices` lets the
 *   count a shader reads grow past `perCell`, and a shader that trusted the count indexes out
 *   of bounds. `ClusterLightLists` caps the count at the capacity and reports the drops
 *   separately.
 * - **A box crossing the eye plane is unbounded.** Projection divides by `w`, which is zero at
 *   the eye. `ClipBounds::unbounded` reports that case, and the range mapping turns it into
 *   the full grid, which is conservative and always correct.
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
#include <Elvavena/Util/Math/ElvFrustum.hpp>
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
 * @brief How the depth slices of a @ref ClusterGrid are distributed along the view direction.
 *
 * `ClusterSliceDistribution::Linear` spaces the slices uniformly in unit clip depth. A
 * perspective projection is hyperbolic in view distance, so that puts many very thin slices on
 * the near plane and a few enormous ones at the far end - the opposite of where light ranges and
 * a fog march need them. `ClusterSliceDistribution::Logarithmic` spaces them uniformly in
 * `log(view distance)` instead: the slice boundaries are `n * (f / n)^(k / z)`, which
 * concentrates slices where the world is small on screen.
 */
enum class ClusterSliceDistribution : std::uint8_t {
	Linear,      ///< Uniform in unit clip depth (the historical mapping).
	Logarithmic, ///< Uniform in log view distance; uses the grid's near and far planes.
};

/**
 * @brief The cluster grid's dimensions, depth convention and slice distribution.
 *
 * The grid is a regular lattice over the clip volume: `x` and `y` across the screen and `z`
 * along the view direction. The X and Y cells are square in NDC; the Z slices follow
 * @ref slices, and @ref nearPlane / @ref farPlane are the projection planes the logarithmic
 * distribution measures view distance between (`clusterViewDepth` inverts the projection).
 */
struct ClusterGrid {
	std::uint32_t x = 16; ///< Cells across the screen; must be non-zero.
	std::uint32_t y = 8;  ///< Cells down the screen; must be non-zero.
	std::uint32_t z = 24; ///< Cells along the view direction; must be non-zero.
	ClipDepthRange depthRange = ClipDepthRange::MinusOneToOne; ///< Depth convention of the grid.
	/** @brief Depth slice distribution; the default keeps the historical linear mapping. */
	ClusterSliceDistribution slices = ClusterSliceDistribution::Linear;
	/** @brief View distance of the near plane, for @ref ClusterSliceDistribution::Logarithmic. */
	float nearPlane = 0.0f;
	/** @brief View distance of the far plane, for @ref ClusterSliceDistribution::Logarithmic. */
	float farPlane = 0.0f;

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
 * @brief View distance behind a unit clip depth under the grid's projection.
 * @param grid Grid whose planes and depth convention are used.
 * @param unitDepth Clip depth mapped to `[0, 1]` under @ref ClusterGrid::depthRange.
 * @return The view distance: `near * far / (far - unitDepth * (far - near))`.
 *
 * This inverts the perspective projection's depth term, which is
 * `u = far * (1 - near / z) / (far - near)` for both depth conventions once `u` is in `[0, 1]`.
 * It is the bridge between the clip-space depth a voxel or a fragment has and the view distance
 * the logarithmic slice distribution is uniform in.
 */
[[nodiscard]] MH_LOTTE_API float clusterViewDepth(const ClusterGrid& grid, float unitDepth) noexcept;

/**
 * @brief Continuous depth-slice coordinate in `[0, z]` for a clip-space depth.
 * @param grid Grid to map into.
 * @param clipDepth Clip-space depth under the grid's convention.
 * @return `unitDepth * z` for @ref ClusterSliceDistribution::Linear, and
 *         `z * ln(viewDepth / near) / ln(far / near)` for
 *         @ref ClusterSliceDistribution::Logarithmic (with the unit depth clamped into `[0, 1]`,
 *         so the ends land exactly on `0` and `z`).
 *
 * The value is continuous and *not* floored: @ref clusterRangeFor floors a start and ceils an
 * end, and the forward shader truncates the same continuous value to pick its cell. A grid whose
 * planes are unusable (`near <= 0` or `far <= near`) falls back to the linear mapping.
 */
[[nodiscard]] MH_LOTTE_API float clusterSliceCoordinate(const ClusterGrid& grid,
		float clipDepth) noexcept;

/**
 * @brief View distance of a depth-slice boundary - the slice bounds a fog march needs.
 * @param grid Grid whose distribution and planes are used.
 * @param sliceCoordinate Continuous slice coordinate (`0` is the near plane, `z` the far plane).
 * @return The view distance of the boundary: `n (f/n)^(k/z)` for the logarithmic distribution,
 *         the inverse-projection depth `n f / (f - (k/z)(f - n))` for the linear one, and `0`
 *         when the grid's planes are unusable.
 *
 * `clusterSliceViewDepth(grid, k)` and `clusterSliceViewDepth(grid, k + 1)` are the two ends of
 * slice `k`: their difference is the slice thickness in world units, which the logarithmic
 * distribution grows geometrically with `k`.
 */
[[nodiscard]] MH_LOTTE_API float clusterSliceViewDepth(const ClusterGrid& grid,
		float sliceCoordinate) noexcept;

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
 * This is the scatter loop: one pass over the lights, a range per light, an append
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
