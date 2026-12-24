#ifndef LTEINSTANCING_HPP
#define LTEINSTANCING_HPP
/**
 * @file LteInstancing.hpp
 * @brief The geometry seams of `docs/graphics/RENDERING_ROADMAP.md` §5.8: the per-instance record,
 *        screen-space-error LOD selection and the floating origin.
 *
 * Three of §5.8's families are *data* problems rather than shader problems, and each gets its
 * contract here:
 *
 * | Family | Seam | Why it is data |
 * |---|---|---|
 * | instancing | `InstanceRecord`, `instanceTexels` | one record layout for the SSBO/texture path and the per-instance vertex stream (`Kld::VertexStepMode::Instance`, `VertexDescriptor::instanceStride`); the SSBO stays because a GPU-driven renderer reads it inside a shader |
 * | LOD | `screenSpaceError`, `selectLod` | the choice of mesh is CPU work from a mesh's bounds and the camera; `.lmesh` already stores one mesh per file |
 * | large worlds | `FloatingOrigin` | subtracting the camera's translation before upload is one function, and it is what keeps a 32-bit float's mantissa where the geometry is |
 *
 * @section lte_instancing_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the texel form of a per-instance buffer | `Gfx::SkinPalette::texels`' four-texels-per-matrix convention (`GFX/LteSkinPalette.hpp`) | a second matrix-packing rule |
 * | the bounds a LOD choice is made from | `Elv::Util::Sphere` / `Aabb` (`ElvBounds.hpp`) | a second bounding volume |
 * | the projection's vertical extent | the caller's `fovY` and viewport height, which `Gfx::Camera` supplies | a camera dependency inside a selection helper |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/GFX/LteMesh.hpp>
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace Lotte {
namespace Gfx {

/**
 * @brief One instance's transform and tint, as the SSBO or texture holds them.
 *
 * The record is deliberately tiny: a model matrix and a tint, which is what
 * `EXT_mesh_gpu_instancing` offers and what a batching renderer needs. Anything richer (a
 * per-instance joint palette, a random seed) is a second record the caller appends, not a fatter
 * one here.
 */
struct InstanceRecord {
	/// @brief Object-to-world transform.
	glm::mat4 model { 1.0f };
	/// @brief RGBA tint, multiplied into the material's base colour.
	glm::vec4 tint { 1.0f, 1.0f, 1.0f, 1.0f };
};

/// @brief Texels one @ref InstanceRecord occupies in its `RGBA32F` form: four for the matrix, one
///        for the tint.
inline constexpr std::size_t InstanceTexels = 5;

/**
 * @brief Packs instances into the `RGBA32F` texel form.
 * @param instances The records to pack.
 * @return `InstanceTexels` * `instances.size()` vec4s, row-major.
 *
 * Column-major `mat4` memory is four `vec4` columns, which is exactly what a matrix texel row is -
 * the same packing `Gfx::SkinPalette::texels()` uses, so a renderer that already samples a palette
 * knows how to sample instances.
 */
[[nodiscard]] inline std::vector<glm::fvec4> instanceTexels(
	std::span<const InstanceRecord> instances)
{
	std::vector<glm::fvec4> texels;
	texels.reserve(instances.size() * InstanceTexels);
	for (const InstanceRecord& instance : instances) {
		for (int column = 0; column < 4; ++column) {
			texels.push_back(instance.model[column]);
		}
		texels.push_back(instance.tint);
	}
	return texels;
}

/**
 * @brief Owns the per-instance SSBO for an instanced draw.
 *
 * The buffer is the `RGBA32F` texel form of @ref instanceTexels supplied as a read-only
 * storage buffer; the vertex shader indexes it by `SV_InstanceID`. The same buffer can be
 * bound at another slot for a GPU-driven path.
 */
class MH_LOTTE_API InstanceBuffer {
public:
	InstanceBuffer() = default;
	~InstanceBuffer();
	InstanceBuffer(const InstanceBuffer&) = delete;
	InstanceBuffer& operator=(const InstanceBuffer&) = delete;
	InstanceBuffer(InstanceBuffer&&) noexcept;
	InstanceBuffer& operator=(InstanceBuffer&&) noexcept;

	/** @brief Uploads @p instances into a storage buffer. */
	[[nodiscard]] static InstanceBuffer create(ResourceFactory& factory,
						   std::span<const InstanceRecord> instances);
	/** @brief True when a storage buffer exists. */
	[[nodiscard]] bool isValid() const noexcept { return buffer_.id() != 0 && count_ != 0; }
	/** @brief Number of uploaded instances. */
	[[nodiscard]] std::uint32_t count() const noexcept { return count_; }
	/** @brief The storage-buffer handle. */
	[[nodiscard]] Kld::HandleId handle() const noexcept { return buffer_.id(); }
	/** @brief Records a read-only storage buffer binding at @p slot. */
	void recordBind(CommandBuffer& commands, std::uint32_t slot = 1) const;
	/** @brief Byte size of the upload. */
	[[nodiscard]] std::uint32_t byteSize() const noexcept;

private:
	Lotte::Buffer buffer_;
	std::shared_ptr<std::vector<glm::fvec4>> texels_;
	std::uint32_t count_ = 0;
};

