#include "LteRadianceCascades.hpp"
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <stdexcept>

namespace Lotte {
namespace Gfx {

namespace {

constexpr float kTwoPi = 6.283185307179586f;
constexpr float kPi = 3.141592653589793f;

/// @brief The six cube-face centres `+X,-X,+Y,-Y,+Z,-Z`: the angular quadrature the volume
///        read-outs evaluate (equal solid angle, so an unweighted mean is the L0 band).
const std::array<glm::fvec3, 6>& cubeAxes() noexcept
{
	static const std::array<glm::fvec3, 6> axes { {
		glm::fvec3(1.0f, 0.0f, 0.0f), glm::fvec3(-1.0f, 0.0f, 0.0f),
		glm::fvec3(0.0f, 1.0f, 0.0f), glm::fvec3(0.0f, -1.0f, 0.0f),
		glm::fvec3(0.0f, 0.0f, 1.0f), glm::fvec3(0.0f, 0.0f, -1.0f)
	} };
	return axes;
}

/** @brief Number of probes along one axis for a spacing: `ceil(extent / spacing)`, at least one. */
std::uint32_t probesFor(float extent, float spacing) noexcept
{
	if (!(spacing > 0.0f)) {
		return 1u;
	}
	return static_cast<std::uint32_t>(std::max(1.0f, std::ceil(extent / spacing)));
}

/// @brief Direction `k` of a fan with @p count entries; angle zero looks along `+x`.
glm::vec2 directionAt(std::uint32_t k, std::uint32_t count) noexcept
{
	const float angle = kTwoPi * static_cast<float>(k) / static_cast<float>(std::max(count, 1u));
	return glm::vec2(std::cos(angle), std::sin(angle));
}

/// @brief World position of probe `(x, y)` of a level: the probe at the cell centre.
glm::vec2 probePosition(const RadianceCascadeLevel& level, std::uint32_t x, std::uint32_t y) noexcept
{
	return glm::vec2((static_cast<float>(x) + 0.5f) * level.probeSpacing,
			 (static_cast<float>(y) + 0.5f) * level.probeSpacing);
}

/// @brief World position of probe `(x, y, z)` of a volume level: the probe at the voxel centre.
glm::vec3 probePosition3D(const RadianceCascadeLevel& level, std::uint32_t x, std::uint32_t y,
			  std::uint32_t z) noexcept
{
	const float spacing = level.probeSpacing;
	return glm::vec3((static_cast<float>(x) + 0.5f) * spacing,
			  (static_cast<float>(y) + 0.5f) * spacing,
			  (static_cast<float>(z) + 0.5f) * spacing);
}

/// @brief Direction of cube-map texel `(tx, ty)` on @p face of a `size`-edge face grid, its
///        centre - the tree's cube-face convention (`Material::cubemapFaceDirection`).
glm::vec3 cubeTexelDirection(std::uint32_t face, std::uint32_t tx, std::uint32_t ty,
			     std::uint32_t size) noexcept
{
	const float edge = static_cast<float>(std::max(size, 1u));
	const glm::fvec2 uv((static_cast<float>(tx) + 0.5f) / edge,
			    (static_cast<float>(ty) + 0.5f) / edge);
	return Lotte::Material::cubemapFaceDirection(face, uv);
}

/// @brief Cube-map texel index of @p face at `(tx, ty)` in a `size`-edge grid.
std::uint32_t cubeTexelIndex(std::uint32_t face, std::uint32_t tx, std::uint32_t ty,
			     std::uint32_t size) noexcept
{
	return (face * size + ty) * size + tx;
}

/// @brief Derives level @p index of @p chain into @p grid from the level before it: the paper's
///        shift `L[a+x, b+x](p, w) = L[a, b](p + x w, w)`, resampled trilinearly in space and
///        bilinearly inside the cube face.
void deriveVolumeLevel(const RadianceCascadeChain& chain, std::uint32_t index,
		std::vector<RadianceInterval>& grid)
{
	const RadianceCascadeLevel& info = chain.ladder[index];
	const RadianceCascadeLevel& finer = chain.ladder[index - 1u];
	const std::uint32_t directions = info.directionsPerProbe();
	const std::uint32_t size = info.angularCount;
	const float shift = finer.rangeEnd - finer.rangeStart;
	for (std::uint32_t z = 0; z < info.probesZ; ++z) {
		for (std::uint32_t y = 0; y < info.probesY; ++y) {
			for (std::uint32_t x = 0; x < info.probesX; ++x) {
				const glm::vec3 position = probePosition3D(info, x, y, z);
				const std::size_t probe = (static_cast<std::size_t>(z) * info.probesY + y)
					* info.probesX + x;
				for (std::uint32_t face = 0; face < 6u; ++face) {
					for (std::uint32_t ty = 0; ty < size; ++ty) {
						for (std::uint32_t tx = 0; tx < size; ++tx) {
							const glm::vec3 direction =
								cubeTexelDirection(face, tx, ty, size);
							grid[probe * directions
							     + cubeTexelIndex(face, tx, ty, size)] =
								sampleRadianceCascade(chain, index - 1u,
									position + direction * shift,
									direction);
						}
					}
				}
			}
		}
	}
}

} // namespace

std::vector<RadianceCascadeLevel> radianceCascadeLadder(const RadianceCascadeSettings& settings,
		std::uint32_t width, std::uint32_t height, std::uint32_t depth)
{
	std::vector<RadianceCascadeLevel> ladder;
	// The ladder only reads the settings; a caller with cascadeCount == 0 gets an empty chain,
	// which the chain builder treats as vacuum and the pass rejects at creation.
	for (std::uint32_t index = 0; index < settings.cascadeCount; ++index) {
		RadianceCascadeLevel level;
		level.domain = settings.domain;
		const float scale = std::pow(2.0f, static_cast<float>(index));
		level.probeSpacing = settings.probeSpacing * scale;
		// `angularCount * growth^index`, rounded to at least one direction.
		const float angular = static_cast<float>(settings.angularCount)
			* std::pow(std::max(settings.angularGrowth, 1.0f), static_cast<float>(index));
		level.angularCount = static_cast<std::uint32_t>(std::max(1.0f, std::round(angular)));
		const float span = settings.baseRange * scale;
		level.rangeStart = index == 0u ? 0.0f : ladder.back().rangeEnd;
		level.rangeEnd = level.rangeStart + span;
		level.probesX = probesFor(static_cast<float>(width), level.probeSpacing);
		level.probesY = probesFor(static_cast<float>(height), level.probeSpacing);
		level.probesZ = settings.domain == RadianceCascadeDomain::Volume
			? probesFor(static_cast<float>(depth), level.probeSpacing) : 1u;
		ladder.push_back(level);
	}
	return ladder;
}

RadianceCascadeBudget radianceCascadeBudget(const std::vector<RadianceCascadeLevel>& ladder)
{
	RadianceCascadeBudget budget;
	if (!ladder.empty()) {
		budget.texels0 = ladder.front().texels();
	}
	for (const RadianceCascadeLevel& level : ladder) {
		budget.totalTexels += level.texels();
	}
	budget.ratio = budget.texels0 != 0u
		? static_cast<float>(budget.totalTexels) / static_cast<float>(budget.texels0)
		: 0.0f;
	// The paper's bound: the chain stays under twice cascade 0 (per-cascade cost halves).
	budget.withinMemoryBound = budget.texels0 != 0u
		&& budget.totalTexels < 2u * budget.texels0;
	return budget;
}

FlatlandRadianceField FlatlandRadianceField::create(std::uint32_t width, std::uint32_t height,
		float cellSize)
{
	FlatlandRadianceField field;
	field.width = width;
	field.height = height;
	field.cellSize = cellSize > 0.0f ? cellSize : 1.0f;
	const std::size_t cells = static_cast<std::size_t>(width) * height;
	field.emission.assign(cells, glm::fvec3(0.0f));
	field.opacity.assign(cells, 0.0f);
	return field;
}

void FlatlandRadianceField::setCell(std::uint32_t x, std::uint32_t y, const glm::fvec3& cellEmission,
		float cellOpacity)
{
	if (x >= width || y >= height) {
		return;
	}
	const std::size_t index = static_cast<std::size_t>(y) * width + x;
	emission[index] = cellEmission;
	opacity[index] = std::clamp(cellOpacity, 0.0f, 1.0f);
}

glm::fvec3 FlatlandRadianceField::emissionAt(glm::vec2 position) const noexcept
{
	if (width == 0u || height == 0u || !(cellSize > 0.0f)) {
		return glm::fvec3(0.0f);
	}
	const float fx = std::floor(position.x / cellSize);
	const float fy = std::floor(position.y / cellSize);
	if (fx < 0.0f || fy < 0.0f || fx >= static_cast<float>(width)
	    || fy >= static_cast<float>(height)) {
		return glm::fvec3(0.0f);
	}
	return emission[static_cast<std::size_t>(fy) * width + static_cast<std::size_t>(fx)];
}

float FlatlandRadianceField::opacityAt(glm::vec2 position) const noexcept
{
	if (width == 0u || height == 0u || !(cellSize > 0.0f)) {
		return 0.0f;
	}
	const float fx = std::floor(position.x / cellSize);
	const float fy = std::floor(position.y / cellSize);
	if (fx < 0.0f || fy < 0.0f || fx >= static_cast<float>(width)
	    || fy >= static_cast<float>(height)) {
		return 0.0f;
	}
	return opacity[static_cast<std::size_t>(fy) * width + static_cast<std::size_t>(fx)];
}

glm::vec2 FlatlandRadianceField::extent() const noexcept
{
	return glm::vec2(static_cast<float>(width) * cellSize,
			 static_cast<float>(height) * cellSize);
}

RadianceInterval traceRadianceInterval(const FlatlandRadianceField& field, glm::vec2 origin,
		glm::vec2 direction, float rangeStart, float rangeLength, std::uint32_t steps)
{
	RadianceInterval interval;
	const float length = glm::dot(direction, direction);
	if (!(length > 1e-12f) || !(rangeLength > 0.0f) || steps == 0u) {
		return interval;
	}
	const glm::vec2 unit = direction / std::sqrt(length);
	const float step = rangeLength / static_cast<float>(steps);
	glm::fvec3 radiance(0.0f);
	float transmittance = 1.0f;
	for (std::uint32_t index = 0; index < steps; ++index) {
		// The segment's centre: the cell the ray spends this step in.
		const float distance = rangeStart + (static_cast<float>(index) + 0.5f) * step;
		const glm::vec2 position = origin + unit * distance;
		const float cellOpacity = std::clamp(field.opacityAt(position), 0.0f, 1.0f);
		const glm::fvec3 cellEmission = glm::max(field.emissionAt(position), glm::fvec3(0.0f));
		// Emission in front of this cell's occlusion, then the transmittance it costs.
		radiance += transmittance * cellEmission;
		transmittance *= 1.0f - cellOpacity;
		if (!(transmittance > 0.0f)) {
			transmittance = 0.0f;
			break;
		}
	}
	interval.radiance = radiance;
	interval.transmittance = transmittance;
	return interval;
}

RadianceInterval sampleRadianceCascade(const RadianceCascadeChain& chain, std::uint32_t level,
		glm::vec2 position, float angle)
{
	if (level >= chain.levels.size() || level >= chain.ladder.size()) {
		return RadianceInterval {};
	}
	const RadianceCascadeLevel& info = chain.ladder[level];
	const std::vector<RadianceInterval>& grid = chain.levels[level];
	if (info.probesX == 0u || info.probesY == 0u || info.angularCount == 0u
	    || grid.size() != std::size_t(info.probesX) * info.probesY * info.angularCount) {
		return RadianceInterval {};
	}
	// Probe centres sit at `(i + 0.5) * spacing`, so probe-index space is position/spacing - 0.5.
	const glm::vec2 index = position / info.probeSpacing - glm::vec2(0.5f);
	const float clampedX = std::clamp(index.x, 0.0f, static_cast<float>(info.probesX - 1u));
	const float clampedY = std::clamp(index.y, 0.0f, static_cast<float>(info.probesY - 1u));
	const std::uint32_t x0 = static_cast<std::uint32_t>(clampedX);
	const std::uint32_t y0 = static_cast<std::uint32_t>(clampedY);
	const std::uint32_t x1 = std::min(x0 + 1u, info.probesX - 1u);
	const std::uint32_t y1 = std::min(y0 + 1u, info.probesY - 1u);
	const float tx = clampedX - static_cast<float>(x0);
	const float ty = clampedY - static_cast<float>(y0);
	// Direction index: wrap into `[0, 2 pi)`, then linearly between the bracketing texels.
	float wrapped = std::fmod(angle, kTwoPi);
	if (wrapped < 0.0f) {
		wrapped += kTwoPi;
	}
	const float directionIndex = wrapped / kTwoPi * static_cast<float>(info.angularCount);
	const std::uint32_t k0 = static_cast<std::uint32_t>(std::floor(directionIndex))
		% info.angularCount;
	const std::uint32_t k1 = (k0 + 1u) % info.angularCount;
	const float tk = directionIndex - std::floor(directionIndex);
	const auto at = [&grid, &info](std::uint32_t x, std::uint32_t y,
				       std::uint32_t k) -> const RadianceInterval& {
		return grid[(static_cast<std::size_t>(y) * info.probesX + x) * info.angularCount + k];
	};
	// Bilinear in space, linear in angle: eight corners, weights summing to one.
	RadianceInterval result;
	result.radiance = glm::fvec3(0.0f);
	result.transmittance = 0.0f;
	const std::uint32_t xs[2] = { x0, x1 };
	const std::uint32_t ys[2] = { y0, y1 };
	const std::uint32_t ks[2] = { k0, k1 };
	const float fx[2] = { 1.0f - tx, tx };
	const float fy[2] = { 1.0f - ty, ty };
	const float fk[2] = { 1.0f - tk, tk };
	for (std::uint32_t i = 0; i < 2u; ++i) {
		for (std::uint32_t j = 0; j < 2u; ++j) {
			for (std::uint32_t k = 0; k < 2u; ++k) {
				const float weight = fx[i] * fy[j] * fk[k];
				const RadianceInterval& cell = at(xs[i], ys[j], ks[k]);
				result.radiance += weight * cell.radiance;
				result.transmittance += weight * cell.transmittance;
			}
		}
	}
	return result;
}

RadianceCascadeChain buildRadianceCascadeChain(const FlatlandRadianceField& field,
		const RadianceCascadeSettings& settings)
{
	RadianceCascadeChain chain;
	// The field decides the domain: a flatland field always builds a flatland ladder.
	chain.settings = settings;
	chain.settings.domain = RadianceCascadeDomain::Flatland;
	chain.ladder = radianceCascadeLadder(chain.settings, field.width, field.height);
	chain.levels.reserve(chain.ladder.size());
	for (std::uint32_t index = 0; index < chain.ladder.size(); ++index) {
		const RadianceCascadeLevel& info = chain.ladder[index];
		std::vector<RadianceInterval> grid(
			static_cast<std::size_t>(info.probesX) * info.probesY * info.angularCount);
		if (index == 0u) {
			// Cascade 0 is the only traced level: every probe, every direction, one span.
			const std::uint32_t steps = std::max(1u, settings.angularCount);
			const float span = info.rangeEnd - info.rangeStart;
			for (std::uint32_t y = 0; y < info.probesY; ++y) {
				for (std::uint32_t x = 0; x < info.probesX; ++x) {
					const glm::vec2 position = probePosition(info, x, y);
					for (std::uint32_t k = 0; k < info.angularCount; ++k) {
						grid[(static_cast<std::size_t>(y) * info.probesX + x)
						     * info.angularCount + k] =
							traceRadianceInterval(field, position,
								directionAt(k, info.angularCount),
								info.rangeStart, span, steps);
					}
				}
			}
		} else {
			// Higher levels are derived: shift the finer level by its own span and resample.
			const RadianceCascadeLevel& finer = chain.ladder[index - 1u];
			const float shift = finer.rangeEnd - finer.rangeStart;
			for (std::uint32_t y = 0; y < info.probesY; ++y) {
				for (std::uint32_t x = 0; x < info.probesX; ++x) {
					const glm::vec2 position = probePosition(info, x, y);
					for (std::uint32_t k = 0; k < info.angularCount; ++k) {
						const float angle = kTwoPi * static_cast<float>(k)
							/ static_cast<float>(info.angularCount);
						const glm::vec2 shifted = position
							+ directionAt(k, info.angularCount) * shift;
						grid[(static_cast<std::size_t>(y) * info.probesX + x)
						     * info.angularCount + k] =
							sampleRadianceCascade(chain, index - 1u, shifted, angle);
					}
				}
			}
		}
		chain.levels.push_back(std::move(grid));
	}
	return chain;
}

RadianceInterval mergeRadianceCascades(const RadianceCascadeChain& chain, glm::vec2 position,
		float angle)
{
	if (chain.ladder.empty()) {
		return RadianceInterval {};
	}
	RadianceInterval merged;
	bool first = true;
	for (std::uint32_t level = 0; level < chain.ladder.size(); ++level) {
		const RadianceInterval interval = sampleRadianceCascade(chain, level, position, angle);
		if (first) {
			merged = interval;
			first = false;
		} else {
			merged = mergeRadianceIntervals(merged, interval);
		}
	}
	return merged;
}

glm::fvec3 diffuseRadiance(const RadianceCascadeChain& chain, glm::vec2 position)
{
	if (chain.ladder.empty() || chain.ladder.front().angularCount == 0u) {
		return glm::fvec3(0.0f);
	}
	const std::uint32_t directions = chain.ladder.front().angularCount;
	glm::fvec3 sum(0.0f);
	for (std::uint32_t k = 0; k < directions; ++k) {
		const float angle = kTwoPi * static_cast<float>(k) / static_cast<float>(directions);
		sum += mergeRadianceCascades(chain, position, angle).radiance;
	}
	return sum / static_cast<float>(directions);
}

VoxelRadianceField VoxelRadianceField::create(std::uint32_t width, std::uint32_t height,
		std::uint32_t depth, float cellSize)
{
	VoxelRadianceField field;
	field.width = width;
	field.height = height;
	field.depth = depth;
	field.cellSize = cellSize > 0.0f ? cellSize : 1.0f;
	const std::size_t cells = static_cast<std::size_t>(width) * height * depth;
	field.emission.assign(cells, glm::fvec3(0.0f));
	field.opacity.assign(cells, 0.0f);
	return field;
}

void VoxelRadianceField::setCell(std::uint32_t x, std::uint32_t y, std::uint32_t z,
		const glm::fvec3& cellEmission, float cellOpacity)
{
	if (x >= width || y >= height || z >= depth) {
		return;
	}
	const std::size_t index = (static_cast<std::size_t>(z) * height + y) * width + x;
	emission[index] = cellEmission;
	opacity[index] = std::clamp(cellOpacity, 0.0f, 1.0f);
}

glm::fvec3 VoxelRadianceField::emissionAt(glm::vec3 position) const noexcept
{
	if (width == 0u || height == 0u || depth == 0u || !(cellSize > 0.0f)) {
		return glm::fvec3(0.0f);
	}
	const glm::vec3 cell = glm::floor(position / cellSize);
	if (cell.x < 0.0f || cell.y < 0.0f || cell.z < 0.0f
	    || cell.x >= static_cast<float>(width) || cell.y >= static_cast<float>(height)
	    || cell.z >= static_cast<float>(depth)) {
		return glm::fvec3(0.0f);
	}
	const std::size_t index = (static_cast<std::size_t>(cell.z) * height
		+ static_cast<std::size_t>(cell.y)) * width + static_cast<std::size_t>(cell.x);
	return emission[index];
}

float VoxelRadianceField::opacityAt(glm::vec3 position) const noexcept
{
	if (width == 0u || height == 0u || depth == 0u || !(cellSize > 0.0f)) {
		return 0.0f;
	}
	const glm::vec3 cell = glm::floor(position / cellSize);
	if (cell.x < 0.0f || cell.y < 0.0f || cell.z < 0.0f
	    || cell.x >= static_cast<float>(width) || cell.y >= static_cast<float>(height)
	    || cell.z >= static_cast<float>(depth)) {
		return 0.0f;
	}
	const std::size_t index = (static_cast<std::size_t>(cell.z) * height
		+ static_cast<std::size_t>(cell.y)) * width + static_cast<std::size_t>(cell.x);
	return opacity[index];
}

glm::vec3 VoxelRadianceField::extent() const noexcept
{
	return glm::vec3(static_cast<float>(width) * cellSize,
			 static_cast<float>(height) * cellSize,
			 static_cast<float>(depth) * cellSize);
}

RadianceInterval traceRadianceInterval(const VoxelRadianceField& field, glm::vec3 origin,
		glm::vec3 direction, float rangeStart, float rangeLength, std::uint32_t steps)
{
	RadianceInterval interval;
	const float length = glm::dot(direction, direction);
	if (!(length > 1e-12f) || !(rangeLength > 0.0f) || steps == 0u) {
		return interval;
	}
	const glm::vec3 unit = direction / std::sqrt(length);
	const float step = rangeLength / static_cast<float>(steps);
	glm::fvec3 radiance(0.0f);
	float transmittance = 1.0f;
	for (std::uint32_t index = 0; index < steps; ++index) {
		// The segment's centre: the voxel the ray spends this step in.
		const float distance = rangeStart + (static_cast<float>(index) + 0.5f) * step;
		const glm::vec3 position = origin + unit * distance;
		const float cellOpacity = std::clamp(field.opacityAt(position), 0.0f, 1.0f);
		const glm::fvec3 cellEmission = glm::max(field.emissionAt(position), glm::fvec3(0.0f));
		radiance += transmittance * cellEmission;
		transmittance *= 1.0f - cellOpacity;
		if (!(transmittance > 0.0f)) {
			transmittance = 0.0f;
			break;
		}
	}
	interval.radiance = radiance;
	interval.transmittance = transmittance;
	return interval;
}

RadianceInterval sampleRadianceCascade(const RadianceCascadeChain& chain, std::uint32_t level,
		glm::vec3 position, glm::vec3 direction)
{
	if (level >= chain.levels.size() || level >= chain.ladder.size()) {
		return RadianceInterval {};
	}
	const RadianceCascadeLevel& info = chain.ladder[level];
	const std::vector<RadianceInterval>& grid = chain.levels[level];
	const std::uint32_t directions = info.directionsPerProbe();
	if (info.domain != RadianceCascadeDomain::Volume || info.probesX == 0u
	    || info.probesY == 0u || info.probesZ == 0u || info.angularCount == 0u
	    || grid.size() != std::size_t(info.probes()) * directions) {
		return RadianceInterval {};
	}
	if (glm::dot(direction, direction) < 1e-24f) {
		return RadianceInterval {};
	}
	// Trilinear in the probe lattice: probe centres sit at `(i + 0.5) * spacing`.
	const glm::vec3 index = position / info.probeSpacing - glm::vec3(0.5f);
	const auto axis = [](float value, std::uint32_t count, std::uint32_t& low,
			     float& weight) {
		const float clamped = std::clamp(value, 0.0f, static_cast<float>(count - 1u));
		low = static_cast<std::uint32_t>(clamped);
		weight = clamped - static_cast<float>(low);
	};
	std::uint32_t x0 = 0u;
	std::uint32_t y0 = 0u;
	std::uint32_t z0 = 0u;
	float tx = 0.0f;
	float ty = 0.0f;
	float tz = 0.0f;
	axis(index.x, info.probesX, x0, tx);
	axis(index.y, info.probesY, y0, ty);
	axis(index.z, info.probesZ, z0, tz);
	const std::uint32_t x1 = std::min(x0 + 1u, info.probesX - 1u);
	const std::uint32_t y1 = std::min(y0 + 1u, info.probesY - 1u);
	const std::uint32_t z1 = std::min(z0 + 1u, info.probesZ - 1u);
	// Bilinear inside the cube face the direction picks (`Material::cubemapFaceUv`), with the
	// face's border clamped - the per-face rule `Material::sampleCubemap` uses.
	std::uint32_t face = 0u;
	glm::fvec2 uv { 0.5f, 0.5f };
	Lotte::Material::cubemapFaceUv(direction, face, uv);
	const std::uint32_t size = info.angularCount;
	const float scaledX = std::clamp(uv.x, 0.0f, 1.0f) * static_cast<float>(size) - 0.5f;
	const float scaledY = std::clamp(uv.y, 0.0f, 1.0f) * static_cast<float>(size) - 0.5f;
	const int lowerX = static_cast<int>(std::floor(scaledX));
	const int lowerY = static_cast<int>(std::floor(scaledY));
	const std::uint32_t faceX0 = static_cast<std::uint32_t>(
		std::clamp(lowerX, 0, static_cast<int>(size) - 1));
	const std::uint32_t faceY0 = static_cast<std::uint32_t>(
		std::clamp(lowerY, 0, static_cast<int>(size) - 1));
	const std::uint32_t faceX1 = std::min(faceX0 + 1u, size - 1u);
	const std::uint32_t faceY1 = std::min(faceY0 + 1u, size - 1u);
	const float ux = std::clamp(scaledX - static_cast<float>(lowerX), 0.0f, 1.0f);
	const float uy = std::clamp(scaledY - static_cast<float>(lowerY), 0.0f, 1.0f);
	const auto at = [&grid, &info, directions](std::uint32_t px, std::uint32_t py,
						   std::uint32_t pz,
						   std::uint32_t texel) -> const RadianceInterval& {
		const std::uint32_t probe = (pz * info.probesY + py) * info.probesX + px;
		return grid[static_cast<std::size_t>(probe) * directions + texel];
	};
	const std::uint32_t xs[2] = { x0, x1 };
	const std::uint32_t ys[2] = { y0, y1 };
	const std::uint32_t zs[2] = { z0, z1 };
	const float wx[2] = { 1.0f - tx, tx };
	const float wy[2] = { 1.0f - ty, ty };
	const float wz[2] = { 1.0f - tz, tz };
	const std::uint32_t fxs[2] = { faceX0, faceX1 };
	const std::uint32_t fys[2] = { faceY0, faceY1 };
	const float fu[2] = { 1.0f - ux, ux };
	const float fv[2] = { 1.0f - uy, uy };
	RadianceInterval result;
	result.transmittance = 0.0f;
	for (std::uint32_t i = 0; i < 2u; ++i) {
		for (std::uint32_t j = 0; j < 2u; ++j) {
			for (std::uint32_t k = 0; k < 2u; ++k) {
				const float spatial = wx[i] * wy[j] * wz[k];
				for (std::uint32_t a = 0; a < 2u; ++a) {
					for (std::uint32_t b = 0; b < 2u; ++b) {
						const float weight = spatial * fu[a] * fv[b];
						const RadianceInterval& cell = at(xs[i], ys[j], zs[k],
							cubeTexelIndex(face, fxs[a], fys[b], size));
						result.radiance += weight * cell.radiance;
						result.transmittance += weight * cell.transmittance;
					}
				}
			}
		}
	}
	return result;
}

RadianceCascadeChain buildRadianceCascadeChain(const VoxelRadianceField& field,
		const RadianceCascadeSettings& settings)
{
	RadianceCascadeChain chain;
	// The field decides the domain: a voxel field always builds a volume ladder.
	chain.settings = settings;
	chain.settings.domain = RadianceCascadeDomain::Volume;
	chain.ladder = radianceCascadeLadder(chain.settings, field.width, field.height, field.depth);
	chain.levels.reserve(chain.ladder.size());
	for (std::uint32_t index = 0; index < chain.ladder.size(); ++index) {
		const RadianceCascadeLevel& info = chain.ladder[index];
		const std::uint32_t directions = info.directionsPerProbe();
		std::vector<RadianceInterval> grid(
			static_cast<std::size_t>(info.probes()) * directions);
		const std::uint32_t size = info.angularCount;
		if (index == 0u) {
			// Level 0 is the only traced level: every probe, every cube-map texel, one span.
			const std::uint32_t steps = std::max(1u, chain.settings.angularCount);
			const float span = info.rangeEnd - info.rangeStart;
			for (std::uint32_t z = 0; z < info.probesZ; ++z) {
				for (std::uint32_t y = 0; y < info.probesY; ++y) {
					for (std::uint32_t x = 0; x < info.probesX; ++x) {
						const glm::vec3 position = probePosition3D(info, x, y, z);
						const std::size_t probe = (static_cast<std::size_t>(z)
							* info.probesY + y) * info.probesX + x;
						for (std::uint32_t face = 0; face < 6u; ++face) {
							for (std::uint32_t ty = 0; ty < size; ++ty) {
								for (std::uint32_t tx = 0; tx < size; ++tx) {
									grid[probe * directions
									     + cubeTexelIndex(face, tx, ty, size)] =
										traceRadianceInterval(field, position,
											cubeTexelDirection(face, tx, ty, size),
											info.rangeStart, span, steps);
								}
							}
						}
					}
				}
			}
		} else {
			// Higher levels are derived: shift the finer level by its own span and resample.
			deriveVolumeLevel(chain, index, grid);
		}
		chain.levels.push_back(std::move(grid));
	}
	return chain;
}

RadianceInterval mergeRadianceCascades(const RadianceCascadeChain& chain, glm::vec3 position,
		glm::vec3 direction)
{
	if (chain.ladder.empty()) {
		return RadianceInterval {};
	}
	RadianceInterval merged;
	bool first = true;
	for (std::uint32_t level = 0; level < chain.ladder.size(); ++level) {
		const RadianceInterval interval = sampleRadianceCascade(chain, level, position, direction);
		if (first) {
			merged = interval;
			first = false;
		} else {
			merged = mergeRadianceIntervals(merged, interval);
		}
	}
	return merged;
}

glm::fvec3 diffuseRadiance(const RadianceCascadeChain& chain, glm::vec3 position)
{
	if (chain.ladder.empty()) {
		return glm::fvec3(0.0f);
	}
	glm::fvec3 sum(0.0f);
	for (const glm::fvec3& axis : cubeAxes()) {
		sum += mergeRadianceCascades(chain, position, axis).radiance;
	}
	return sum / static_cast<float>(6u);
}

float radianceCascadeTexelAngle(const RadianceCascadeLevel& level) noexcept
{
	const float angular = static_cast<float>(std::max(level.angularCount, 1u));
	// Flatland: the fan wraps the whole turn. Volume: one cube face spans pi/2 across its edge.
	return (level.domain == RadianceCascadeDomain::Volume ? 0.5f * kPi : kTwoPi) / angular;
}

std::uint32_t radianceCascadeConeLevel(const RadianceCascadeChain& chain, float coneWidth) noexcept
{
	if (chain.ladder.empty()) {
		return 0u;
	}
	const float width = std::clamp(coneWidth, 0.0f, kPi);
	for (std::uint32_t index = 0; index < chain.ladder.size(); ++index) {
		if (radianceCascadeTexelAngle(chain.ladder[index]) <= width) {
			return index;
		}
	}
	// No cascade resolves the cone: use the finest data there is, i.e. the whole ladder.
	return static_cast<std::uint32_t>(chain.ladder.size() - 1u);
}

RadianceInterval specularRadiance(const RadianceCascadeChain& chain, glm::vec2 position,
		float angle, float coneWidth)
{
	if (chain.ladder.empty()) {
		return RadianceInterval {};
	}
	const std::uint32_t last = radianceCascadeConeLevel(chain, coneWidth);
	RadianceInterval merged;
	for (std::uint32_t level = 0; level <= last; ++level) {
		const RadianceInterval interval = sampleRadianceCascade(chain, level, position, angle);
		merged = level == 0u ? interval : mergeRadianceIntervals(merged, interval);
	}
	return merged;
}

RadianceInterval specularRadiance(const RadianceCascadeChain& chain, glm::vec3 position,
		glm::vec3 direction, float coneWidth)
{
	if (chain.ladder.empty()) {
		return RadianceInterval {};
	}
	const std::uint32_t last = radianceCascadeConeLevel(chain, coneWidth);
	RadianceInterval merged;
	for (std::uint32_t level = 0; level <= last; ++level) {
		const RadianceInterval interval = sampleRadianceCascade(chain, level, position, direction);
		merged = level == 0u ? interval : mergeRadianceIntervals(merged, interval);
	}
	return merged;
}

namespace {

/// @brief True when two chains hold the same interval arrays: same levels, same layout, same size.
bool sameCascadeShape(const RadianceCascadeChain& left, const RadianceCascadeChain& right) noexcept
{
	if (left.levels.size() != right.levels.size() || left.ladder.size() != right.ladder.size()) {
		return false;
	}
	for (std::size_t index = 0; index < left.levels.size(); ++index) {
		if (left.levels[index].size() != right.levels[index].size()) {
			return false;
		}
		const RadianceCascadeLevel& a = left.ladder[index];
		const RadianceCascadeLevel& b = right.ladder[index];
		if (a.domain != b.domain || a.probesX != b.probesX || a.probesY != b.probesY
		    || a.probesZ != b.probesZ || a.angularCount != b.angularCount) {
			return false;
		}
	}
	return true;
}

} // namespace

RadianceCascadeChain blendRadianceCascades(const RadianceCascadeChain& previous,
		const RadianceCascadeChain& current, float alpha)
{
	const float weight = std::clamp(alpha, 0.0f, 1.0f);
	if (weight >= 1.0f || !sameCascadeShape(previous, current)) {
		return current;
	}
	RadianceCascadeChain blended = current;
	for (std::size_t level = 0; level < blended.levels.size(); ++level) {
		const std::vector<RadianceInterval>& history = previous.levels[level];
		std::vector<RadianceInterval>& out = blended.levels[level];
		for (std::size_t texel = 0; texel < out.size(); ++texel) {
			out[texel].radiance = glm::mix(history[texel].radiance, out[texel].radiance, weight);
			out[texel].transmittance = glm::mix(history[texel].transmittance,
							    out[texel].transmittance, weight);
		}
	}
	return blended;
}

RadianceCascadeCost radianceCascadeCost(const std::vector<RadianceCascadeLevel>& ladder,
		const RadianceCascadeSettings& settings, std::uint32_t fieldCells)
{
	RadianceCascadeCost cost;
	if (ladder.empty()) {
		return cost;
	}
	cost.dispatches = static_cast<std::uint32_t>(ladder.size());
	cost.traceInvocations = ladder.front().texels();
	for (std::size_t index = 0; index < ladder.size(); ++index) {
		const RadianceCascadeLevel& level = ladder[index];
		cost.intervalWrites += level.texels();
		if (index == 0u) {
			continue;
		}
		// The corners a derived texel reads: probes x directions, 2 in each axis of each.
		const std::uint32_t corners = level.domain == RadianceCascadeDomain::Volume ? 32u : 8u;
		cost.deriveInvocations += level.texels();
		cost.deriveReads += level.texels() * corners;
	}
	cost.traceSamples = cost.traceInvocations * std::max(1u, settings.angularCount);
	cost.cascadeBytes = static_cast<std::uint64_t>(cost.intervalWrites) * 16u;
	cost.fieldBytes = static_cast<std::uint64_t>(fieldCells) * 16u;
	cost.trafficBytes = cost.cascadeBytes
		+ static_cast<std::uint64_t>(cost.traceSamples) * 16u
		+ static_cast<std::uint64_t>(cost.deriveReads) * 16u;
	return cost;
}

VoxelRadianceField voxeliseRadianceVolume(const glm::vec3& extent, float cellSize,
		std::span<const RadianceVolumeSource> sources)
{
	if (!(extent.x > 0.0f) || !(extent.y > 0.0f) || !(extent.z > 0.0f) || !(cellSize > 0.0f)) {
		return VoxelRadianceField {};
	}
	const auto cells = [cellSize](float size) {
		return static_cast<std::uint32_t>(std::max(1.0f, std::ceil(size / cellSize)));
	};
	VoxelRadianceField field = VoxelRadianceField::create(cells(extent.x), cells(extent.y),
			cells(extent.z), cellSize);
	for (const RadianceVolumeSource& source : sources) {
		if (source.bounds.isEmpty()) {
			continue;
		}
		// Only the voxels whose centre the box covers: the same nearest-cell rule the trace uses.
		// Voxel `i` sits at `(i + 0.5) * cellSize`, so the span is `ceil(min/c - 0.5)` to
		// `floor(max/c - 0.5)`, clamped to the field; the exact centre test below is the authority.
		const auto span = [](float minimum, float maximum, std::uint32_t count,
				     std::uint32_t& first, std::uint32_t& last) {
			const float worst = static_cast<float>(count) - 1.0f;
			first = static_cast<std::uint32_t>(
				std::clamp(std::ceil(minimum - 0.5f), 0.0f, worst));
			last = static_cast<std::uint32_t>(
				std::clamp(std::floor(maximum - 0.5f), 0.0f, worst));
		};
		std::uint32_t firstX = 0u;
		std::uint32_t lastX = 0u;
		std::uint32_t firstY = 0u;
		std::uint32_t lastY = 0u;
		std::uint32_t firstZ = 0u;
		std::uint32_t lastZ = 0u;
		span(source.bounds.minimum.x / cellSize, source.bounds.maximum.x / cellSize,
				field.width, firstX, lastX);
		span(source.bounds.minimum.y / cellSize, source.bounds.maximum.y / cellSize,
				field.height, firstY, lastY);
		span(source.bounds.minimum.z / cellSize, source.bounds.maximum.z / cellSize,
				field.depth, firstZ, lastZ);
		const float opacity = std::clamp(source.opacity, 0.0f, 1.0f);
		for (std::uint32_t z = firstZ; z <= lastZ && z < field.depth; ++z) {
			for (std::uint32_t y = firstY; y <= lastY && y < field.height; ++y) {
				for (std::uint32_t x = firstX; x <= lastX && x < field.width; ++x) {
					const glm::vec3 centre((static_cast<float>(x) + 0.5f) * cellSize,
							(static_cast<float>(y) + 0.5f) * cellSize,
							(static_cast<float>(z) + 0.5f) * cellSize);
					if (centre.x < source.bounds.minimum.x
					    || centre.x > source.bounds.maximum.x
					    || centre.y < source.bounds.minimum.y
					    || centre.y > source.bounds.maximum.y
					    || centre.z < source.bounds.minimum.z
					    || centre.z > source.bounds.maximum.z) {
						continue;
					}
					const std::size_t index = (static_cast<std::size_t>(z)
						* field.height + y) * field.width + x;
					field.emission[index] += source.emission;
					field.opacity[index] = std::max(field.opacity[index], opacity);
				}
			}
		}
	}
	return field;
}

FlatlandRadianceField flatlandRadianceFieldAt(const VoxelRadianceField& field, std::uint32_t z)
{
	if (z >= field.depth || field.width == 0u || field.height == 0u) {
		return FlatlandRadianceField {};
	}
	FlatlandRadianceField slice = FlatlandRadianceField::create(field.width, field.height,
			field.cellSize);
	for (std::uint32_t y = 0; y < field.height; ++y) {
		for (std::uint32_t x = 0; x < field.width; ++x) {
			const std::size_t source = (static_cast<std::size_t>(z) * field.height + y)
				* field.width + x;
			const std::size_t cell = static_cast<std::size_t>(y) * field.width + x;
			if (source < field.emission.size()) {
				slice.emission[cell] = field.emission[source];
			}
			if (source < field.opacity.size()) {
				slice.opacity[cell] = field.opacity[source];
			}
		}
	}
	return slice;
}

glm::vec3 CascadeIrradianceField::meanRadiance(const glm::vec3& position) const
{
	return chain_ != nullptr ? diffuseRadiance(*chain_, position) : glm::vec3(0.0f);
}

glm::vec3 CascadeIrradianceField::irradiance(const glm::vec3& position,
		const glm::vec3& normal) const
{
	if (chain_ == nullptr || chain_->ladder.empty()) {
		return glm::vec3(0.0f);
	}
	const float length = glm::dot(normal, normal);
	const glm::vec3 unit = length > 1e-12f ? normal / std::sqrt(length) : glm::vec3(0.0f);
	float weightSum = 0.0f;
	glm::vec3 weighted(0.0f);
	for (const glm::fvec3& axis : cubeAxes()) {
		const float weight = glm::dot(unit, axis);
		if (weight <= 0.0f) {
			continue;
		}
		weighted += weight * mergeRadianceCascades(*chain_, position, axis).radiance;
		weightSum += weight;
	}
	// A normal with no support among the six axes (zero, or orthogonal to all of them) has no
	// hemisphere to integrate: answer the direction-independent mean rather than zero.
	if (!(weightSum > 1e-6f)) {
		return meanRadiance(position);
	}
	return weighted / weightSum;
}

RadianceInterval traceScreenRadianceInterval(const ScreenRadianceScene& scene, glm::vec3 origin,
		glm::vec3 direction, float rangeStart, float rangeLength,
		const ScreenRadianceTrace& trace)
{
	RadianceInterval interval;
	const float length = glm::dot(direction, direction);
	if (!(length > 1e-12f) || !(rangeLength > 0.0f) || trace.steps == 0u
	    || scene.width == 0u || scene.height == 0u
	    || scene.depth.size() < static_cast<std::size_t>(scene.width) * scene.height) {
		return interval;
	}
	const glm::vec3 unit = direction / std::sqrt(length);
	const float step = rangeLength / static_cast<float>(trace.steps);
	for (std::uint32_t index = 0; index < trace.steps; ++index) {
		const float distance = rangeStart + (static_cast<float>(index) + 0.5f) * step;
		const glm::vec4 clip = scene.viewProjection
			* glm::vec4(origin + unit * distance, 1.0f);
		if (!(clip.w > 1e-6f)) {
			continue;
		}
		const glm::vec3 ndc = glm::vec3(clip) / clip.w;
		const float u = ndc.x * 0.5f + 0.5f;
		const float v = 0.5f - ndc.y * 0.5f;
		if (u < 0.0f || u >= 1.0f || v < 0.0f || v >= 1.0f) {
			continue;
		}
		const std::uint32_t x = std::min(static_cast<std::uint32_t>(u * scene.width),
				scene.width - 1u);
		const std::uint32_t y = std::min(static_cast<std::uint32_t>(v * scene.height),
				scene.height - 1u);
		const std::size_t pixel = static_cast<std::size_t>(y) * scene.width + x;
		// In front of the recorded surface by more than the tolerance: empty space, keep marching.
		if (ndc.z < scene.depth[pixel] - trace.tolerance) {
			continue;
		}
		// The first sample at or behind the surface is the hit: its pixel's emission, and the
		// interval ends there.
		if (pixel < scene.emission.size()) {
			interval.radiance = glm::max(scene.emission[pixel], glm::fvec3(0.0f));
		}
		interval.transmittance = 0.0f;
		return interval;
	}
	return interval;
}

RadianceCascadeChain buildScreenRadianceChain(const ScreenRadianceScene& scene,
		const glm::vec3& extent, const RadianceCascadeSettings& settings,
		const ScreenRadianceTrace& trace)
{
	RadianceCascadeChain chain;
	chain.settings = settings;
	chain.settings.domain = RadianceCascadeDomain::Volume;
	// The ladder's probes come from the world extent and the probe spacing, exactly as they do
	// for a voxel field whose cells are one unit wide.
	const auto extentCells = [](float size) {
		return static_cast<std::uint32_t>(std::max(1.0f, std::ceil(size)));
	};
	chain.ladder = radianceCascadeLadder(chain.settings, extentCells(extent.x),
			extentCells(extent.y), extentCells(extent.z));
	chain.levels.reserve(chain.ladder.size());
	if (chain.ladder.empty()) {
		return chain;
	}
	// Level 0 is the only traced level: every probe, every cube-map texel, one span against the
	// screen-space scene.
	const RadianceCascadeLevel& first = chain.ladder.front();
	const std::uint32_t directions = first.directionsPerProbe();
	const std::uint32_t size = first.angularCount;
	const float span = first.rangeEnd - first.rangeStart;
	std::vector<RadianceInterval> traced(static_cast<std::size_t>(first.probes()) * directions);
	for (std::uint32_t z = 0; z < first.probesZ; ++z) {
		for (std::uint32_t y = 0; y < first.probesY; ++y) {
			for (std::uint32_t x = 0; x < first.probesX; ++x) {
				const glm::vec3 position = probePosition3D(first, x, y, z);
				const std::size_t probe = (static_cast<std::size_t>(z) * first.probesY + y)
					* first.probesX + x;
				for (std::uint32_t face = 0; face < 6u; ++face) {
					for (std::uint32_t ty = 0; ty < size; ++ty) {
						for (std::uint32_t tx = 0; tx < size; ++tx) {
							traced[probe * directions
							       + cubeTexelIndex(face, tx, ty, size)] =
								traceScreenRadianceInterval(scene, position,
									cubeTexelDirection(face, tx, ty, size),
									first.rangeStart, span, trace);
						}
					}
				}
			}
		}
	}
	chain.levels.push_back(std::move(traced));
	// Every higher level is derived from the level before it, exactly as the voxel builder does.
	for (std::uint32_t index = 1u; index < chain.ladder.size(); ++index) {
		const RadianceCascadeLevel& info = chain.ladder[index];
		std::vector<RadianceInterval> derived(
			static_cast<std::size_t>(info.probes()) * info.directionsPerProbe());
		deriveVolumeLevel(chain, index, derived);
		chain.levels.push_back(std::move(derived));
	}
	return chain;
}

std::vector<RadianceCascadeReadoutEntry> radianceCascadeReadout(
		const std::vector<RadianceCascadeLevel>& ladder)
{
	const std::size_t levels = std::min<std::size_t>(ladder.size(),
			RadianceCascadeReadoutMaxLevels);
	std::vector<RadianceCascadeReadoutEntry> entries(1u + levels);
	std::uint32_t offset = 0u;
	for (std::size_t index = 0; index < ladder.size(); ++index) {
		const RadianceCascadeLevel& level = ladder[index];
		if (index < levels) {
			RadianceCascadeReadoutEntry& entry = entries[1u + index];
			entry.layout = glm::uvec4(level.probesX, level.probesY, level.probesZ,
					level.angularCount);
			entry.offset = glm::uvec4(offset, 0u, 0u, 0u);
			entry.range = glm::fvec4(level.probeSpacing, level.rangeStart, level.rangeEnd, 0.0f);
		}
		offset += level.texels();
	}
	// The header: entry count and the total intervals of the levels the descriptor describes.
	entries[0].layout = glm::uvec4(static_cast<std::uint32_t>(levels), offset, 0u, 0u);
	return entries;
}

namespace {

/** @brief The compute block `radiance_cascade.comp.hlsl` reads; 80 bytes. */
struct CascadeUniforms {
	/** @brief `x` level index, `y` mode (0 trace, 1 merge), `z` probesX, `w` probesY. */
	glm::uvec4 levelInfo { 0u };
	/** @brief `x` angularCount, `y` previous angular count, `z` result offset, `w` previous offset. */
	glm::uvec4 angularInfo { 0u };
	/** @brief `x` rangeStart, `y` span, `z` probeSpacing, `w` previous probe spacing. */
	glm::vec4 rangeInfo { 0.0f };
	/** @brief `x` previous probesX, `y` previous probesY, `z` field width, `w` field height. */
	glm::uvec4 previousInfo { 0u };
	/** @brief `x` field cell size, `y` trace steps, `z`/`w` reserved. */
	glm::vec4 fieldInfo { 0.0f };
};
static_assert(sizeof(CascadeUniforms) == 80,
	      "the cascade block must stay one 80-byte storage block");

struct CascadeLayout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::StorageBufferBindingLayout, 3> storage { {
		Kld::StorageBufferBindingLayout { 0, 16, Kld::StorageAccess::ReadWrite,
			Kld::ShaderStage::Compute },
		Kld::StorageBufferBindingLayout { 1, 16, Kld::StorageAccess::ReadOnly,
			Kld::ShaderStage::Compute },
		Kld::StorageBufferBindingLayout { 2, 80, Kld::StorageAccess::ReadOnly,
			Kld::ShaderStage::Compute },
	} };
	Kld::PipelineBindingLayout binding {};
};

/** @brief The compute block `radiance_cascade3d.comp.hlsl` reads; 96 bytes. */
struct VolumeCascadeUniforms {
	/** @brief `x` level index, `y` mode (0 trace, 1 merge), `z` probesX, `w` probesY. */
	glm::uvec4 levelInfo { 0u };
	/** @brief `x` probesZ, `y` angularCount (face edge), `z` result offset, `w` previous offset. */
	glm::uvec4 levelInfo2 { 0u };
	/** @brief `x/y/z` previous probes, `w` previous angularCount. */
	glm::uvec4 previousInfo { 0u };
	/** @brief `x` rangeStart, `y` span, `z` probeSpacing, `w` previous probe spacing. */
	glm::vec4 rangeInfo { 0.0f };
	/** @brief `x/y/z` field dimensions in voxels, `w` trace steps (as a uint). */
	glm::uvec4 fieldInfo { 0u };
	/** @brief `x` field cell size, `y/z/w` reserved. */
	glm::vec4 fieldInfo2 { 0.0f };
};
static_assert(sizeof(VolumeCascadeUniforms) == 96,
	      "the volume cascade block must stay one 96-byte storage block");

struct VolumeCascadeLayout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::StorageBufferBindingLayout, 3> storage { {
		Kld::StorageBufferBindingLayout { 0, 16, Kld::StorageAccess::ReadWrite,
			Kld::ShaderStage::Compute },
		Kld::StorageBufferBindingLayout { 1, 16, Kld::StorageAccess::ReadOnly,
			Kld::ShaderStage::Compute },
		Kld::StorageBufferBindingLayout { 2, 96, Kld::StorageAccess::ReadOnly,
			Kld::ShaderStage::Compute },
	} };
	Kld::PipelineBindingLayout binding {};
};

} // namespace

