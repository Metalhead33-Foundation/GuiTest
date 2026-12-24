#ifndef LTEGRASS_HPP
#define LTEGRASS_HPP
/**
 * @file LteGrass.hpp
 * @brief The chunked, GPU-culled grass field: CPU reference, scatter compute and the instanced draw.
 *
 * The card is `docs/graphics/RENDERING_ROADMAP.md` §5.8's content producer on top of the landed
 * instancing, LOD and GPU-cull seams. Its reference is Acerola's *Grass*
 * (<https://github.com/GarrettGunnell/Grass>, MIT): a deterministic grid scatter with jitter, a
 * hash per blade, chunked culling in clip space with an NDC margin, a distance LOD and a scrolling
 * wind field applied below the blade tip. What is *not* Acerola's is the shading (the blades go
 * through `pbr_shading.hlsl`, the same `Material::shadePbr` core the shell pass uses) and the draw
 * layout (see below).
 *
 * @section lte_grass_draw The draw path and why it is one draw per LOD
 *
 * The card's sketch drew one instanced draw per chunk. That needs a per-chunk instance base, and
 * neither portable option exists in Kaldi: Vulkan 1.0 has no base-instance draw parameter (the
 * Vulkan executor rejects `firstInstance != 0`), and a per-chunk storage-buffer offset would need
 * `minStorageBufferOffsetAlignment`, which Kaldi does not track. So the draw here is **one
 * instanced draw per LOD mesh over the whole field**, with two GPU-written views the vertex shader
 * reads:
 *
 * - `GrassScatterPass` (`grass_scatter.comp.hlsl`) writes the `GrassInstance` buffer;
 * - `GpuCullPass` (`gpu_cull.comp.hlsl`, extended with the NDC margin and the distance test) votes
 *   one `CullInstance` per chunk and writes `visibleBuffer()`: `chunk` when the chunk is visible,
 *   `0xFFFFFFFF` when it is not;
 * - `grass.vert.hlsl` derives its chunk from the instance's root position (the same formula as
 *   `grassChunkIndex`), collapses the blade into the clip volume when its chunk is hidden or when
 *   the instance belongs to the *other* LOD's distance half, and bends it by the wind field.
 *
 * Compaction is landed: `grass_cull.comp` votes (chunk visibility from `GpuCullPass`, the LOD half
 * from `grassLodForDistance`) and `grass_compact.comp` prefix-scans 256-thread blocks and reserves
 * the near/far lists with an `InterlockedAdd` on the indirect `instanceCount`, so culled and
 * wrong-LOD blades never reach the vertex stage; the draws are one `DrawIndexedIndirect` per LOD.
 *
 * @section lte_grass_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the clip-space cull vote and the distance test | `Elv::Util::clipBoxVisible`, `Elv::Util::squaredDistance` (`ElvBounds.hpp`, `ElvFrustum.hpp`), `Gfx::CullOptions`/`cullInstances`/`GpuCullPass` (`GFX/LteGpuCulling.hpp`) | a second box culler or a private AABB-distance |
 * | the chunk bounds | `Elv::Util::Aabb` | the card's four-float `vec4` (cannot carry an AABB a culler consumes) |
 * | the scatter noise and the cell hash | `Euph::Util::Noise::latticeGradient2D`, `cellRandom2D` (`EuphNoise.hpp`), HLSL twins `procLatticeGradient2D`/`procCellRandom2D` (`procedural_noise.hlsl`) | a second noise or hash |
 * | the height map sample | `Elv::Util::bilinearSample` (`ElvInterpolation.hpp`) | a private bilinear filter on the CPU |
 * | the LOD thresholds and hysteresis | `screenSpaceError` (`LteInstancing.hpp`), `LodChain`/`LodSelector` (`LteLod.hpp`) | a second level selector |
 * | the frame and material blocks | `Gfx::FrameUniforms`/`frameUniformsOf`, `Material::SurfaceConstants` (`LteForwardPass.hpp`, `LteShading.hpp`) | a second frame or material block |
 * | the blade lighting | `shadeDirectionalPbr` (`pbr_shading.hlsl`, shared with `shell.frag`) | a second GGX copy or a half-Lambert |
 * | the hashed-alpha cutoff | `procInterleavedGradientNoise` (`procedural_noise.hlsl`) | a second dither |
 * | the pass, viewport and rasterizer state | `RenderTarget::beginPass`, `ClipSpaceConventions::halRect`, `RenderStateCache`, `recordBind`/`recordDrawInstanced` | a second draw recorder |
 * | the blade geometry | `MeshData`, `VertexLayoutBuilder` (`LteMeshData.hpp`, `LteVertexFormat.hpp`) | a second mesh type |
 * | `[0, 1]` clamps | `Elv::Util::clamp01` (`ElvMathUtil.hpp`) | a private clamp |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LteForwardPass.hpp>
#include <Lotte/GFX/LteGpuCulling.hpp>
#include <Lotte/GFX/LteInstancing.hpp>
#include <Lotte/GFX/LteLod.hpp>
#include <Lotte/GFX/LteMesh.hpp>
#include <Lotte/GFX/LteMeshData.hpp>
#include <Lotte/GFX/LtePipeline.hpp>
#include <Lotte/GFX/LtePipelineCache.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/GFX/LteVertexFormat.hpp>
#include <Lotte/Material/LteShading.hpp>
#include <Elvavena/Util/Math/ElvBounds.hpp>
#include <Elvavena/Util/Math/ElvFrustum.hpp>
#include <Elvavena/Util/Math/ElvInterpolation.hpp>
#include <Elvavena/Util/Math/ElvMathUtil.hpp>
#include <Euphemy/Util/EuphNoise.hpp>
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace Lotte {
namespace Gfx {

/** @brief The grass field's shape, placement, cull, LOD and wind parameters. */
struct GrassFieldSettings {
	std::uint32_t dimension = 64; ///< Instances per side of the field grid.
	float scale = 1.0f;           ///< Field extent multiplier (applied to `cellSize`).
	float chunkSize = 16.0f;      ///< World units per chunk side.
	float cellSize = 0.25f;       ///< Spacing of the instance grid, world units.
	float jitter = 0.05f;         ///< XZ jitter as a fraction of `cellSize`.
	float minScale = 0.3f;        ///< Shortest blade height, world units (the mesh's unit height scaled).
	float maxScale = 0.6f;        ///< Tallest blade height, world units.
	float cullMargin = 0.2f;      ///< NDC padding of the chunk vote (`0.2` -> `-1.2..1.2`).
	float cullDistance = 80.0f;   ///< Distance cull in world units; zero disables.
	float lodDistance = 40.0f;    ///< Distance beyond which the far mesh draws an instance.
	float windStrength = 1.0f;    ///< Tip offset at full bend, world units.
	float windFrequency = 1.0f;   ///< Wind field frequency and scroll rate.
	std::uint32_t seed = 0u;      ///< Seed of every scatter/wind/cell hash.
	float heightBias = 0.5f;      ///< Height added above the height sample.
};

