#ifndef ELVSPATIALHASH_HPP
#define ELVSPATIALHASH_HPP
/**
 * @file ElvSpatialHash.hpp
 * @brief Uniform-grid spatial index over axis-aligned boxes.
 *
 * The culler in `ElvFrustum.hpp` takes a flat span. For a large world the caller first
 * asks this index for the cells overlapping the query box, then runs the frustum (and
 * occlusion) tests on the returned candidate indices. It is independent of any scene
 * graph: a renderer, a physics world and a streaming sector can share the same index.
 */
#include <Elvavena/Util/Math/ElvBounds.hpp>
#include <Elvavena/Util/Core/ElvUtilGlobals.hpp>
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <unordered_map>
#include <vector>

namespace Elv {
namespace Util {

/** @brief Quantised grid cell coordinate. */
struct SpatialCell {
	std::int32_t x = 0;
	std::int32_t y = 0;
	std::int32_t z = 0;

	bool operator==(const SpatialCell&) const = default;
};

/** @brief Hash functor for @ref SpatialCell. */
struct SpatialCellHash {
	std::size_t operator()(const SpatialCell& cell) const noexcept
	{
		std::uint64_t hash = static_cast<std::uint32_t>(cell.x);
		hash = hash * 0x9e3779b97f4a7c15ull ^ static_cast<std::uint32_t>(cell.y);
		hash = hash * 0x9e3779b97f4a7c15ull ^ static_cast<std::uint32_t>(cell.z);
		return static_cast<std::size_t>(hash ^ (hash >> 32u));
	}
};

/**
 * @brief Uniform spatial hash holding indices into the caller's volume array.
 *
 * The index owns no geometry: @ref insert and @ref build only store integer indices,
 * and @ref query returns those indices. A query returns each candidate once, sorted
 * ascending, so culling results are deterministic across platforms and hash seeds.
 */
class MH_UTIL_API SpatialHash {
public:
	explicit SpatialHash(float cellSize = 4.0f) noexcept;

	/** @brief Changes the cell size and clears the index. */
	void setCellSize(float cellSize) noexcept;
	/** @brief Cell edge length in world units. */
	[[nodiscard]] float cellSize() const noexcept { return cellSize_; }
	/** @brief Holds no entries. */
	[[nodiscard]] bool empty() const noexcept { return cells_.empty(); }
	/** @brief Number of occupied grid cells. */
	[[nodiscard]] std::size_t cellCount() const noexcept { return cells_.size(); }
	/** @brief Removes every entry. */
	void clear() noexcept { cells_.clear(); }

	/** @brief Inserts @p index for every cell overlapped by @p bounds. */
	void insert(const Aabb& bounds, std::uint32_t index);

	/**
	 * @brief Rebuilds the index from @p volumes, using each element's position as index.
	 * @return Number of inserted volumes.
	 */
	std::size_t build(std::span<const Aabb> volumes);

	/**
	 * @brief Collects candidate indices whose cells overlap @p bounds.
	 * @param bounds Query box in world space.
	 * @param output Destination; only as many indices as fit are written.
	 * @return Number of written indices.
	 */
	std::size_t query(const Aabb& bounds, std::span<std::uint32_t> output) const;

	/** @brief Counts unique candidates overlapping @p bounds without writing them. */
	[[nodiscard]] std::size_t candidateCount(const Aabb& bounds) const;

private:
	[[nodiscard]] SpatialCell cellOf(const glm::vec3& point) const noexcept;
	[[nodiscard]] std::vector<std::uint32_t> queryVector(const Aabb& bounds) const;