/** @brief The 16-byte block `radiance_cascade_temporal.comp.hlsl` reads. */
struct TemporalUniforms {
	/** @brief Intervals in both buffers. */
	std::uint32_t count { 0u };
	/** @brief Weight of the current frame in `[0, 1]`. */
	float blend { 1.0f };
	std::uint32_t reserved0 { 0u };
	std::uint32_t reserved1 { 0u };
};
static_assert(sizeof(TemporalUniforms) == 16,
	      "the temporal block must stay one 16-byte storage block");

struct TemporalLayout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::StorageBufferBindingLayout, 3> storage { {
		Kld::StorageBufferBindingLayout { 0, 16, Kld::StorageAccess::ReadWrite,
			Kld::ShaderStage::Compute },
		Kld::StorageBufferBindingLayout { 1, 16, Kld::StorageAccess::ReadWrite,
			Kld::ShaderStage::Compute },
		Kld::StorageBufferBindingLayout { 2, 16, Kld::StorageAccess::ReadOnly,
			Kld::ShaderStage::Compute },
	} };
	Kld::PipelineBindingLayout binding {};
};

/** @brief The temporal pass's pipeline, history buffer and block, for a chain of @p cascadeBytes. */
struct TemporalResources {
	Lotte::ComputePipeline pipeline {};
	Buffer history {};
	Buffer uniforms {};
};