/**
 * @brief One blade's field record, 32 bytes, the scatter buffer's element.
 *
 * `position.w` is the per-instance hash in `[0, 1)` (rotation and colour variation); the card's
 * `w` scale sits in the named @ref scale field, which is the blade's world height because the blade
 * meshes are authored one unit tall with their root at `y = 0`.
 */
struct GrassInstance {
	glm::fvec4 position { 0.0f }; ///< xyz world root, w per-instance hash in `[0, 1)`.
	glm::fvec2 uv { 0.0f };       ///< World UV across the field, each in `[0, 1]`.
	float displacement = 0.0f;    ///< Height sample at the root.
	float scale = 0.5f;           ///< Blade height in world units.
};
static_assert(sizeof(GrassInstance) == 32,
		"GrassInstance must match the HLSL GrassInstance layout");

/**
 * @brief One chunk of the grid: its coordinate, grid-cell extent, bounds and instance run.
 *
 * The chunk list is complete and grid-ordered (`index = origin.y * chunkCount + origin.x`), empty
 * chunks included, because `grass.vert.hlsl` indexes the cull's visibility buffer with that same
 * chunk id. `first`/`count` index the sorted instance array @ref buildGrassChunks produces.
 */
struct GrassChunk {
	glm::uvec2 origin { 0u };  ///< Chunk coordinate in the chunk grid.
	glm::uvec2 extent { 0u };  ///< Grid cells covered along x and z (the last chunk is clipped).
	Elv::Util::Aabb bounds;    ///< World-space bounds: the chunk's xz rect, y over its blades.
	std::uint32_t first = 0u;  ///< First instance index of the run in the sorted array.
	std::uint32_t count = 0u;  ///< Number of instances in the run.
};

/** @brief A built grass field: the instances, optionally sorted by chunk, and the chunk table. */
struct GrassField {
	std::vector<GrassInstance> instances;
	std::vector<GrassChunk> chunks;
};

/** @brief World-space side length of the field: `dimension * cellSize * scale`. */
[[nodiscard]] inline float grassFieldExtent(const GrassFieldSettings& settings) noexcept
{
	const float cells = float(std::max(settings.dimension, 1u));
	return cells * std::max(settings.cellSize, 0.0f) * std::max(settings.scale, 0.0f);
}

/** @brief Chunks per side: `ceil(extent / chunkSize)`, at least one. */
[[nodiscard]] inline std::uint32_t grassChunkCount(const GrassFieldSettings& settings) noexcept
{
	const float extent = grassFieldExtent(settings);
	if (!(settings.chunkSize > 0.0f) || !(extent > 0.0f)) {
		return 1u;
	}
	return std::max(1u, static_cast<std::uint32_t>(std::ceil(extent / settings.chunkSize)));
}

/** @brief World-space XZ corner of the field: `(-extent/2, -extent/2)`; the field ends at `+extent/2`. */
[[nodiscard]] inline glm::fvec2 grassFieldOrigin(const GrassFieldSettings& settings) noexcept
{
	const float half = 0.5f * grassFieldExtent(settings);
	return glm::fvec2(-half, -half);
}

/**
 * @brief The deterministic grid scatter, the CPU twin of `grass_scatter.comp.hlsl`.
 * @param settings Field shape, jitter, scale range, bias and seed.
 * @param heightAt Callable `float(float x, float z)` giving the terrain height at a world XZ.
 * @return `dimension * dimension` instances in grid order (`gx` fastest).
 *
 * For each grid cell `(gx, gz)` the root starts at
 * `((gx - dimension/2) * cell, (gz - dimension/2) * cell)` (`cell = cellSize * scale`), moves by
 * `jitter * cell` times a signed `latticeGradient2D` sample in each axis, sits at
 * `heightAt(x, z) + heightBias`, and takes `displacement = heightAt(x, z)`, a blade height in
 * `[minScale, maxScale]` from a third gradient sample and a per-instance hash from
 * `Euph::Util::Noise::cellRandom2D(gx, gz, seed)`. The UV is the root's position in `[0, 1]`
 * across the field. Same settings, same sampler, same output - there is no time or random state.
 */
