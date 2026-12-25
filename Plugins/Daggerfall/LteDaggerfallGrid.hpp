#ifndef LTEDAGGERFALLGRID_HPP
#define LTEDAGGERFALLGRID_HPP
/**
 * @file LteDaggerfallGrid.hpp
 * @brief Streaming 2D cell-grid manager and frustum culler for Daggerfall's `WOODS.WLD` Iliac Bay
 *        continent: loads terrain cells on demand around the camera, evicts distant cells, and
 *        frustum-culls the active cell grid into a visible cell list.
 *
 * @section ltedaggerfall_grid_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | cell bounds | `Elv::Util::Aabb` (`ElvBounds.hpp`) | a second bound type |
 * | frustum culling | `Elv::Util::Frustum` (`ElvFrustum.hpp`) | a second frustum test |
 * | disk-backed heightmap | `WoodsReader` (`LteDaggerfallWoods.hpp`) | a second WLD reader |
 */
#include <Daggerfall/DaggerfallLib.hpp>
#include <Daggerfall/LteDaggerfallWoods.hpp>
#include <Elvavena/Util/Math/ElvFrustum.hpp>
#include <glm/glm.hpp>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace Lotte {
namespace Daggerfall {

/** @brief Integer 2D cell coordinate on the `WOODS.WLD` map-pixel grid. */
struct DaggerfallCellCoord {
	std::int32_t x = 0;
	std::int32_t z = 0;

	[[nodiscard]] bool operator==(const DaggerfallCellCoord& other) const noexcept
	{
		return x == other.x && z == other.z;
	}
};

/** @brief Hash functor for @ref DaggerfallCellCoord. */
struct DaggerfallCellCoordHash {
	[[nodiscard]] std::size_t operator()(const DaggerfallCellCoord& c) const noexcept
	{
		const std::uint64_t k = (static_cast<std::uint64_t>(static_cast<std::uint32_t>(c.x)) << 32u)
							  | static_cast<std::uint32_t>(c.z);
		return std::hash<std::uint64_t> {}(k);
	}
};

/** @brief One terrain vertex generated for a streamed cell. */
struct DaggerfallVertex {
	glm::vec3 position { 0.0f };
	glm::vec3 normal { 0.0f, 1.0f, 0.0f };
	glm::vec4 colour { 1.0f };
	glm::vec2 uv { 0.0f };
};

/** @brief One resident terrain cell in @ref Lotte::Daggerfall::DaggerfallGrid. */
struct DaggerfallCell {
	/// @brief Grid coordinate `(mapX, mapY)` in `WOODS.WLD`.
	DaggerfallCellCoord coord {};
	/// @brief World-space bounding box of this cell's mesh.
	Elv::Util::Aabb bounds {};
	/// @brief Generated `(subdivisions + 1)^2` terrain vertices (world-space Y-up metres).
	std::vector<DaggerfallVertex> vertices;
};

/** @brief Cells streamed in or evicted during one @ref Lotte::Daggerfall::DaggerfallGrid::update call. */
struct DaggerfallStreamDelta {
	std::vector<DaggerfallCellCoord> loaded;
	std::vector<DaggerfallCellCoord> evicted;
};

/** @brief Configuration knobs for @ref Lotte::Daggerfall::DaggerfallGrid. */
struct DaggerfallGridConfig {
	/// @brief World-space width and depth of one cell in metres.
	float cellSize = 64.0f;
	/// @brief Quads per cell edge (`subdivisions^2 * 2` triangles per cell).
	std::uint32_t subdivisions = 16u;
	/// @brief Active Chebyshev radius around the camera's cell (`radius = 4` -> `9x9 = 81` cells).
	std::int32_t loadRadius = 4;
	/// @brief Eviction radius beyond which cached cells are freed (must be `>= loadRadius`).
	std::int32_t evictRadius = 6;
	/// @brief Vertical scale for macro elevation bytes (`0..255`).
	float macroHeightScale = 0.65f;
	/// @brief Vertical scale for local 5x5 detail bytes (`0..255`).
	float detailHeightScale = 0.25f;
};

/**
 * @brief Streaming 2D cell-grid manager and per-cell frustum culler over `WOODS.WLD`.
 */
class MH_DAGGERFALL_API DaggerfallGrid {
public:
	DaggerfallGrid() = default;

	/**
	 * @brief Initializes the grid for @p woods with @p config.
	 * @param woods Opened `WOODS.WLD` reader; must outlive this grid.
	 * @param config Cell dimensions, subdivision density and streaming radii.
	 */
	void configure(const WoodsReader& woods, const DaggerfallGridConfig& config = {});

	/** @brief Configuration currently in use. */
	[[nodiscard]] const DaggerfallGridConfig& config() const noexcept
	{
		return config_;
	}

	/** @brief Shared triangle index list for every cell (`subdivisions^2 * 6` indices). */
	[[nodiscard]] const std::vector<std::uint32_t>& sharedIndices() const noexcept
	{
		return sharedIndices_;
	}

	/**
	 * @brief Converts a world-space position to its integer cell coordinate `(cellX, cellZ)`.
	 * @param worldPos World-space position in metres.
	 * @return Cell coordinate.
	 */
	[[nodiscard]] DaggerfallCellCoord cellAt(const glm::vec3& worldPos) const noexcept;

	/**
	 * @brief Streams in cells within `loadRadius` of @p eye from @p woodsDevice and evicts cells
	 *        beyond `evictRadius`.
	 * @param woodsDevice Seekable `WOODS.WLD` device for on-demand detail reads.
	 * @param eye Camera world-space position in metres.
	 * @return Lists of cell coordinates loaded and evicted this step.
	 */
	DaggerfallStreamDelta update(Elv::Io::Device& woodsDevice, const glm::vec3& eye);

	/**
	 * @brief Frustum-culls all currently resident cells into @p visibleOut.
	 * @param frustum Camera view frustum; an invalid frustum keeps every resident cell.
	 * @param visibleOut Receives the coordinates of visible cells (cleared first).
	 */
	void cull(const Elv::Util::Frustum& frustum,
			  std::vector<DaggerfallCellCoord>& visibleOut) const;

	/** @brief Looks up a resident cell by coordinate, or null if not currently loaded. */
	[[nodiscard]] const DaggerfallCell* findCell(const DaggerfallCellCoord& coord) const noexcept;

	/** @brief Number of cells currently resident in memory. */
	[[nodiscard]] std::size_t loadedCellCount() const noexcept
	{
		return cells_.size();
	}
	/** @brief Cumulative count of cells streamed in since @ref configure. */
	[[nodiscard]] std::uint64_t totalStreamedIn() const noexcept
	{
		return totalStreamedIn_;
	}
	/** @brief Cumulative count of cells evicted since @ref configure. */
	[[nodiscard]] std::uint64_t totalEvicted() const noexcept
	{
		return totalEvicted_;
	}

private:
	DaggerfallCell buildCell(Elv::Io::Device& woodsDevice, DaggerfallCellCoord coord) const;

	const WoodsReader* woods_ = nullptr;
	DaggerfallGridConfig config_ {};
	std::vector<std::uint32_t> sharedIndices_;
	std::unordered_map<DaggerfallCellCoord, DaggerfallCell, DaggerfallCellCoordHash> cells_;
	std::uint64_t totalStreamedIn_ = 0;
	std::uint64_t totalEvicted_ = 0;
};

} // namespace Daggerfall
} // namespace Lotte

#endif // LTEDAGGERFALLGRID_HPP