TemporalResources createTemporalResources(ResourceFactory& factory, std::uint32_t cascadeBytes)
{
	TemporalResources resources;
	auto layout = std::make_shared<TemporalLayout>();
	layout->shader = embeddedShader("radiance_cascade_temporal.comp").descriptor();
	layout->storage[0].size = cascadeBytes;
	layout->storage[1].size = cascadeBytes;
	layout->storage[2].size = static_cast<std::uint32_t>(sizeof(TemporalUniforms));
	layout->binding.storageBuffers = layout->storage.data();
	layout->binding.storageBufferCount = static_cast<std::uint32_t>(layout->storage.size());
	factory.retain(layout);
	resources.pipeline = factory.createComputePipeline("LotteRadianceCascadeTemporal",
			&layout->shader, &layout->binding);
	resources.history = factory.createBuffer(cascadeBytes, Kld::BUFFER_USAGE_STORAGE);
	resources.uniforms = factory.createBuffer(layout->storage[2].size, Kld::BUFFER_USAGE_STORAGE);
	// The vacuum interval `(0, 0, 0, 1)`: no radiance, full transmittance. A caller that never
	// sets the blend to 1 starts from an empty history rather than from zeros that would eat the
	// transmittance on the first frames.
	const std::size_t intervals = static_cast<std::size_t>(cascadeBytes / sizeof(glm::fvec4));
	const std::vector<glm::fvec4> vacuum(intervals, glm::fvec4(0.0f, 0.0f, 0.0f, 1.0f));
	resources.history.update(0, cascadeBytes, vacuum.data());
	return resources;
}