template <typename HeightAt>
[[nodiscard]] inline std::vector<GrassInstance> initialiseGrassField(
		const GrassFieldSettings& settings, HeightAt&& heightAt)
{
	const std::uint32_t dimension = std::max(settings.dimension, 1u);
	const float cell = std::max(settings.cellSize, 0.0f) * std::max(settings.scale, 0.0f);
	const float extent = float(dimension) * cell;
	const float jitter = std::max(settings.jitter, 0.0f) * cell;
	const float minScale = std::min(settings.minScale, settings.maxScale);
	const float maxScale = std::max(settings.minScale, settings.maxScale);
	const float inverseExtent = extent > 0.0f ? 1.0f / extent : 0.0f;
	const std::uint32_t seed = settings.seed;
	std::vector<GrassInstance> instances;
	instances.reserve(std::size_t(dimension) * dimension);
	for (std::uint32_t gz = 0; gz < dimension; ++gz) {
		for (std::uint32_t gx = 0; gx < dimension; ++gx) {
			const float fx = float(gx);
			const float fz = float(gz);
			const float baseX = (fx - 0.5f * float(dimension)) * cell;
			const float baseZ = (fz - 0.5f * float(dimension)) * cell;
			const float jitterX =
				(Euph::Util::Noise::latticeGradient2D(fx * 0.37f, fz * 0.37f, seed) - 0.5f) * 2.0f;
			const float jitterZ = (Euph::Util::Noise::latticeGradient2D(
									   fx * 0.37f + 19.0f, fz * 0.37f + 7.0f, seed + 1u)
								   - 0.5f)
				* 2.0f;
			const float x = baseX + jitterX * jitter;
			const float z = baseZ + jitterZ * jitter;
			const float height = float(heightAt(x, z));
			const float scaleNoise = Euph::Util::Noise::latticeGradient2D(
				fx * 0.23f + 3.0f, fz * 0.23f - 5.0f, seed + 2u);
			const float hash = Euph::Util::Noise::cellRandom2D(
				static_cast<std::int32_t>(gx), static_cast<std::int32_t>(gz), seed);
			GrassInstance instance;
			instance.position = glm::fvec4(x, height + settings.heightBias, z, hash);
			instance.uv = glm::fvec2(
				Elv::Util::clamp01((x + 0.5f * extent) * inverseExtent),
				Elv::Util::clamp01((z + 0.5f * extent) * inverseExtent));
			instance.displacement = height;
			instance.scale = minScale + (maxScale - minScale) * scaleNoise;
			instances.push_back(instance);
		}
	}
	return instances;
}

/**
 * @brief The grid scatter over a flat height map, sampled with `Elv::Util::bilinearSample`.
 * @param settings Field settings.
 * @param heightMap Row-major heights, `width * height` entries.
 * @param width,height Map dimensions in texels.
 * @param heightRange Multiplier applied to the sampled height (for normalised maps).
 * @return The instances, as @ref initialiseGrassField returns them.
 *
 * The sample coordinate is `u * width - 0.5` (texel-centre convention, clamped by
 * `bilinearSample`), which is what hardware bilinear filtering produces for `SampleLevel(uv)` in
 * `grass_scatter.comp.hlsl` - the CPU and GPU scatters therefore read the same texels for the same
 * root position.
 */
[[nodiscard]] inline std::vector<GrassInstance> initialiseGrassField(
		const GrassFieldSettings& settings, std::span<const float> heightMap,
		std::uint32_t width, std::uint32_t height, float heightRange = 1.0f)
{
	const float extent = grassFieldExtent(settings);
	const float inverseExtent = extent > 0.0f ? 1.0f / extent : 0.0f;
	const float maxX = width > 0 ? float(width - 1) : 0.0f;
	const float maxY = height > 0 ? float(height - 1) : 0.0f;
	return initialiseGrassField(settings, [&](float x, float z) {
		const float u = Elv::Util::clamp01((x + 0.5f * extent) * inverseExtent);
		const float v = Elv::Util::clamp01((z + 0.5f * extent) * inverseExtent);
		const float sampleX = std::clamp(u * float(width) - 0.5f, 0.0f, maxX);
		const float sampleY = std::clamp(v * float(height) - 0.5f, 0.0f, maxY);
		return Elv::Util::bilinearSample(heightMap, width, height, sampleX, sampleY) * heightRange;
	});
}

/**
 * @brief The chunk coordinate containing a world position, clamped to the grid.
 * @param position World position (only `x` and `z` are read); the jittered root position.
 * @param settings Field and chunk sizes.
 * @return The chunk coordinate in `[0, grassChunkCount(settings) - 1]` per axis.
 *
 * `grass.vert.hlsl` computes the same index from the instance root with
 * `floor((x - fieldMin) / chunkSize)` and the same clamp, so the chunk the vertex shader tests
 * against the visibility buffer is the chunk @ref buildGrassChunks assigned the instance to.
 */
[[nodiscard]] inline glm::uvec2 grassChunkIndex(const glm::vec3& position,
		const GrassFieldSettings& settings) noexcept
{
	const std::uint32_t count = grassChunkCount(settings);
	const float extent = grassFieldExtent(settings);
	if (!(settings.chunkSize > 0.0f) || !(extent > 0.0f)) {
		return glm::uvec2(0u);
	}
	const auto cell = [count](float value) {
		const auto index = static_cast<std::int32_t>(std::floor(value));
		const std::int32_t maximum = static_cast<std::int32_t>(count) - 1;
		return static_cast<std::uint32_t>(std::clamp(index, 0, maximum));
	};
	const float localX = (position.x + 0.5f * extent) / settings.chunkSize;
	const float localZ = (position.z + 0.5f * extent) / settings.chunkSize;
	return glm::uvec2(cell(localX), cell(localZ));
}

