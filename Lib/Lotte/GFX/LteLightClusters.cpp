/**
 * @file LteLightClusters.cpp
 * @brief Implements the projection, range mapping and scatter pass of @ref Lotte::Gfx.
 *
 * The two halves are deliberately separate: `projectBounds` answers "where is this box in clip
 * space", `clusterRangeFor` answers "which cells does that cover", and `assignLightsToClusters`
 * is nothing but the two of them inside a loop. A GPU implementation of the same pass does
 * exactly the same two steps per invocation, which is why the WGSL reference shader in
 * `UnitTests/shaders/light_cluster.comp.wgsl` mirrors these functions line for line.
 */
#include "LteLightClusters.hpp"
#include <Elvavena/Util/Math/ElvMathUtil.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace Lotte {
namespace Gfx {

namespace {

/// @brief Maps a clip-space coordinate in `[-1, 1]` to `[0, 1]`.
float toUnitRange(float value) noexcept
{
	return value * 0.5f + 0.5f;
}

/// @brief Maps a clip-space depth to `[0, 1]` under the grid's convention.
float toUnitDepth(float value, ClipDepthRange range) noexcept
{
	return range == ClipDepthRange::ZeroToOne ? value : toUnitRange(value);
}

/// @brief True when the grid's planes can drive the depth-slice distribution.
bool hasSlicePlanes(const ClusterGrid& grid) noexcept
{
	return grid.nearPlane > 0.0f && grid.farPlane > grid.nearPlane;
}

/// @brief Clamps a value into `[0, limit]` without assuming the value is not NaN.
std::uint32_t clampIndex(float value, std::uint32_t limit) noexcept
{
	if (!(value > 0.0f)) return 0;
	if (value >= static_cast<float>(limit)) return limit;
	return static_cast<std::uint32_t>(value);
}

} // namespace

ClipBounds projectBounds(const glm::mat4& viewProjection, const LightBounds& bounds)
{
	ClipBounds result;
	const glm::vec3& minimum = bounds.minimum;
	const glm::vec3& maximum = bounds.maximum;
	glm::vec3 projectedMinimum(std::numeric_limits<float>::max());
	glm::vec3 projectedMaximum(-std::numeric_limits<float>::max());
	for (int corner = 0; corner < 8; ++corner) {
		const glm::vec3 cornerPosition((corner & 1) ? maximum.x : minimum.x,
									   (corner & 2) ? maximum.y : minimum.y,
									   (corner & 4) ? maximum.z : minimum.z);
		const glm::vec4 clip = viewProjection * glm::vec4(cornerPosition, 1.0f);
		// A corner at or behind the eye has no projected position: the box's screen extent is
		// unbounded, so the whole grid is the only honest answer.
		if (!(clip.w > 1.0e-6f)) {
			result.unbounded = true;
			return result;
		}
		const glm::vec3 ndc = glm::vec3(clip) / clip.w;
		projectedMinimum = glm::min(projectedMinimum, ndc);
		projectedMaximum = glm::max(projectedMaximum, ndc);
	}
	result.minimum = projectedMinimum;
	result.maximum = projectedMaximum;
	return result;
}

float clusterViewDepth(const ClusterGrid& grid, float unitDepth) noexcept
{
	if (!hasSlicePlanes(grid)) {
		return 0.0f;
	}
	const float clamped = std::clamp(unitDepth, 0.0f, 1.0f);
	const float denominator = grid.farPlane - clamped * (grid.farPlane - grid.nearPlane);
	if (!(denominator > 1e-6f)) {
		return grid.farPlane;
	}
	return grid.nearPlane * grid.farPlane / denominator;
}

float clusterSliceCoordinate(const ClusterGrid& grid, float clipDepth) noexcept
{
	const float unitDepth = toUnitDepth(clipDepth, grid.depthRange);
	if (grid.slices == ClusterSliceDistribution::Logarithmic && hasSlicePlanes(grid)) {
		const float logRatio = std::log(grid.farPlane / grid.nearPlane);
		if (logRatio > 1e-6f) {
			const float viewDepth = clusterViewDepth(grid, unitDepth);
			return static_cast<float>(grid.z) * std::log(viewDepth / grid.nearPlane) / logRatio;
		}
	}
	return unitDepth * static_cast<float>(grid.z);
}

float clusterSliceViewDepth(const ClusterGrid& grid, float sliceCoordinate) noexcept
{
	if (!hasSlicePlanes(grid) || grid.z == 0u) {
		return 0.0f;
	}
	const float unit = sliceCoordinate / static_cast<float>(grid.z);
	if (grid.slices == ClusterSliceDistribution::Logarithmic) {
		return grid.nearPlane
			* std::pow(grid.farPlane / grid.nearPlane, unit);
	}
	return clusterViewDepth(grid, unit);
}

ClusterRange clusterRangeFor(const ClusterGrid& grid, const ClipBounds& clipBounds)
{
	ClusterRange range;
	if (clipBounds.unbounded) {
		range.xEnd = grid.x;
		range.yEnd = grid.y;
		range.zEnd = grid.z;
		return range;
	}

	// X and Y are screen axes, so they always come from minus-one-to-one.
	const float xBegin = toUnitRange(clipBounds.minimum.x) * static_cast<float>(grid.x);
	const float xEnd = toUnitRange(clipBounds.maximum.x) * static_cast<float>(grid.x);
	const float yBegin = toUnitRange(clipBounds.minimum.y) * static_cast<float>(grid.y);
	const float yEnd = toUnitRange(clipBounds.maximum.y) * static_cast<float>(grid.y);
	const float zBegin = clusterSliceCoordinate(grid, clipBounds.minimum.z);
	const float zEnd = clusterSliceCoordinate(grid, clipBounds.maximum.z);

	// A start belongs to the cell it lands in (floor); an end reaches into the cell it touches
	// (ceil). The legacy code floored both, which lost the far cell of every light.
	range.xBegin = clampIndex(std::floor(xBegin), grid.x);
	range.xEnd = clampIndex(std::ceil(xEnd), grid.x);
	range.yBegin = clampIndex(std::floor(yBegin), grid.y);
	range.yEnd = clampIndex(std::ceil(yEnd), grid.y);
	range.zBegin = clampIndex(std::floor(zBegin), grid.z);
	range.zEnd = clampIndex(std::ceil(zEnd), grid.z);

	// A box entirely left of or below the volume lands on `[0, 0]` after clamping, which the
	// empty test catches; a box entirely right of or above it lands on `[limit, limit]`.
	return range;
}

ClusterLightLists::ClusterLightLists(const ClusterGrid& grid, std::uint32_t maxLightsPerCluster)
	: capacity_(maxLightsPerCluster), counts_(grid.clusterCount(), 0),
	  dropped_(grid.clusterCount(), 0), indices_(grid.clusterCount() * maxLightsPerCluster, 0)
{
}

void ClusterLightLists::add(std::size_t cluster, std::uint32_t light)
{
	if (cluster >= counts_.size()) return;
	std::uint32_t& stored = counts_[cluster];
	if (stored >= capacity_) {
		// The legacy code wrapped here (`count % perCell`) and kept incrementing the count, so
		// the shader read past the list. Counting the drop keeps count <= capacity true.
		++dropped_[cluster];
		return;
	}
	indices_[cluster * capacity_ + stored] = light;
	++stored;
}

std::uint32_t ClusterLightLists::totalDropped() const noexcept
{
	std::uint32_t total = 0;
	for (const std::uint32_t value : dropped_) total += value;
	return total;
}

ClusterLightLists assignLightsToClusters(const ClusterGrid& grid,
										 std::span<const LightBounds> lights,
										 const glm::mat4& viewProjection,
										 std::uint32_t maxLightsPerCluster)
{
	if (grid.x == 0 || grid.y == 0 || grid.z == 0) {
		throw std::invalid_argument("assignLightsToClusters: every grid dimension must be non-zero");
	}

	ClusterLightLists lists(grid, maxLightsPerCluster);
	for (std::size_t lightIndex = 0; lightIndex < lights.size(); ++lightIndex) {
		const ClipBounds clip = projectBounds(viewProjection, lights[lightIndex]);
		const ClusterRange range = clusterRangeFor(grid, clip);
		if (range.empty()) continue;
		const auto light = static_cast<std::uint32_t>(lightIndex);
		for (std::uint32_t z = range.zBegin; z < range.zEnd; ++z) {
			for (std::uint32_t y = range.yBegin; y < range.yEnd; ++y) {
				for (std::uint32_t x = range.xBegin; x < range.xEnd; ++x) {
					// The same linearisation the cluster shader uses: X fastest, then Y, then Z.
					const std::size_t cluster = (std::size_t(z) * grid.y + y) * grid.x + x;
					lists.add(cluster, light);
				}
			}
		}
	}
	return lists;
}

} // namespace Gfx
} // namespace Lotte