RadianceCascadePass::RadianceCascadePass() = default;
RadianceCascadePass::~RadianceCascadePass() = default;
RadianceCascadePass::RadianceCascadePass(RadianceCascadePass&&) noexcept = default;
RadianceCascadePass& RadianceCascadePass::operator=(RadianceCascadePass&&) noexcept = default;

RadianceCascadePass RadianceCascadePass::create(ResourceFactory& factory,
		const FlatlandRadianceField& field, const RadianceCascadeSettings& settings,
		const RadianceCascadeTemporal& temporal)
{
	if (field.width == 0u || field.height == 0u) {
		throw std::invalid_argument("RadianceCascadePass: the field is empty");
	}
	if (settings.cascadeCount == 0u) {
		throw std::invalid_argument("RadianceCascadePass: the settings have no cascade");
	}
	RadianceCascadePass pass;
	pass.factory_ = &factory;
	pass.temporal_ = temporal;
	pass.fieldWidth_ = field.width;
	pass.fieldHeight_ = field.height;
	pass.fieldCellSize_ = field.cellSize > 0.0f ? field.cellSize : 1.0f;
	// The field decides the domain: a flatland field always builds a flatland ladder.
	RadianceCascadeSettings ladderSettings = settings;
	ladderSettings.domain = RadianceCascadeDomain::Flatland;
	pass.domain_ = RadianceCascadeDomain::Flatland;
	pass.ladder_ = radianceCascadeLadder(ladderSettings, field.width, field.height);
	for (const RadianceCascadeLevel& level : pass.ladder_) {
		pass.totalTexels_ += level.texels();
	}
	const std::uint32_t cascadeBytes = pass.totalTexels_
		* static_cast<std::uint32_t>(sizeof(glm::fvec4));
	const std::uint32_t fieldBytes = field.width * field.height
		* static_cast<std::uint32_t>(sizeof(glm::fvec4));
	auto layout = std::make_shared<CascadeLayout>();
	layout->shader = embeddedShader("radiance_cascade.comp").descriptor();
	layout->storage[0].size = cascadeBytes;
	layout->storage[1].size = fieldBytes;
	layout->storage[2].size = static_cast<std::uint32_t>(sizeof(CascadeUniforms));
	layout->binding.storageBuffers = layout->storage.data();
	layout->binding.storageBufferCount = static_cast<std::uint32_t>(layout->storage.size());
	factory.retain(layout);
	pass.pipeline_ = factory.createComputePipeline("LotteRadianceCascade", &layout->shader,
		&layout->binding);
	pass.field_ = factory.createBuffer(fieldBytes, Kld::BUFFER_USAGE_STORAGE);
	pass.cascade_ = factory.createBuffer(cascadeBytes, Kld::BUFFER_USAGE_STORAGE);
	pass.uniforms_ = factory.createBuffer(layout->storage[2].size, Kld::BUFFER_USAGE_STORAGE);
	// One `float4` per cell: emission rgb, opacity in `a` - what the trace mode samples.
	std::vector<glm::fvec4> cells(static_cast<std::size_t>(field.width) * field.height);
	for (std::size_t index = 0; index < cells.size(); ++index) {
		const glm::fvec3 cellEmission = index < field.emission.size()
			? field.emission[index] : glm::fvec3(0.0f);
		const float cellOpacity = index < field.opacity.size() ? field.opacity[index] : 0.0f;
		cells[index] = glm::fvec4(cellEmission, cellOpacity);
	}
	pass.field_.update(0, fieldBytes, cells.data());
	if (pass.temporal_.enabled) {
		pass.temporal_.blend = std::clamp(pass.temporal_.blend, 0.0f, 1.0f);
		TemporalResources resources = createTemporalResources(factory, cascadeBytes);
		pass.temporalPipeline_ = std::move(resources.pipeline);
		pass.history_ = std::move(resources.history);
		pass.temporalUniforms_ = std::move(resources.uniforms);
	}
	return pass;
}