/**
 * @brief Sorts the instances by chunk and fills the chunk table.
 * @param instances The instances; **reordered in place** so each chunk's run is contiguous, in
 *        stable grid order within a chunk.
 * @param settings Field and chunk sizes.
 * @return `grassChunkCount(settings)^2` chunks in grid order (`cz * chunkCount + cx`), empty
 *         chunks included with `count == 0` and a flat (zero-height) box at the chunk's xz rect.
 *
 * Each chunk's `bounds` is its world xz rect (clamped to the field) with the `y` range taken from
 * its blades: minimum root height to maximum `root.y + scale`, so the top of the tallest blade is
 * inside the box and the culler never clips a visible blade. Wind sway is not included; the
 * NDC margin of the vote covers it. The contract "runs cover every instance exactly once" is
 * structural here: every instance lands in exactly one grid slot and the runs are the slots' counts.
 */
[[nodiscard]] inline std::vector<GrassChunk> buildGrassChunks(std::span<GrassInstance> instances,
		const GrassFieldSettings& settings)
{
	const std::uint32_t dimension = std::max(settings.dimension, 1u);
	const std::uint32_t chunkCount = grassChunkCount(settings);
	const std::uint32_t chunkTotal = chunkCount * chunkCount;
	const float extent = grassFieldExtent(settings);
	const float cell = std::max(settings.cellSize, 0.0f) * std::max(settings.scale, 0.0f);
	const float chunkSize = settings.chunkSize > 0.0f ? settings.chunkSize : std::max(extent, 1.0f);
	const float half = 0.5f * extent;
	// Scatter jitter can move a blade across the field edge by up to `jitter * cell`, so the
	// chunk rects are grown by that margin: every scattered root stays inside its chunk's box.
	const float jitterMargin = std::max(settings.jitter, 0.0f) * cell;
	const auto gridIndex = [&](const GrassInstance& instance) {
		const glm::uvec2 chunk = grassChunkIndex(glm::vec3(instance.position), settings);
		return chunk.y * chunkCount + chunk.x;
	};

	std::vector<std::uint32_t> order(instances.size());
	for (std::size_t index = 0; index < order.size(); ++index) {
		order[index] = static_cast<std::uint32_t>(index);
	}
	std::stable_sort(order.begin(), order.end(), [&](std::uint32_t first, std::uint32_t second) {
		return gridIndex(instances[first]) < gridIndex(instances[second]);
	});
	std::vector<GrassInstance> sorted;
	sorted.reserve(instances.size());
	for (const std::uint32_t index : order) {
		sorted.push_back(instances[index]);
	}
	std::copy(sorted.begin(), sorted.end(), instances.begin());

	const auto spanCells = [&](float chunkMin, float chunkMax) {
		if (!(cell > 0.0f)) {
			return 0u;
		}
		const auto start = static_cast<std::int32_t>(std::floor((chunkMin + half) / cell));
		const auto end = static_cast<std::int32_t>(std::ceil((chunkMax + half) / cell));
		const std::int32_t low = std::clamp(start, 0, static_cast<std::int32_t>(dimension));
		const std::int32_t high = std::clamp(end, low, static_cast<std::int32_t>(dimension));
		return static_cast<std::uint32_t>(high - low);
	};

	struct Run {
		std::uint32_t first = 0u;
		std::uint32_t count = 0u;
		float minimumY = 0.0f;
		float maximumY = 0.0f;
		bool hasInstance = false;
	};
	std::vector<Run> runs(chunkTotal);
	std::vector<GrassChunk> chunks(chunkTotal);
	for (std::uint32_t cz = 0; cz < chunkCount; ++cz) {
		for (std::uint32_t cx = 0; cx < chunkCount; ++cx) {
			GrassChunk& chunk = chunks[std::size_t(cz) * chunkCount + cx];
			const float minX =
				std::max(-half, -half + float(cx) * chunkSize) - jitterMargin;
			const float maxX =
				std::min(half, -half + float(cx + 1u) * chunkSize) + jitterMargin;
			const float minZ =
				std::max(-half, -half + float(cz) * chunkSize) - jitterMargin;
			const float maxZ =
				std::min(half, -half + float(cz + 1u) * chunkSize) + jitterMargin;
			chunk.origin = glm::uvec2(cx, cz);
			chunk.extent = glm::uvec2(spanCells(minX, maxX), spanCells(minZ, maxZ));
			chunk.bounds.minimum = glm::vec3(minX, 0.0f, minZ);
			chunk.bounds.maximum = glm::vec3(maxX, 0.0f, maxZ);
		}
	}

	for (std::size_t index = 0; index < sorted.size(); ++index) {
		const GrassInstance& instance = sorted[index];
		Run& run = runs[gridIndex(instance)];
		if (!run.hasInstance) {
			run.first = static_cast<std::uint32_t>(index);
			run.minimumY = instance.position.y;
			run.maximumY = instance.position.y + instance.scale;
			run.hasInstance = true;
		} else {
			run.minimumY = std::min(run.minimumY, instance.position.y);
			run.maximumY = std::max(run.maximumY, instance.position.y + instance.scale);
		}
		++run.count;
	}
	for (std::uint32_t id = 0; id < chunkTotal; ++id) {
		GrassChunk& chunk = chunks[id];
		chunk.first = runs[id].first;
		chunk.count = runs[id].count;
		if (runs[id].hasInstance) {
			chunk.bounds.minimum.y = runs[id].minimumY;
			chunk.bounds.maximum.y = runs[id].maximumY;
		}
	}
	return chunks;
}