	float cellSize_ = 4.0f;
	std::unordered_map<SpatialCell, std::vector<std::uint32_t>, SpatialCellHash> cells_;
};

inline SpatialHash::SpatialHash(float cellSize) noexcept
	: cellSize_(cellSize > 0.0f ? cellSize : 4.0f)
{
}

inline void SpatialHash::setCellSize(float cellSize) noexcept
{
	cellSize_ = cellSize > 0.0f ? cellSize : 4.0f;
	cells_.clear();
}

inline SpatialCell SpatialHash::cellOf(const glm::vec3& point) const noexcept
{
	const auto clampCoordinate = [&](float value) {
		const double scaled = std::floor(double(value) / double(cellSize_));
		const double low = -double(std::numeric_limits<std::int32_t>::max());
		const double high = double(std::numeric_limits<std::int32_t>::max()) - 1.0;
		return static_cast<std::int32_t>(std::clamp(scaled, low, high));
	};
	return SpatialCell { clampCoordinate(point.x), clampCoordinate(point.y),
			     clampCoordinate(point.z) };
}

inline void SpatialHash::insert(const Aabb& bounds, std::uint32_t index)
{
	const glm::vec3 minimum = glm::min(bounds.minimum, bounds.maximum);
	const glm::vec3 maximum = glm::max(bounds.minimum, bounds.maximum);
	const SpatialCell first = cellOf(minimum);
	const SpatialCell last = cellOf(maximum);
	// Bound malformed or world-spanning boxes to a finite cell range; a huge box should
	// be kept in a separate broad-phase container instead of exploding the grid.
	constexpr std::int32_t MaxCellsPerAxis = 256;
	const std::int32_t xEnd = std::min(last.x, first.x + MaxCellsPerAxis);
	const std::int32_t yEnd = std::min(last.y, first.y + MaxCellsPerAxis);
	const std::int32_t zEnd = std::min(last.z, first.z + MaxCellsPerAxis);
	for (std::int32_t z = first.z; z <= zEnd; ++z)
		for (std::int32_t y = first.y; y <= yEnd; ++y)
			for (std::int32_t x = first.x; x <= xEnd; ++x)
				cells_[SpatialCell { x, y, z }].push_back(index);
}

inline std::size_t SpatialHash::build(std::span<const Aabb> volumes)
{
	clear();
	for (std::size_t index = 0; index < volumes.size(); ++index)
		insert(volumes[index], static_cast<std::uint32_t>(index));
	return volumes.size();
}

inline std::vector<std::uint32_t> SpatialHash::queryVector(const Aabb& bounds) const
{
	std::vector<std::uint32_t> candidates;
	if (cells_.empty()) return candidates;
	const glm::vec3 minimum = glm::min(bounds.minimum, bounds.maximum);
	const glm::vec3 maximum = glm::max(bounds.minimum, bounds.maximum);
	const SpatialCell first = cellOf(minimum);
	const SpatialCell last = cellOf(maximum);
	constexpr std::int32_t MaxCellsPerAxis = 256;
	const std::int32_t xEnd = std::min(last.x, first.x + MaxCellsPerAxis);
	const std::int32_t yEnd = std::min(last.y, first.y + MaxCellsPerAxis);
	const std::int32_t zEnd = std::min(last.z, first.z + MaxCellsPerAxis);
	for (std::int32_t z = first.z; z <= zEnd; ++z) {
		for (std::int32_t y = first.y; y <= yEnd; ++y) {
			for (std::int32_t x = first.x; x <= xEnd; ++x) {
				const auto found = cells_.find(SpatialCell { x, y, z });
				if (found == cells_.end()) continue;
				candidates.insert(candidates.end(), found->second.begin(), found->second.end());
			}
		}
	}
	std::sort(candidates.begin(), candidates.end());
	candidates.erase(std::unique(candidates.begin(), candidates.end()), candidates.end());
	return candidates;
}

inline std::size_t SpatialHash::query(const Aabb& bounds, std::span<std::uint32_t> output) const
{
	const std::vector<std::uint32_t> candidates = queryVector(bounds);
	const std::size_t count = std::min(candidates.size(), output.size());
	std::copy_n(candidates.begin(), count, output.begin());
	return count;
}

inline std::size_t SpatialHash::candidateCount(const Aabb& bounds) const
{
	return queryVector(bounds).size();
}

} // namespace Util
} // namespace Elv

#endif // ELVSPATIALHASH_HPP