RadianceCascadePass RadianceCascadePass::create(ResourceFactory& factory,
		const VoxelRadianceField& field, const RadianceCascadeSettings& settings,
		const RadianceCascadeTemporal& temporal)
{
	if (field.width == 0u || field.height == 0u || field.depth == 0u) {
		throw std::invalid_argument("RadianceCascadePass: the volume is empty");
	}
	if (settings.cascadeCount == 0u) {
		throw std::invalid_argument("RadianceCascadePass: the settings have no cascade");
	}
	RadianceCascadePass pass;
	pass.factory_ = &factory;
	pass.temporal_ = temporal;
	pass.domain_ = RadianceCascadeDomain::Volume;
	pass.fieldWidth_ = field.width;
	pass.fieldHeight_ = field.height;
	pass.fieldDepth_ = field.depth;
	pass.fieldCellSize_ = field.cellSize > 0.0f ? field.cellSize : 1.0f;
	// The field decides the domain: a voxel field always builds a volume ladder.
	RadianceCascadeSettings ladderSettings = settings;
	ladderSettings.domain = RadianceCascadeDomain::Volume;
	pass.ladder_ = radianceCascadeLadder(ladderSettings, field.width, field.height, field.depth);
	for (const RadianceCascadeLevel& level : pass.ladder_) {
		pass.totalTexels_ += level.texels();
	}
	const std::uint32_t cascadeBytes = pass.totalTexels_
		* static_cast<std::uint32_t>(sizeof(glm::fvec4));
	const std::uint32_t fieldBytes = field.width * field.height * field.depth
		* static_cast<std::uint32_t>(sizeof(glm::fvec4));
	auto layout = std::make_shared<VolumeCascadeLayout>();
	layout->shader = embeddedShader("radiance_cascade3d.comp").descriptor();
	layout->storage[0].size = cascadeBytes;
	layout->storage[1].size = fieldBytes;
	layout->storage[2].size = static_cast<std::uint32_t>(sizeof(VolumeCascadeUniforms));
	layout->binding.storageBuffers = layout->storage.data();
	layout->binding.storageBufferCount = static_cast<std::uint32_t>(layout->storage.size());
	factory.retain(layout);
	pass.pipeline_ = factory.createComputePipeline("LotteRadianceCascade3D", &layout->shader,
		&layout->binding);
	pass.field_ = factory.createBuffer(fieldBytes, Kld::BUFFER_USAGE_STORAGE);
	pass.cascade_ = factory.createBuffer(cascadeBytes, Kld::BUFFER_USAGE_STORAGE);
	pass.uniforms_ = factory.createBuffer(layout->storage[2].size, Kld::BUFFER_USAGE_STORAGE);
	// One `float4` per voxel: emission rgb, opacity in `a` - what the trace mode samples.
	std::vector<glm::fvec4> cells(static_cast<std::size_t>(field.width) * field.height
		* field.depth);
	for (std::size_t index = 0; index < cells.size(); ++index) {
		const glm::fvec3 cellEmission = index < field.emission.size()
			? field.emission[index] : glm::fvec3(0.0f);
		const float cellOpacity = index < field.opacity.size() ? field.opacity[index] : 0.0f;
		cells[index] = glm::fvec4(cellEmission, cellOpacity);
	}
	pass.field_.update(0, fieldBytes, cells.data());
	if (pass.temporal_.enabled) {
		pass.temporal_.blend = std::clamp(pass.temporal_.blend, 0.0f, 1.0f);
		TemporalResources resources = createTemporalResources(factory, cascadeBytes);
		pass.temporalPipeline_ = std::move(resources.pipeline);
		pass.history_ = std::move(resources.history);
		pass.temporalUniforms_ = std::move(resources.uniforms);
	}
	return pass;
}