/**
 * @brief Wraps the chunk table as the `CullInstance`s `GpuCullPass` votes over.
 * @param chunks Chunk table from @ref buildGrassChunks, in grid order.
 * @param indexCount Index count of the mesh the chunk's blades would draw (`draw.x`).
 * @return One `CullInstance` per chunk, same order: the chunk's `bounds` and
 *         `draw = {indexCount, count, 0, 0}`. The visibility buffer @ref GpuCullPass writes is
 *         therefore indexed by the same chunk id `grass.vert.hlsl` derives.
 */
[[nodiscard]] inline std::vector<CullInstance> grassChunkCullInstances(
		std::span<const GrassChunk> chunks, std::uint32_t indexCount = 0u)
{
	std::vector<CullInstance> instances;
	instances.reserve(chunks.size());
	for (const GrassChunk& chunk : chunks) {
		CullInstance instance;
		instance.minimum = glm::fvec4(chunk.bounds.minimum, 0.0f);
		instance.maximum = glm::fvec4(chunk.bounds.maximum, 0.0f);
		instance.draw = glm::uvec4(indexCount, chunk.count, 0u, 0u);
		instances.push_back(instance);
	}
	return instances;
}

/**
 * @brief The CPU reference for the chunk cull: the padded clip vote plus the distance limit.
 * @param viewProjection Combined view and projection matrix the GPU culls with.
 * @param cameraPosition World-space eye position.
 * @param chunks Chunk table from @ref buildGrassChunks.
 * @param settings Field settings (`cullMargin`, `cullDistance`).
 * @param indexCount Index count passed into the chunk `CullInstance`s (informational).
 * @return Indices of the surviving chunks (equal to their grid ids, because @ref buildGrassChunks
 *         returns every chunk in grid order).
 *
 * A chunk is kept when `Elv::Util::clipBoxVisible(viewProjection, bounds, cullMargin)` holds and
 * `cullDistance <= 0` or `Elv::Util::squaredDistance(bounds, cameraPosition) <= cullDistance^2`;
 * both rules are the ones `gpu_cull.comp.hlsl` applies (`procClipBoxVisible` and the
 * box-to-camera distance). The whole test lives in `Gfx::cullInstances(viewProjection, camera,
 * instances, CullOptions)`; this function only supplies the adapter and the settings.
 */
[[nodiscard]] inline std::vector<std::uint32_t> cullGrassInstances(
		const glm::mat4& viewProjection, const glm::vec3& cameraPosition,
		std::span<const GrassChunk> chunks, const GrassFieldSettings& settings,
		std::uint32_t indexCount = 0u)
{
	CullOptions options;
	options.ndcMargin = settings.cullMargin;
	options.cameraPosition = glm::fvec3(cameraPosition);
	options.cullDistance = settings.cullDistance;
	const std::vector<CullInstance> instances = grassChunkCullInstances(chunks, indexCount);
	return cullInstances(viewProjection, cameraPosition, instances, options).visible;
}

/**
 * @brief The shader's LOD predicate: `0` (near mesh) up to `lodDistance`, `1` (far mesh) beyond.
 * @param distance Distance from the camera to the instance root, world units.
 * @param settings Field settings (`lodDistance`).
 * @return `0` or `1`; a non-positive `lodDistance` always selects `0`.
 *
 * This is the per-instance predicate `grass.vert.hlsl` evaluates (`distance > lodDistance` ->
 * collapse in the near draw, keep in the far draw), so the CPU reference and the shader select the
 * same mesh for the same root. It has no hysteresis: a caller that wants debounce drives
 * @ref LodSelector over @ref grassLodChain instead.
 */
[[nodiscard]] inline std::uint32_t grassLodForDistance(float distance,
		const GrassFieldSettings& settings) noexcept
{
	if (!(settings.lodDistance > 0.0f)) {
		return 0u;
	}
	return distance > settings.lodDistance ? 1u : 0u;
}

/**
 * @brief `grass_common.hlsl`'s GrassCullSettings, member for member (80 bytes): the vote's input.
 */
struct GrassCullSettings {
	glm::fvec4 field { 0.0f };  ///< x fieldMinX, y fieldMinZ, z extent, w chunkSize.
	glm::fvec4 lod { 0.0f };    ///< x lodDistance, y nearEnabled, z farEnabled, w reserved.
	glm::fvec4 camera { 0.0f }; ///< xyz eye position, w reserved.
	glm::uvec4 counts { 0u };   ///< x chunkCount, y instanceCount, z seed, w reserved.
	glm::uvec4 limits { 0u };   ///< x maxInstances, yzw reserved.
};
static_assert(sizeof(GrassCullSettings) == 80, "GrassCullSettings must match grass_common.hlsl");

/** @brief The compacted instance lists per LOD: indices into the scatter buffer. */
struct GrassInstanceLists {
	std::vector<std::uint32_t> near; ///< Instance indices the near mesh draws.
	std::vector<std::uint32_t> far;  ///< Instance indices the far mesh draws.
};