/** @brief Records a mesh's instanced draw using the already-bound @ref InstanceBuffer. */
inline void recordInstancedDraw(CommandBuffer& commands, const MeshView& mesh,
				const MeshDrawRange& range, std::uint32_t firstInstance = 0)
{
	recordDrawInstanced(commands, mesh, range, firstInstance);
}

/** @brief Records an unindexed instanced triangle draw over the bound vertex stream. */
inline void recordInstancedDraw(CommandBuffer& commands, std::uint32_t vertexOffset,
				std::uint32_t vertexCount, std::uint32_t instanceCount,
				std::uint32_t firstInstance = 0)
{
	if (vertexCount == 0 || instanceCount == 0) return;
	KldOopDetail::drawTrianglesInstanced(commands, vertexOffset, vertexCount, instanceCount,
					     firstInstance);
}

/**
 * @brief A mesh's projected size, in pixels.
 * @param radius Bounding-sphere radius in world units.
 * @param distance Distance from the camera to the sphere's centre.
 * @param fovYRadians Vertical field of view.
 * @param viewportHeight Viewport height in pixels.
 * @return The sphere's diameter in pixels, or `0` when the inputs are degenerate.
 *
 * `2 atan(radius / distance)` scaled by the viewport's angular resolution. It is the quantity an
 * LOD switch is keyed on, and stating it once keeps a mesh's error metric and a debug overlay's
 * number from disagreeing.
 */
[[nodiscard]] inline float screenSpaceError(float radius, float distance, float fovYRadians,
											std::uint32_t viewportHeight) noexcept
{
	if (!(radius > 0.0f) || !(distance > 0.0f) || !(fovYRadians > 0.0f) || viewportHeight == 0) {
		return 0.0f;
	}
	const float angular = 2.0f * std::atan(radius / std::max(distance, 1e-4f));
	return angular / fovYRadians * float(viewportHeight);
}

/**
 * @brief Chooses a LOD level from a screen-space error.
 * @param error The error in pixels, as @ref screenSpaceError returns it.
 * @param thresholds **Descending** error bounds; each threshold the error falls below steps one
 *        level coarser. An empty span always selects level 0.
 * @return The level index, `0` for the finest.
 *
 * A caller that wants N levels passes N-1 bounds, largest first - which is how a LOD chain is
 * authored ("above 200 px use mesh 0, above 50 px mesh 1, otherwise mesh 2"). The comparison is
 * `error < threshold`, so an error exactly at a bound keeps the finer level, and the switch is
 * reproducible in a test.
 */
[[nodiscard]] inline std::size_t selectLod(float error, std::span<const float> thresholds) noexcept
{
	std::size_t level = 0;
	for (const float threshold : thresholds) {
		if (error < threshold) {
			++level;
		} else {
			break;
		}
	}
	return level;
}

/**
 * @brief A frame's origin for camera-relative rendering.
 *
 * A 32-bit float has about seven decimal digits: at 100 km a world-space vertex moves in steps of
 * roughly a centimetre, and at 1000 km in metres. Subtracting a nearby origin before upload puts
 * those digits back where the geometry is - "camera-relative rendering" in §5.8. The origin is
 * snapped to a coarse grid so it does not change every frame: an origin that followed the camera
 * exactly would re-quantise every vertex as it drifts, which reads as swimming.
 */
struct FloatingOrigin {
	/// @brief The origin world positions are expressed relative to.
	glm::vec3 origin { 0.0f };

	/** @brief A world position expressed relative to @ref origin. */
	[[nodiscard]] glm::vec3 toLocal(const glm::vec3& world) const noexcept
	{
		return world - origin;
	}
	/** @brief A local position expressed back in world space. */
	[[nodiscard]] glm::vec3 toWorld(const glm::vec3& local) const noexcept
	{
		return local + origin;
	}
};

/**
 * @brief Chooses the frame's origin from the camera position.
 * @param cameraPosition World-space camera position.
 * @param grid Coarse grid the origin snaps to, in world units; the default is 4 km.
 * @return An origin within one grid step of the camera.
 *
 * Snapping to a grid rather than following the camera exactly is what keeps the origin stable while
 * the camera moves inside a cell - the property `[instancing]` asserts.
 */
[[nodiscard]] inline FloatingOrigin floatingOrigin(const glm::vec3& cameraPosition,
												   float grid = 4096.0f) noexcept
{
	FloatingOrigin result;
	if (!(grid > 0.0f)) {
		result.origin = cameraPosition;
		return result;
	}
	result.origin = glm::floor(cameraPosition / grid) * grid;
	return result;
}

} // namespace Gfx
} // namespace Lotte

#endif // LTEINSTANCING_HPP