void RadianceCascadePass::setTemporalBlend(float blend) noexcept
{
	if (temporal_.enabled) {
		temporal_.blend = std::clamp(blend, 0.0f, 1.0f);
	}
}

void RadianceCascadePass::record(CommandBuffer& commands)
{
	recordLevels(commands, 0u);
}

void RadianceCascadePass::recordDerived(CommandBuffer& commands)
{
	recordLevels(commands, 1u);
}

void RadianceCascadePass::recordLevels(CommandBuffer& commands, std::uint32_t firstLevel)
{
	if (!isValid() || factory_ == nullptr) {
		return;
	}
	// Offsets of the first level this call records: a derived-only record still has to address the
	// slices the earlier levels occupy in the shared interval buffer.
	std::uint32_t firstOffset = 0;
	for (std::uint32_t index = 0; index < firstLevel && index < ladder_.size(); ++index) {
		firstOffset += ladder_[index].texels();
	}
	const std::uint32_t firstPrevious = firstLevel == 0u || firstLevel > ladder_.size()
		? 0u : firstOffset - ladder_[firstLevel - 1u].texels();
	// The temporal blend, recorded after the ladder: `blendRadianceCascades`'s GPU twin, one
	// flat dispatch over every interval of the chain.
	const auto recordTemporalBlend = [this, &commands]() {
		if (!temporal_.enabled || temporalPipeline_.id() == 0) {
			return;
		}
		TemporalUniforms block {};
		block.count = totalTexels_;
		block.blend = temporal_.blend;
		temporalUniforms_.update(0, static_cast<std::uint32_t>(sizeof(TemporalUniforms)),
					  &block);
		const std::uint32_t bytes = totalTexels_
			* static_cast<std::uint32_t>(sizeof(glm::fvec4));
		const std::uint32_t groups = std::max((totalTexels_ + 63u) / 64u, 1u);
		commands.push({ Kld::Opcode::BindComputePipeline,
			{ .opBindComputePipeline = { temporalPipeline_.id() } } });
		commands.push({ Kld::Opcode::BindStorageBuffer,
			{ .opBindStorageBuffer = { 0, cascade_.id(), 0, bytes,
				Kld::StorageAccess::ReadWrite } } });
		commands.push({ Kld::Opcode::BindStorageBuffer,
			{ .opBindStorageBuffer = { 1, history_.id(), 0, bytes,
				Kld::StorageAccess::ReadWrite } } });
		commands.push({ Kld::Opcode::BindStorageBuffer,
			{ .opBindStorageBuffer = { 2, temporalUniforms_.id(), 0,
				static_cast<std::uint32_t>(sizeof(TemporalUniforms)),
				Kld::StorageAccess::ReadOnly } } });
		commands.push({ Kld::Opcode::DispatchCompute,
			{ .opDispatchCompute = { groups, 1u, 1u } } });
	};
	if (domain_ == RadianceCascadeDomain::Volume) {
		// One dispatch per cascade, `radiance_cascade3d.comp`: trace level 0, derive the rest.
		std::uint32_t offset = firstOffset;
		std::uint32_t previousOffset = firstPrevious;
		for (std::uint32_t index = firstLevel; index < ladder_.size(); ++index) {
			const RadianceCascadeLevel& level = ladder_[index];
			const bool traced = index == 0u;
			const RadianceCascadeLevel* finer = traced ? nullptr : &ladder_[index - 1u];
			VolumeCascadeUniforms block {};
			block.levelInfo = glm::uvec4(index, traced ? 0u : 1u, level.probesX,
						      level.probesY);
			block.levelInfo2 = glm::uvec4(level.probesZ, level.angularCount, offset,
						       previousOffset);
			block.previousInfo = glm::uvec4(finer != nullptr ? finer->probesX : 0u,
							 finer != nullptr ? finer->probesY : 0u,
							 finer != nullptr ? finer->probesZ : 0u,
							 finer != nullptr ? finer->angularCount
									   : level.angularCount);
			block.rangeInfo = glm::vec4(level.rangeStart, level.rangeEnd - level.rangeStart,
						      level.probeSpacing,
						      finer != nullptr ? finer->probeSpacing
								       : level.probeSpacing);
			block.fieldInfo = glm::uvec4(fieldWidth_, fieldHeight_, fieldDepth_,
						       std::max(1u, ladder_.front().angularCount));
			block.fieldInfo2 = glm::vec4(fieldCellSize_, 0.0f, 0.0f, 0.0f);
			uniforms_.update(0, static_cast<std::uint32_t>(sizeof(VolumeCascadeUniforms)),
					  &block);
			const std::uint32_t items = level.texels();
			const std::uint32_t groups = std::max((items + 63u) / 64u, 1u);
			commands.push({ Kld::Opcode::BindComputePipeline,
				{ .opBindComputePipeline = { pipeline_.id() } } });
			commands.push({ Kld::Opcode::BindStorageBuffer,
				{ .opBindStorageBuffer = { 0, cascade_.id(), 0,
					totalTexels_ * static_cast<std::uint32_t>(sizeof(glm::fvec4)),
					Kld::StorageAccess::ReadWrite } } });
			commands.push({ Kld::Opcode::BindStorageBuffer,
				{ .opBindStorageBuffer = { 1, field_.id(), 0,
					fieldWidth_ * fieldHeight_ * fieldDepth_
						* static_cast<std::uint32_t>(sizeof(glm::fvec4)),
					Kld::StorageAccess::ReadOnly } } });
			commands.push({ Kld::Opcode::BindStorageBuffer,
				{ .opBindStorageBuffer = { 2, uniforms_.id(), 0,
					static_cast<std::uint32_t>(sizeof(VolumeCascadeUniforms)),
					Kld::StorageAccess::ReadOnly } } });
			commands.push({ Kld::Opcode::DispatchCompute,
				{ .opDispatchCompute = { groups, 1u, 1u } } });
			previousOffset = offset;
			offset += level.texels();
		}
		recordTemporalBlend();
		return;
	}
	std::uint32_t offset = firstOffset;
	std::uint32_t previousOffset = firstPrevious;
	for (std::uint32_t index = firstLevel; index < ladder_.size(); ++index) {
		const RadianceCascadeLevel& level = ladder_[index];
		const bool traced = index == 0u;
		const RadianceCascadeLevel* finer = traced ? nullptr : &ladder_[index - 1u];
		CascadeUniforms block {};
		block.levelInfo = glm::uvec4(index, traced ? 0u : 1u, level.probesX, level.probesY);
		block.angularInfo = glm::uvec4(level.angularCount,
			finer != nullptr ? finer->angularCount : level.angularCount, offset,
			previousOffset);
		block.rangeInfo = glm::vec4(level.rangeStart, level.rangeEnd - level.rangeStart,
			level.probeSpacing, finer != nullptr ? finer->probeSpacing : level.probeSpacing);
		block.previousInfo = glm::uvec4(finer != nullptr ? finer->probesX : 0u,
			finer != nullptr ? finer->probesY : 0u, fieldWidth_, fieldHeight_);
		block.fieldInfo = glm::vec4(fieldCellSize_,
			static_cast<float>(std::max(1u, ladder_.front().angularCount)), 0.0f, 0.0f);
		uniforms_.update(0, static_cast<std::uint32_t>(sizeof(CascadeUniforms)), &block);
		const std::uint32_t items = level.texels();
		const std::uint32_t groups = std::max((items + 63u) / 64u, 1u);
		commands.push({ Kld::Opcode::BindComputePipeline,
			{ .opBindComputePipeline = { pipeline_.id() } } });
		commands.push({ Kld::Opcode::BindStorageBuffer,
			{ .opBindStorageBuffer = { 0, cascade_.id(), 0,
				totalTexels_ * static_cast<std::uint32_t>(sizeof(glm::fvec4)),
				Kld::StorageAccess::ReadWrite } } });
		commands.push({ Kld::Opcode::BindStorageBuffer,
			{ .opBindStorageBuffer = { 1, field_.id(), 0,
				fieldWidth_ * fieldHeight_ * static_cast<std::uint32_t>(sizeof(glm::fvec4)),
				Kld::StorageAccess::ReadOnly } } });
		commands.push({ Kld::Opcode::BindStorageBuffer,
			{ .opBindStorageBuffer = { 2, uniforms_.id(), 0,
				static_cast<std::uint32_t>(sizeof(CascadeUniforms)),
				Kld::StorageAccess::ReadOnly } } });
		commands.push({ Kld::Opcode::DispatchCompute,
			{ .opDispatchCompute = { groups, 1u, 1u } } });
		previousOffset = offset;
		offset += level.texels();
	}
	recordTemporalBlend();
}