/**
 * @brief The CPU reference for the compaction (`grass_cull.comp` + `grass_compact.comp`).
 * @param instances Scattered instances, in buffer order.
 * @param visibleChunks `GpuCullPass`'s visibility buffer: the chunk id when visible, `0xFFFFFFFF`
 *        when not; one entry per chunk in grid order.
 * @param settings Field settings (`chunkSize`, `lodDistance`, `seed`).
 * @param cameraPosition World-space eye position the LOD split is measured from.
 * @param nearEnabled,farEnabled Whether the near/far LOD mesh is drawn at all.
 * @return The near and far index lists, in instance order.
 *
 * The vote is `grass_cull.comp`'s: a hidden chunk culls the instance; a visible instance goes to
 * the far list when @ref grassLodForDistance says `1` and to the near list otherwise; an LOD whose
 * mesh is not drawn drops its instances. The GPU writes the same *set* in an unspecified block
 * order (`grass_compact.comp` reserves block ranges with `InterlockedAdd`), while this reference
 * keeps instance order.
 */
[[nodiscard]] inline GrassInstanceLists compactGrassInstances(
		std::span<const GrassInstance> instances, std::span<const std::uint32_t> visibleChunks,
		const GrassFieldSettings& settings, const glm::vec3& cameraPosition,
		bool nearEnabled = true, bool farEnabled = true)
{
	GrassInstanceLists lists;
	lists.near.reserve(instances.size());
	lists.far.reserve(instances.size());
	const std::uint32_t chunkCount = grassChunkCount(settings);
	for (std::uint32_t index = 0; index < instances.size(); ++index) {
		const GrassInstance& instance = instances[index];
		const glm::uvec2 chunk = grassChunkIndex(glm::vec3(instance.position), settings);
		const std::uint32_t chunkId = chunk.y * chunkCount + chunk.x;
		const bool visible = chunkId < visibleChunks.size()
			&& visibleChunks[chunkId] != 0xFFFFFFFFu;
		if (!visible) {
			continue;
		}
		const float distance = glm::length(glm::vec3(instance.position) - cameraPosition);
		if (grassLodForDistance(distance, settings) == 1u) {
			if (farEnabled) {
				lists.far.push_back(index);
			}
		} else if (nearEnabled) {
			lists.near.push_back(index);
		}
	}
	return lists;
}

/**
 * @brief The two-level LOD chain in screen-space-error form, for `LodSelector`.
 * @param settings Field settings (`lodDistance`).
 * @param fovYRadians Vertical field of view.
 * @param viewportHeight Viewport height in pixels.
 * @param bladeRadius Blade radius in world units the threshold is expressed for.
 * @return A `LodChain` whose single threshold is a blade's projected size (`screenSpaceError`) at
 *         `lodDistance`: an error below it selects level 1 (the far mesh).
 *
 * `LodChain`/`LodSelector` work on screen-space error, so the distance threshold is converted once
 * through `screenSpaceError` (the seam's owner). Feed the instance's projected blade size into
 * `LodSelector::select(grassLodChain(...), error)` to get the hysteresis/debounce `LodSelector`
 * provides; hysteresis itself is not reimplemented here.
 */
[[nodiscard]] inline LodChain grassLodChain(const GrassFieldSettings& settings, float fovYRadians,
		std::uint32_t viewportHeight, float bladeRadius = 0.25f)
{
	LodChain chain;
	if (settings.lodDistance > 0.0f) {
		chain.thresholds.push_back(
			screenSpaceError(bladeRadius, settings.lodDistance, fovYRadians, viewportHeight));
	}
	return chain;
}

/**
 * @brief The wind offset of a blade fragment: world XZ displacement, root pinned.
 * @param fieldUv Field UV of the blade (`GrassInstance::uv`), so a blade's whole length shares one
 *        wind sample.
 * @param heightFraction Blade height fraction, `0` at the root and `1` at the tip (`uv.y` of the
 *        blade mesh).
 * @param time Animation time in seconds.
 * @param settings `windStrength`, `windFrequency` and the seed.
 * @return The XZ offset in world units, multiplied by `heightFraction^2` so the root does not move.
 *
 * Two scrolling `latticeGradient2D` samples (seeds `seed + 17` and `seed + 23`) give the signed
 * direction; `windFrequency` scales both the field coordinates and the scroll speed. The vertex
 * stage (`grass.vert.hlsl`) evaluates the identical expression with `procLatticeGradient2D`, so the
 * CPU test and the shader agree at every sample. There is no time-dependent randomness: the field
 * is a smooth function of `time`, so a small time step moves the tip by a small amount.
 */
[[nodiscard]] inline glm::fvec2 grassWindOffset(const glm::fvec2& fieldUv, float heightFraction,
		float time, const GrassFieldSettings& settings) noexcept
{
	if (!(settings.windStrength > 0.0f)) {
		return glm::fvec2(0.0f);
	}
	const float frequency = settings.windFrequency;
	const float phase = time * frequency;
	const float bend = heightFraction * heightFraction;
	const float sampleX = Euph::Util::Noise::latticeGradient2D(
		fieldUv.x * frequency + phase, fieldUv.y * frequency + phase * 0.5f, settings.seed + 17u);
	const float sampleY = Euph::Util::Noise::latticeGradient2D(
		fieldUv.x * frequency + phase * 0.5f + 11.0f, fieldUv.y * frequency - phase,
		settings.seed + 23u);
	return glm::fvec2(sampleX * 2.0f - 1.0f, sampleY * 2.0f - 1.0f)
		* (settings.windStrength * bend);
}

/**
 * @brief Procedural blade silhouette coverage in `[0, 1]`.
 * @param uv Blade UV (`uv.x` across the strip, `uv.y` the height fraction).
 * @return `1` on the centre line, tapering to `0` at the strip edges; the HLSL twin is
 *         `grassStrandCoverage` in `grass_common.hlsl`. Layer 0 of the base mesh stays covered.
 */
