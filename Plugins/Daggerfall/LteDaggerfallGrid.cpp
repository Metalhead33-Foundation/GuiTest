/**
 * @file LteDaggerfallGrid.cpp
 * @brief Streaming 2D cell-grid manager and per-cell frustum culler for `WOODS.WLD`.
 */
#include <Daggerfall/LteDaggerfallGrid.hpp>
#include <algorithm>
#include <cmath>

namespace Lotte {
namespace Daggerfall {
namespace {

/// @brief Bilinearly samples a 5x5 detail grid at normalized `(u, v)` in `[0, 1]`.
float sampleDetail5x5(const std::array<std::uint8_t, 25u>& detail, float u, float v) noexcept
{
	const float fx = std::clamp(u, 0.0f, 1.0f) * 4.0f;
	const float fy = std::clamp(v, 0.0f, 1.0f) * 4.0f;
	const std::uint32_t x0 = std::min<std::uint32_t>(static_cast<std::uint32_t>(fx), 3u);
	const std::uint32_t y0 = std::min<std::uint32_t>(static_cast<std::uint32_t>(fy), 3u);
	const float tx = fx - static_cast<float>(x0);
	const float ty = fy - static_cast<float>(y0);
	const float c00 = static_cast<float>(detail[y0 * 5u + x0]);
	const float c10 = static_cast<float>(detail[y0 * 5u + (x0 + 1u)]);
	const float c01 = static_cast<float>(detail[(y0 + 1u) * 5u + x0]);
	const float c11 = static_cast<float>(detail[(y0 + 1u) * 5u + (x0 + 1u)]);
	const float a = c00 + (c10 - c00) * tx;
	const float b = c01 + (c11 - c01) * tx;
	return a + (b - a) * ty;
}

/// @brief Smooth biome tint by elevation and slope so Iliac Bay coastlines, plains, cliffs and
///        snowy peaks read cleanly over the base terrain texture.
glm::vec4 biomeColour(float heightMetres, float normalY) noexcept
{
	if (heightMetres <= 0.6f)
		return glm::vec4(0.16f, 0.34f, 0.56f, 1.0f); // Iliac Bay water
	if (heightMetres <= 2.2f)
		return glm::vec4(0.84f, 0.78f, 0.62f, 1.0f); // sandy coast
	if (normalY < 0.78f)
		return glm::vec4(0.56f, 0.52f, 0.48f, 1.0f); // steep rocky cliff
	if (heightMetres >= 42.0f)
		return glm::vec4(0.92f, 0.94f, 0.98f, 1.0f); // alpine snow
	if (heightMetres >= 24.0f)
		return glm::vec4(0.60f, 0.58f, 0.50f, 1.0f); // highland scrub/rock
	return glm::vec4(0.58f, 0.74f, 0.44f, 1.0f);     // temperate grassland
}

} // namespace

void DaggerfallGrid::configure(const WoodsReader& woods, const DaggerfallGridConfig& config)
{
	woods_ = &woods;
	config_ = config;
	if (config_.cellSize <= 0.0f)
		config_.cellSize = 64.0f;
	if (config_.subdivisions < 1u)
		config_.subdivisions = 1u;
	if (config_.subdivisions > 64u)
		config_.subdivisions = 64u;
	if (config_.loadRadius < 0)
		config_.loadRadius = 0;
	if (config_.evictRadius < config_.loadRadius)
		config_.evictRadius = config_.loadRadius;

	cells_.clear();
	totalStreamedIn_ = 0u;
	totalEvicted_ = 0u;

	const std::uint32_t n = config_.subdivisions;
	const std::uint32_t stride = n + 1u;
	sharedIndices_.clear();
	sharedIndices_.reserve(std::size_t(n) * n * 6u);
	for (std::uint32_t z = 0; z < n; ++z) {
		for (std::uint32_t x = 0; x < n; ++x) {
			const std::uint32_t v00 = z * stride + x;
			const std::uint32_t v10 = v00 + 1u;
			const std::uint32_t v01 = v00 + stride;
			const std::uint32_t v11 = v01 + 1u;
			sharedIndices_.push_back(v00);
			sharedIndices_.push_back(v01);
			sharedIndices_.push_back(v10);
			sharedIndices_.push_back(v10);
			sharedIndices_.push_back(v01);
			sharedIndices_.push_back(v11);
		}
	}
}

DaggerfallCellCoord DaggerfallGrid::cellAt(const glm::vec3& worldPos) const noexcept
{
	return DaggerfallCellCoord {
		static_cast<std::int32_t>(std::floor(worldPos.x / config_.cellSize)),
		static_cast<std::int32_t>(std::floor(worldPos.z / config_.cellSize))
	};
}

DaggerfallCell DaggerfallGrid::buildCell(Elv::Io::Device& woodsDevice,
										 DaggerfallCellCoord coord) const
{
	DaggerfallCell cell;
	cell.coord = coord;
	const WoodsCellData raw = woods_->readCell(woodsDevice, coord.x, coord.z);

	// 4-corner macro heights for seamless stitching across adjacent cells.
	const float m00 = static_cast<float>(woods_->macroHeightAt(coord.x, coord.z));
	const float m10 = static_cast<float>(woods_->macroHeightAt(coord.x + 1, coord.z));
	const float m01 = static_cast<float>(woods_->macroHeightAt(coord.x, coord.z + 1));
	const float m11 = static_cast<float>(woods_->macroHeightAt(coord.x + 1, coord.z + 1));

	const std::uint32_t n = config_.subdivisions;
	const std::uint32_t stride = n + 1u;
	const float invN = 1.0f / static_cast<float>(n);
	const float baseX = static_cast<float>(coord.x) * config_.cellSize;
	const float baseZ = static_cast<float>(coord.z) * config_.cellSize;
	const float step = config_.cellSize * invN;

	std::vector<float> heights(std::size_t(stride) * stride, 0.0f);
	for (std::uint32_t iz = 0; iz <= n; ++iz) {
		const float v = static_cast<float>(iz) * invN;
		const float edgeV = std::sin(v * 3.14159265f);
		for (std::uint32_t ix = 0; ix <= n; ++ix) {
			const float u = static_cast<float>(ix) * invN;
			const float edgeU = std::sin(u * 3.14159265f);
			const float macro = (m00 + (m10 - m00) * u) * (1.0f - v)
							  + (m01 + (m11 - m01) * u) * v;
			const float detail = sampleDetail5x5(raw.detail, u, v);
			// Detail perturbation tapers cleanly to 0 on the cell border so neighboring cells
			// share identical boundary heights with zero cracks.
			const float h = macro * config_.macroHeightScale
						  + detail * config_.detailHeightScale * (edgeU * edgeV);
			heights[std::size_t(iz) * stride + ix] = h;
		}
	}

	cell.vertices.resize(std::size_t(stride) * stride);
	for (std::uint32_t iz = 0; iz <= n; ++iz) {
		for (std::uint32_t ix = 0; ix <= n; ++ix) {
			const std::size_t idx = std::size_t(iz) * stride + ix;
			const float h = heights[idx];
			const float hL = heights[std::size_t(iz) * stride + (ix > 0u ? ix - 1u : ix)];
			const float hR = heights[std::size_t(iz) * stride + (ix < n ? ix + 1u : ix)];
			const float hD = heights[std::size_t(iz > 0u ? iz - 1u : iz) * stride + ix];
			const float hU = heights[std::size_t(iz < n ? iz + 1u : iz) * stride + ix];
			const float dx = (ix > 0u && ix < n) ? (2.0f * step) : step;
			const float dz = (iz > 0u && iz < n) ? (2.0f * step) : step;

			glm::vec3 normal = glm::normalize(glm::vec3(-(hR - hL) / dx, 1.0f, -(hU - hD) / dz));
			const glm::vec3 pos(baseX + static_cast<float>(ix) * step, h,
								baseZ + static_cast<float>(iz) * step);

			DaggerfallVertex vtx;
			vtx.position = pos;
			vtx.normal = normal;
			vtx.colour = biomeColour(h, normal.y);
			vtx.uv = glm::vec2(static_cast<float>(ix) * invN * 4.0f,
							   static_cast<float>(iz) * invN * 4.0f);
			cell.vertices[idx] = vtx;

			cell.bounds.minimum = glm::min(cell.bounds.minimum, pos);
			cell.bounds.maximum = glm::max(cell.bounds.maximum, pos);
		}
	}
	return cell;
}

DaggerfallStreamDelta DaggerfallGrid::update(Elv::Io::Device& woodsDevice, const glm::vec3& eye)
{
	DaggerfallStreamDelta delta;
	if (!woods_ || !woods_->isValid())
		return delta;

	const DaggerfallCellCoord center = cellAt(eye);
	const std::int32_t maxX = static_cast<std::int32_t>(woods_->width()) - 1;
	const std::int32_t maxZ = static_cast<std::int32_t>(woods_->height()) - 1;

	// 1. Evict cells outside `evictRadius`.
	for (auto it = cells_.begin(); it != cells_.end();) {
		const std::int32_t dx = std::abs(it->first.x - center.x);
		const std::int32_t dz = std::abs(it->first.z - center.z);
		if (dx > config_.evictRadius || dz > config_.evictRadius) {
			delta.evicted.push_back(it->first);
			it = cells_.erase(it);
			++totalEvicted_;
		} else {
			++it;
		}
	}

	// 2. Stream in missing cells within `loadRadius` clamped to the `WOODS.WLD` continent bounds.
	const std::int32_t x0 = std::max<std::int32_t>(0, center.x - config_.loadRadius);
	const std::int32_t x1 = std::min<std::int32_t>(maxX, center.x + config_.loadRadius);
	const std::int32_t z0 = std::max<std::int32_t>(0, center.z - config_.loadRadius);
	const std::int32_t z1 = std::min<std::int32_t>(maxZ, center.z + config_.loadRadius);

	for (std::int32_t cz = z0; cz <= z1; ++cz) {
		for (std::int32_t cx = x0; cx <= x1; ++cx) {
			const DaggerfallCellCoord coord { cx, cz };
			if (cells_.find(coord) != cells_.end())
				continue;
			cells_.emplace(coord, buildCell(woodsDevice, coord));
			delta.loaded.push_back(coord);
			++totalStreamedIn_;
		}
	}
	return delta;
}

void DaggerfallGrid::cull(const Elv::Util::Frustum& frustum,
						  std::vector<DaggerfallCellCoord>& visibleOut) const
{
	visibleOut.clear();
	visibleOut.reserve(cells_.size());
	for (const auto& [coord, cell] : cells_) {
		if (frustum.isValid() && frustum.classify(cell.bounds) == Elv::Util::Visibility::Outside)
			continue;
		visibleOut.push_back(coord);
	}
	std::sort(visibleOut.begin(), visibleOut.end(),
			  [](const DaggerfallCellCoord& a, const DaggerfallCellCoord& b) {
				  return a.z != b.z ? a.z < b.z : a.x < b.x;
			  });
}

const DaggerfallCell* DaggerfallGrid::findCell(const DaggerfallCellCoord& coord) const noexcept
{
	const auto it = cells_.find(coord);
	return it != cells_.end() ? &it->second : nullptr;
}

} // namespace Daggerfall
} // namespace Lotte