namespace {

/** @brief The block `radiance_cascade_producer.comp.hlsl` reads; 176 bytes. */
struct ProducerUniforms {
	glm::mat4 viewProjection { 1.0f };
	glm::mat4 inverseViewProjection { 1.0f };
	/** @brief `x` probesX, `y` probesY, `z` probesZ, `w` angularCount (face edge). */
	glm::fvec4 levelInfo { 0.0f };
	/** @brief `x` probeSpacing, `y` rangeStart, `z` span, `w` trace steps. */
	glm::fvec4 rangeInfo { 0.0f };
	/** @brief `x` normalized-depth hit tolerance, `y/z/w` reserved. */
	glm::fvec4 traceInfo { 0.0f };
};
static_assert(sizeof(ProducerUniforms) == 176,
	      "the producer block must stay one 176-byte storage block");

struct ProducerLayout {
	Kld::ShaderBinaryDescriptor shader {};
	std::array<Kld::SampledTextureBindingLayout, 2> textures { {
		Kld::SampledTextureBindingLayout { 0, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
		Kld::SampledTextureBindingLayout { 1, Kld::TextureBindingType::Texture2D, 1,
			Kld::ShaderStage::Compute },
	} };
	std::array<Kld::StorageBufferBindingLayout, 2> storage { {
		Kld::StorageBufferBindingLayout { 0, 16, Kld::StorageAccess::ReadWrite,
			Kld::ShaderStage::Compute },
		Kld::StorageBufferBindingLayout { 1, 176, Kld::StorageAccess::ReadOnly,
			Kld::ShaderStage::Compute },
	} };
	Kld::PipelineBindingLayout binding {};
};

} // namespace

RadianceCascadeProducerPass::RadianceCascadeProducerPass() = default;
RadianceCascadeProducerPass::~RadianceCascadeProducerPass() = default;
RadianceCascadeProducerPass::RadianceCascadeProducerPass(RadianceCascadeProducerPass&&) noexcept
	= default;
RadianceCascadeProducerPass& RadianceCascadeProducerPass::operator=(
		RadianceCascadeProducerPass&&) noexcept = default;

RadianceCascadeProducerPass RadianceCascadeProducerPass::create(ResourceFactory& factory,
		const glm::vec3& extent, const RadianceCascadeSettings& settings,
		const ScreenRadianceTraceSettings& trace)
{
	if (!(extent.x > 0.0f) || !(extent.y > 0.0f) || !(extent.z > 0.0f)) {
		throw std::invalid_argument("RadianceCascadeProducerPass: the extent is not positive");
	}
	if (settings.cascadeCount == 0u) {
		throw std::invalid_argument("RadianceCascadeProducerPass: the settings have no cascade");
	}
	RadianceCascadeProducerPass pass;
	pass.trace_ = trace;
	// The chain the producer fills: the voxel pass's ladder, layout and derive, over a field the
	// producer never reads - the screen-space march replaces cascade 0's trace.
	const auto extentCells = [](float size) {
		return static_cast<std::uint32_t>(std::max(1.0f, std::ceil(size)));
	};
	RadianceCascadeSettings volume = settings;
	volume.domain = RadianceCascadeDomain::Volume;
	pass.cascade_ = RadianceCascadePass::create(factory,
			VoxelRadianceField::create(extentCells(extent.x), extentCells(extent.y),
					extentCells(extent.z), 1.0f),
			volume);
	if (!pass.cascade_.isValid()) {
		return pass;
	}
	auto layout = std::make_shared<ProducerLayout>();
	layout->shader = embeddedShader("radiance_cascade_producer.comp").descriptor();
	layout->binding.sampledTextures = layout->textures.data();
	layout->binding.sampledTextureCount =
		static_cast<std::uint32_t>(layout->textures.size());
	layout->binding.storageBuffers = layout->storage.data();
	layout->binding.storageBufferCount = static_cast<std::uint32_t>(layout->storage.size());
	factory.retain(layout);
	pass.pipeline_ = factory.createComputePipeline("LotteRadianceCascadeProducer",
			&layout->shader, &layout->binding);
	pass.uniforms_ = factory.createBuffer(static_cast<std::uint32_t>(sizeof(ProducerUniforms)),
			Kld::BUFFER_USAGE_STORAGE);
	pass.traceItems_ = pass.cascade_.ladder().front().texels();
	return pass;
}

void RadianceCascadeProducerPass::record(CommandBuffer& commands, Kld::HandleId sceneColour,
		Kld::HandleId sceneDepth, const glm::mat4& viewProjection,
		const glm::mat4& inverseViewProjection)
{
	if (!isValid() || cascade_.ladder().empty() || cascade_.cascadeBuffer() == 0u) {
		return;
	}
	const RadianceCascadeLevel& first = cascade_.ladder().front();
	ProducerUniforms block {};
	block.viewProjection = viewProjection;
	block.inverseViewProjection = inverseViewProjection;
	block.levelInfo = glm::fvec4(static_cast<float>(first.probesX),
			static_cast<float>(first.probesY), static_cast<float>(first.probesZ),
			static_cast<float>(first.angularCount));
	block.rangeInfo = glm::fvec4(first.probeSpacing, first.rangeStart,
			first.rangeEnd - first.rangeStart,
			static_cast<float>(std::max(1u, trace_.steps)));
	block.traceInfo = glm::fvec4(trace_.tolerance, 0.0f, 0.0f, 0.0f);
	uniforms_.update(0, static_cast<std::uint32_t>(sizeof(ProducerUniforms)), &block);
	commands.push({ Kld::Opcode::BindComputePipeline,
		{ .opBindComputePipeline = { pipeline_.id() } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 0, sceneColour, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindTexture,
		{ .opBindTexture = { 1, sceneDepth, Kld::TextureBindingType::Texture2D } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 0, cascade_.cascadeBuffer(), 0,
			cascade_.cascadeTexels() * static_cast<std::uint32_t>(sizeof(glm::fvec4)),
			Kld::StorageAccess::ReadWrite } } });
	commands.push({ Kld::Opcode::BindStorageBuffer,
		{ .opBindStorageBuffer = { 1, uniforms_.id(), 0,
			static_cast<std::uint32_t>(sizeof(ProducerUniforms)),
			Kld::StorageAccess::ReadOnly } } });
	const std::uint32_t groups = std::max((traceItems_ + 63u) / 64u, 1u);
	commands.push({ Kld::Opcode::DispatchCompute,
		{ .opDispatchCompute = { groups, 1u, 1u } } });
	// The derive of the levels above cascade 0: the voxel tier's own pass.
	cascade_.recordDerived(commands);
}

} // namespace Gfx
} // namespace Lotte