[[nodiscard]] inline float grassStrandCoverage(const glm::fvec2& uv) noexcept
{
	const float height = Elv::Util::clamp01(uv.y);
	const float halfWidth = 0.5f + (0.08f - 0.5f) * height;
	const float edge = std::abs(uv.x - 0.5f);
	return 1.0f - Elv::Util::smoothStep(halfWidth * 0.75f, halfWidth, edge);
}

/**
 * @brief Builds a tapered blade strip: root at `y = 0`, tip at `y = 1`, `uv.y` = height fraction.
 * @param segments Vertical segments; clamped to at least one.
 * @return A `MeshData` with `Position`, `Normal` (flat `+z`) and `TexCoord0` channels.
 *
 * The blade contract every part of the pass assumes: a unit-tall mesh rooted at the origin, whose
 * local `y` is the height fraction the wind bend and the vertex stage's instance scale use. The
 * blade is a strip of `segments` quads, `2 * (segments + 1)` vertices and `6 * segments` indices,
 * tapering from `0.12` world units wide at the root to `0.02` at the tip. No geometry shader is
 * involved; the far LOD is @ref grassQuadMesh, a single quad.
 */
[[nodiscard]] MH_LOTTE_API MeshData grassBladeMesh(std::uint32_t segments = 3u);

/** @brief Builds the far-LOD quad: root at `y = 0`, tip at `y = 1`, `uv.y` = height fraction. */
[[nodiscard]] MH_LOTTE_API MeshData grassQuadMesh();

/** @brief Per-call choices for @ref GrassDraw::record. */
struct GrassDrawOptions {
	/// @brief Wind clock in seconds.
	float time = 0.0f;
	/// @brief The material's base-colour texture; `0` binds a 1x1 white fallback.
	Kld::HandleId baseColourTexture = 0;
	/// @brief Blend of the procedural blade mask (`0` = texture alpha only, `1` = full mask).
	float strandMask = 1.0f;
	/// @brief Pass load/clear policy; the defaults load the opaque scene colour and depth.
	RenderPassOptions pass { false, false };
};

/**
 * @brief The scatter compute pass: `grass_scatter.comp.hlsl` writes one `GrassInstance` per grid cell.
 *
 * Owns the instance storage buffer (grown when a larger `dimension` is recorded), the settings
 * uniform block, a linear clamp sampler and a 1x1 zero height fallback texture. Call @ref record
 * once per settings change; the instance buffer it fills is what @ref GrassDraw reads.
 */
class MH_LOTTE_API GrassScatterPass {
public:
	GrassScatterPass();
	~GrassScatterPass();
	GrassScatterPass(const GrassScatterPass&) = delete;
	GrassScatterPass& operator=(const GrassScatterPass&) = delete;
	GrassScatterPass(GrassScatterPass&&) noexcept;
	GrassScatterPass& operator=(GrassScatterPass&&) noexcept;

	/**
	 * @brief Creates the compute pipeline and the resources.
	 * @param factory Factory that records every create/destroy command.
	 * @param maxInstances Initial capacity of the instance storage buffer; must be non-zero.
	 * @throws std::invalid_argument When @p maxInstances is zero.
	 */
	[[nodiscard]] static GrassScatterPass create(ResourceFactory& factory,
			std::uint32_t maxInstances = 4096u);

	/** @brief True when the pipeline and the instance buffer exist. */
	[[nodiscard]] bool isValid() const noexcept;
	/** @brief Instance capacity of the storage buffer. */
	[[nodiscard]] std::uint32_t capacity() const noexcept { return capacity_; }
	/** @brief Instances the last @ref record asked for (`dimension^2`); `0` before the first. */
	[[nodiscard]] std::uint32_t count() const noexcept { return count_; }
	/** @brief The settings the last @ref record uploaded. */
	[[nodiscard]] const GrassFieldSettings& settings() const noexcept { return settings_; }
	/** @brief The storage buffer holding the scattered `GrassInstance` records. */
	[[nodiscard]] Kld::HandleId instanceBuffer() const noexcept { return instances_.id(); }

	/**
	 * @brief Records one scatter dispatch (outside any render pass).
	 * @param settings Field settings; the field is re-scattered on every call (one dispatch).
	 * @param heightTexture `R32F` height map sampled at the instance UV; `0` uses zero heights.
	 * @throws std::logic_error When the pass is invalid.
	 */
	void record(const GrassFieldSettings& settings, Kld::HandleId heightTexture = 0);

private:
	struct SettingsBlock;
	ResourceFactory* factory_ = nullptr;
	std::uint32_t capacity_ = 0;
	std::uint32_t count_ = 0;
	GrassFieldSettings settings_;
	Lotte::ComputePipeline pipeline_;
	Buffer instances_;
	Buffer settingsBuffer_;
	Sampler heightSampler_;
	std::optional<Texture> heightFallback_;
	std::array<float, 1> zeroHeight_ { 0.0f };
	std::shared_ptr<SettingsBlock> settingsData_;
};

/**
 * @brief The grass draw recorder: `grass.vert.hlsl`/`grass.frag.hlsl` over the scatter buffer.
 *
 * One `record` call records the chunk cull (`GpuCullPass` with the padded vote and distance limit),
 * opens a load-preserving pass on the caller's target with `CullMode::NoCulling` (blades are
 * two-sided), binds the frame, grass and material blocks plus the scatter buffer and the cull's
 * visibility buffer, and records **one instanced draw per LOD mesh** over every scattered instance.
 * The vertex stage collapses hidden-chunk and wrong-LOD instances (see @ref lte_grass_draw).
 */
