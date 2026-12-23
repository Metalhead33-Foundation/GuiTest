#ifndef LTEBezier_HPP
#define LTEBezier_HPP
/**
 * @file LteBezier.hpp
 * @brief Bicubic Bézier patch evaluation and the `OpDrawPatches` tessellation seam.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteMeshData.hpp>
#include <glm/glm.hpp>
#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace Lotte {
namespace Gfx {

/** @brief A bicubic Bézier patch: 16 control points in row-major `(u, v)` order. */
struct BezierPatch {
	std::array<glm::vec3, 16> controlPoints {};
};

/**
 * @brief A grid of bicubic patches sharing control points.
 *
 * The lattice holds `(3*patchesU + 1)` columns by `(3*patchesV + 1)` rows of world-space points,
 * row-major (v rows, u columns). Patch `(u, v)` reads lattice columns `3u..3u+3` and rows
 * `3v..3v+3`, so neighbours share their four boundary control points (C0 continuity is
 * structural). This is the patch topology a `.lmesh` producer or a tessellation pass consumes.
 */
struct BezierTopology {
	/** @brief Patches along u. */
	std::uint32_t patchesU = 0;
	/** @brief Patches along v. */
	std::uint32_t patchesV = 0;
	/** @brief `(3*patchesU + 1) * (3*patchesV + 1)` world-space control points. */
	std::vector<glm::vec3> controlPoints;

	/** @brief True when both counts are non-zero and the lattice size matches them. */
	[[nodiscard]] bool isValid() const noexcept;
	/** @brief Number of patches, or zero for an invalid topology; the count itself always. */
	[[nodiscard]] std::size_t patchCount() const noexcept
	{
		return std::size_t(patchesU) * patchesV;
	}
};

/**
 * @brief Extracts one patch's 16 control points from the lattice.
 * @return The patch, or an all-zero patch for an invalid topology/out-of-range indices.
 */
[[nodiscard]] MH_LOTTE_API BezierPatch patchAt(const BezierTopology& topology, std::uint32_t u,
		std::uint32_t v) noexcept;

/** @brief Error tolerance and tessellation bounds. */
struct BezierTessellationSettings {
	/** @brief World-space curvature error target; clamped to at least `1e-6`. */
	float tolerance = 0.5f;
	/** @brief Lowest segments per patch edge; clamped to `[1, maxLevel]`. */
	std::uint32_t minLevel = 1;
	/** @brief Highest segments per patch edge; clamped to `[1, 64]`. */
	std::uint32_t maxLevel = 16;
};

/**
 * @brief Adaptive tessellation level for one patch from a view-distance error metric.
 * @param patch Patch to measure.
 * @param viewPosition World-space eye position.
 * @param settings Error tolerance and level bounds.
 * @return Segments per edge: `ceil(sqrt(flatness / (distance * tolerance)))` clamped to
 *         `[minLevel, maxLevel]`, where `flatness` is the largest distance of any row or column
 *         cubic's interior control points from its chord and `distance` is the distance from the
 *         eye to the patch centre.
 */
[[nodiscard]] MH_LOTTE_API std::uint32_t bezierPatchLevel(const BezierPatch& patch,
		const glm::vec3& viewPosition,
		const BezierTessellationSettings& settings = {}) noexcept;

/** @brief One tessellated patch vertex. */
struct BezierMeshVertex {
	/** @brief World-space surface position. */
	glm::vec3 position { 0.0f };
	/** @brief Surface normal from @ref bezierNormal. */
	glm::vec3 normal { 0.0f, 1.0f, 0.0f };
	/** @brief Patch parameters `(u, v)` in `[0, 1]^2`. */
	glm::vec2 uv { 0.0f };
};

/** @brief The tessellated mesh of one patch. */
struct BezierPatchMesh {
	/** @brief Patch column in the topology. */
	std::uint32_t patchU = 0;
	/** @brief Patch row in the topology. */
	std::uint32_t patchV = 0;
	/** @brief Stitched segments per edge (uniform on the patch). */
	std::uint32_t level = 0;
	/** @brief `(level + 1)^2` vertices, row-major in v. */
	std::vector<BezierMeshVertex> vertices;
	/** @brief `2 * level^2` triangle indices, winding matching increasing `(u, v)`. */
	std::vector<std::uint32_t> indices;
};

/** @brief Displacement applied to a Bézier patch lattice before tessellation. */
struct BezierDisplacementSettings {
	/** @brief Displacement amplitude in world units; `0` leaves the lattice unchanged. */
	float amplitude = 0.0f;
	/** @brief Spatial frequency of the deterministic displacement field. */
	float frequency = 1.0f;
	/** @brief Direction the height is applied along; normalized internally. */
	glm::vec3 direction { 0.0f, 1.0f, 0.0f };
};

