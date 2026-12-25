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

} // namespace

std::vector<RadianceCascadeLevel> radianceCascadeLadder(const RadianceCascadeSettings& settings,
		std::uint32_t width, std::uint32_t height)
{
	std::vector<RadianceCascadeLevel> ladder;
	// The ladder only reads the settings; a caller with cascadeCount == 0 gets an empty chain,
	// which the chain builder treats as vacuum and the pass rejects at creation.
	for (std::uint32_t index = 0; index < settings.cascadeCount; ++index) {
		RadianceCascadeLevel level;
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
	chain.settings = settings;
	chain.ladder = radianceCascadeLadder(settings, field.width, field.height);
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

} // namespace

RadianceCascadePass::RadianceCascadePass() = default;
RadianceCascadePass::~RadianceCascadePass() = default;
RadianceCascadePass::RadianceCascadePass(RadianceCascadePass&&) noexcept = default;
RadianceCascadePass& RadianceCascadePass::operator=(RadianceCascadePass&&) noexcept = default;

RadianceCascadePass RadianceCascadePass::create(ResourceFactory& factory,
		const FlatlandRadianceField& field, const RadianceCascadeSettings& settings)
{
	if (field.width == 0u || field.height == 0u) {
		throw std::invalid_argument("RadianceCascadePass: the field is empty");
	}
	if (settings.cascadeCount == 0u) {
		throw std::invalid_argument("RadianceCascadePass: the settings have no cascade");
	}
	RadianceCascadePass pass;
	pass.factory_ = &factory;
	pass.fieldWidth_ = field.width;
	pass.fieldHeight_ = field.height;
	pass.ladder_ = radianceCascadeLadder(settings, field.width, field.height);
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
	return pass;
}

void RadianceCascadePass::record(CommandBuffer& commands)
{
	if (!isValid() || factory_ == nullptr) {
		return;
	}
	std::uint32_t offset = 0;
	std::uint32_t previousOffset = 0;
	for (std::uint32_t index = 0; index < ladder_.size(); ++index) {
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
		block.fieldInfo = glm::vec4(1.0f,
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
}

} // namespace Gfx
} // namespace Lotte