class MH_LOTTE_API GrassDraw {
public:
	GrassDraw();
	~GrassDraw();
	GrassDraw(const GrassDraw&) = delete;
	GrassDraw& operator=(const GrassDraw&) = delete;
	GrassDraw(GrassDraw&&) noexcept;
	GrassDraw& operator=(GrassDraw&&) noexcept;

	/**
	 * @brief Creates the draw pipeline and the pass's resources.
	 * @param factory Factory that records every create/destroy command.
	 * @param maxInstances Largest instance count the storage-buffer bindings declare.
	 * @param maxChunks Largest chunk count `record` accepts; a field with more chunks throws.
	 * @throws std::invalid_argument When either bound is zero.
	 */
	[[nodiscard]] static GrassDraw create(ResourceFactory& factory,
			std::uint32_t maxInstances = 4096u, std::uint32_t maxChunks = 64u);

	/** @brief True when the pipeline, the cull pass and the buffers exist. */
	[[nodiscard]] bool isValid() const noexcept;
	/** @brief Instance bound the storage-buffer bindings declare. */
	[[nodiscard]] std::uint32_t maxInstances() const noexcept { return maxInstances_; }
	/** @brief The cull pass's visibility buffer (`chunk` or `0xFFFFFFFF` per chunk). */
	[[nodiscard]] Kld::HandleId visibleBuffer() const noexcept { return cull_.visibleBuffer(); }

	/**
	 * @brief Records the chunk cull and the grass draws.
	 * @param target Target the opaque scene was drawn into; the pass loads it (`options.pass`).
	 * @param frame The frame block, as `frameUniformsOf(camera, lights)` builds it.
	 * @param surface The material's base-colour/metallic-roughness block.
	 * @param camera Camera whose view-projection and eye position the cull uses.
	 * @param scatter The scatter pass whose instance buffer and settings the draw reads.
	 * @param chunks Chunk table from @ref buildGrassChunks, in grid order.
	 * @param nearMesh,nearRange Blade mesh and its submesh range (the near LOD).
	 * @param farMesh,farRange Far-LOD mesh and range; an empty range skips the far draw.
	 * @param options Wind time, base map and pass options.
	 * @throws std::logic_error When the pass, the target or the scatter is invalid.
	 * @throws std::invalid_argument When @p chunks has more entries than `maxChunks`.
	 */
	void record(const RenderTarget& target, const FrameUniforms& frame,
			const Material::SurfaceConstants& surface, const Camera& camera,
			const GrassScatterPass& scatter, std::span<const GrassChunk> chunks,
			const MeshView& nearMesh, const MeshDrawRange& nearRange,
			const MeshView& farMesh, const MeshDrawRange& farRange,
			const GrassDrawOptions& options = {});

	/**
	 * @brief Records the depth-only grass draw into one shadow cascade.
	 * @param shadowTarget The cascade's depth target.
	 * @param lightViewProjection The light camera's combined view-projection.
	 * @param lightPosition World-space eye position the chunk cull is measured from.
	 * @param frame The frame block (the alpha-test parameters of the coverage cut).
	 * @param surface The material's block (`baseColour.a` scales the texture's alpha).
	 * @param scatter The scatter pass whose instance buffer the blades read.
	 * @param chunks Chunk table from @ref buildGrassChunks.
	 * @param mesh,range Blade mesh and range to cast; the vote keeps every instance of a visible
	 *        chunk in one list (the shadow has a single mesh, no LOD split).
	 * @param options Wind time and base-colour texture; `pass` controls the depth load.
	 * @param tile Optional atlas tile rectangle; null draws the whole target.
	 * @throws std::logic_error When the pass, the scatter or the target is invalid.
	 * @throws std::invalid_argument When the field exceeds the cull/binding capacity.
	 */
	void recordShadow(const RenderTarget& shadowTarget, const glm::mat4& lightViewProjection,
			const glm::vec3& lightPosition, const FrameUniforms& frame,
			const Material::SurfaceConstants& surface, const GrassScatterPass& scatter,
			std::span<const GrassChunk> chunks, const MeshView& mesh, const MeshDrawRange& range,
			const GrassDrawOptions& options = {}, const PixelRect* tile = nullptr);

private:
	struct Constants;
	ResourceFactory* factory_ = nullptr;
	std::uint32_t maxInstances_ = 0;
	std::uint32_t maxChunks_ = 0;
	Lotte::Pipeline pipeline_;
	Lotte::Pipeline shadowPipeline_;
	Lotte::ComputePipeline cullPipeline_;
	Lotte::ComputePipeline compactPipeline_;
	Buffer shadowProjectionBuffer_;
	Buffer cullSettingsBuffer_;
	Buffer votesBuffer_;
	Buffer nearIndicesBuffer_;
	Buffer farIndicesBuffer_;
	Buffer nearArgsBuffer_;
	Buffer farArgsBuffer_;
	std::shared_ptr<glm::mat4> shadowProjection_;
	std::shared_ptr<GrassCullSettings> cullSettingsData_;
	std::array<std::uint32_t, 5> nearArgs_ {};
	std::array<std::uint32_t, 5> farArgs_ {};
	Buffer frameBuffer_;
	Buffer constantsBuffer_;
	Buffer surfaceBuffer_;
	Sampler sampler_;
	std::optional<Texture> whiteFallback_;
	std::array<std::uint8_t, 4> whitePixels_ { 255u, 255u, 255u, 255u };
	std::shared_ptr<FrameUniforms> frameData_;
	std::shared_ptr<Constants> constantsData_;
	std::shared_ptr<Material::SurfaceConstants> surfaceData_;
	GpuCullPass cull_;
	RenderStateCache stateCache_;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTEGRASS_HPP