/**
 * @brief Applies a deterministic height displacement to every lattice control point.
 * @param topology Lattice to modify in place; invalid topology is left unchanged.
 * @param settings Amplitude, frequency and direction.
 * @return Number of control points displaced.
 *
 * The field is `amplitude * sin(x * frequency) * cos(z * frequency)`, applied along
 * @ref BezierDisplacementSettings::direction; it is a deterministic CPU reference for a
 * displacement/tessellation pre-pass, not a replacement for a shader height map.
 */
MH_LOTTE_API std::size_t displaceBezierTopology(BezierTopology& topology,
						 const BezierDisplacementSettings& settings);

/** @brief The whole tessellated surface. */
struct BezierTessellation {
	/** @brief One mesh per patch in topology order (v rows, u columns). */
	std::vector<BezierPatchMesh> patches;
	/** @brief Total vertex count across patches. */
	[[nodiscard]] std::size_t vertexCount() const noexcept;
	/** @brief Total triangle count across patches. */
	[[nodiscard]] std::size_t triangleCount() const noexcept;
};

/**
 * @brief Tessellates a patch grid with adaptive levels and seam stitching.
 * @param topology Control lattice.
 * @param viewPosition World-space eye position for the error metric.
 * @param settings Tolerance and bounds.
 * @return One mesh per patch; empty when the topology is invalid.
 *
 * Seam stitching raises adjacent patches to the larger of their two levels (flood over the
 * shared-edge graph) until no adjacent pair differs, so every shared edge has the same vertex
 * count on both sides - the plain fix for shared-vertex LOD cracks, with no per-edge transition
 * triangles.
 */
[[nodiscard]] MH_LOTTE_API BezierTessellation tessellateBezierSurface(const BezierTopology& topology,
		const glm::vec3& viewPosition,
		const BezierTessellationSettings& settings = {});

/** @brief Evaluates the patch at `(u, v)` in `[0, 1]^2` using the Bernstein basis. */
[[nodiscard]] MH_LOTTE_API glm::vec3 evaluateBezierPatch(const BezierPatch& patch, float u,
		float v) noexcept;

/** @brief Evaluates the patch's geometric normal at `(u, v)`, or `(0, 1, 0)` when degenerate. */
[[nodiscard]] MH_LOTTE_API glm::vec3 bezierNormal(const BezierPatch& patch, float u,
		float v) noexcept;

/**
 * @brief The control-point vertex and patch index streams `Gfx::TessellationPass` consumes.
 *
 * `MeshPatch` keeps patches separate from the triangle vertex blob (`MeshData::patches()`);
 * this is the bridge to the draw: every patch becomes 16 consecutive `POSITION` vertices
 * (mirroring `bezier.vert.hlsl`, 12 bytes each) and 16 indices `16 * patch + i`, so patch `p`
 * occupies vertex slice `16p .. 16p + 15` and `firstPatch`/`patchCount` select the run.
 */
struct BezierPatchStream {
	/** @brief 16 control points per patch, unshared (`POSITION`, 12 bytes per vertex). */
	std::vector<glm::vec3> vertices;
	/** @brief 16 indices per patch: `16 * patch + i`. */
	std::vector<std::uint32_t> indices;
	/** @brief Number of patches in the stream. */
	std::uint32_t patchCount = 0;
	/** @brief True when both streams hold exactly 16 entries per patch. */
	[[nodiscard]] bool isValid() const noexcept
	{
		return patchCount > 0u
			&& vertices.size() == std::size_t(patchCount) * 16u
			&& indices.size() == std::size_t(patchCount) * 16u;
	}
};

/**
 * @brief Builds the tessellation streams from a mesh's patch list.
 * @param patches `MeshData::patches()` (or any `MeshPatch` list in mesh-local space).
 * @return The vertex/index streams; empty when @p patches is empty.
 */
[[nodiscard]] MH_LOTTE_API BezierPatchStream buildBezierPatchStream(
		std::span<const MeshPatch> patches);

/** @brief Records one `OpDrawPatches` tessellated draw; `controlPoints` defaults to 16. */
void recordBezierDraw(CommandBuffer& commands, Kld::HandleId pipeline,
		Kld::HandleId indexBuffer, std::uint32_t firstIndex, std::int32_t baseVertex,
		std::uint32_t firstPatch, std::uint32_t patchCount,
		std::uint32_t controlPoints = 16);

} // namespace Gfx
} // namespace Lotte

#endif // LTEBezier_HPP
