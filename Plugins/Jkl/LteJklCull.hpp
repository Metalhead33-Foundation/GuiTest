#ifndef LTEJKLCULL_HPP
#define LTEJKLCULL_HPP
/**
 * @file LteJklCull.hpp
 * @brief True 3D sector-portal culler for Sith-engine `.jkl` levels: one vertex array, one
 *        per-frame index list, one draw per material batch.
 *
 * Unlike a BSP tree with a precomputed PVS matrix, a `.jkl` world is a graph of 3D convex sectors
 * connected by 3D polygon portals (`JklAdjoin`). Each frame @ref Lotte::Jkl::JklCuller::cull locates the
 * sector containing the eye (@ref Lotte::Jkl::JklCuller::sectorAt) and recursively traverses outgoing portals,
 * tightening the active clip-plane volume with the eye-to-portal-edge planes at each doorway. Any
 * sector or downstream portal outside that intersection volume is pruned without precomputed
 * visibility tables.
 *
 * @section ltejkl_cull_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | frustum & planes | `Elv::Util::Frustum`, `Elv::Util::Plane` | a second plane/frustum type |
 * | sector & portal bounds | `Elv::Util::Aabb` | a second bound type |
 * | the parsed level | `JklMap` (`LteJklMap.hpp`) | a second copy of the level |
 */
#include <Jkl/JklLib.hpp>
#include <Jkl/LteJklMap.hpp>
#include <Elvavena/Util/Math/ElvFrustum.hpp>
#include <glm/glm.hpp>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace Lotte {
namespace Jkl {

/** @brief One flattened draw vertex emitted by @ref JklCuller::build. */
struct JklVertex {
	/// @brief World-space position in level (Z-up) coordinates.
	glm::vec3 position { 0.0f };
	/// @brief Unit surface normal in level (Z-up) coordinates.
	glm::vec3 normal { 0.0f, 0.0f, 1.0f };
	/// @brief Normalized texture coordinates (`texelUv / materialSize`).
	glm::vec2 uv { 0.0f };
	/// @brief Per-vertex light intensity from the `.jkl` surface corner.
	float intensity = 1.0f;
};

/** @brief One draw call range in @ref JklDrawList::indices for a single material. */
struct JklBatch {
	/// @brief Index into @ref JklMap::materials, or `-1` for an untextured solid surface.
	std::int32_t material = -1;
	/// @brief First index of the batch in @ref JklDrawList::indices.
	std::uint32_t firstIndex = 0;
	/// @brief Number of indices in the batch.
	std::uint32_t indexCount = 0;
	/// @brief True when every surface in this batch carries the translucent face flag (`0x2`).
	bool translucent = false;
	/// @brief True when this batch represents a water surface.
	bool water = false;
};

/** @brief Per-frame output of @ref JklCuller::cull. */
struct JklDrawList {
	/// @brief Visible triangle indices addressing @ref JklCuller::vertices, in material batch order.
	std::vector<std::uint32_t> indices;
	/// @brief One batch per visible material.
	std::vector<JklBatch> batches;
	/// @brief Drawable surfaces emitted this frame.
	std::uint32_t visibleSurfaces = 0;
	/// @brief Distinct sectors visited this frame.
	std::uint32_t visibleSectors = 0;
	/// @brief Portal transitions accepted during traversal.
	std::uint32_t traversedPortals = 0;

	/** @brief Empties the list while retaining capacity for the next frame. */
	void clear() noexcept
	{
		indices.clear();
		batches.clear();
		visibleSurfaces = 0;
		visibleSectors = 0;
		traversedPortals = 0;
	}
};

/**
 * @brief Drawable mesh builder and recursive 3D sector-portal culler for one @ref JklMap.
 */
class MH_JKL_API JklCuller {
public:
	JklCuller() = default;

	/**
	 * @brief Builds the triangulated vertex/index tables and sector-portal graph from @p map.
	 * @param map Parsed `.jkl` level; must outlive this culler.
	 * @param materialSizes Optional `(width, height)` in texels per entry of `map.materials` used
	 *        to convert `.jkl` texel UVs into normalized `[0, 1]` UVs (defaults to `64x64` when
	 *        omitted or zero).
	 * @return True when at least one drawable surface was built.
	 */
	bool build(const JklMap& map, std::span<const glm::uvec2> materialSizes = {});

	/** @brief True when @ref build succeeded. */
	[[nodiscard]] bool isValid() const noexcept
	{
		return map_ != nullptr && !drawables_.empty();
	}
	/** @brief Why @ref build failed; empty on success. */
	[[nodiscard]] const std::string& error() const noexcept
	{
		return error_;
	}
	/** @brief Flattened static vertex array uploaded once by the renderer. */
	[[nodiscard]] const std::vector<JklVertex>& vertices() const noexcept
	{
		return vertices_;
	}
	/** @brief Total number of drawable surfaces across all sectors. */
	[[nodiscard]] std::size_t drawableSurfaceCount() const noexcept
	{
		return drawables_.size();
	}
	/** @brief Total number of indices across all drawable surfaces. */
	[[nodiscard]] std::size_t indexCount() const noexcept
	{
		return triangleIndices_.size();
	}
	/** @brief Total number of directed portal links in the sector graph. */
	[[nodiscard]] std::size_t portalCount() const noexcept
	{
		return totalPortals_;
	}

	/**
	 * @brief Finds the sector containing @p point in level space.
	 * @param point World-space position in level (Z-up) coordinates.
	 * @return Sector index, or `-1` when @p point is outside every sector's bounds.
	 */
	[[nodiscard]] std::int32_t sectorAt(const glm::vec3& point) const noexcept;

	/**
	 * @brief Culls one frame via recursive 3D portal-frustum traversal into @p out.
	 * @param frustum Camera view frustum in level space; an invalid frustum culls nothing.
	 * @param eye Camera position in level space.
	 * @param out Receives the material-sorted index list and traversal counters.
	 */
	void cull(const Elv::Util::Frustum& frustum, const glm::vec3& eye, JklDrawList& out) const;

	/** @brief Enables or disables portal-graph culling (when false, frustum-culls all sectors). */
	void setPortalCullingEnabled(bool enabled) noexcept
	{
		portalCullingEnabled_ = enabled;
	}
	/** @brief Whether recursive portal culling is currently enabled. */
	[[nodiscard]] bool portalCullingEnabled() const noexcept
	{
		return portalCullingEnabled_;
	}
	/** @brief Sets the maximum recursive portal depth (clamped to `[1, 64]`, default `32`). */
	void setMaxPortalDepth(std::uint32_t depth) noexcept
	{
		maxPortalDepth_ = depth < 1u ? 1u : (depth > 64u ? 64u : depth);
	}
	/** @brief Current maximum recursive portal depth. */
	[[nodiscard]] std::uint32_t maxPortalDepth() const noexcept
	{
		return maxPortalDepth_;
	}

private:
	struct Drawable {
		std::int32_t material = -1;
		std::uint32_t firstIndex = 0;
		std::uint32_t indexCount = 0;
		std::uint32_t rank = 0;
		bool translucent = false;
		bool water = false;
		bool hasDrawableMirror = false;
		std::uint32_t surfaceIndex = 0;
		std::uint32_t mirrorSurfaceIndex = 0;
		glm::vec3 cullPlanePoint { 0.0f };
		glm::vec3 cullPlaneNormal { 0.0f, 0.0f, 1.0f };
	};

	struct Portal {
		std::uint32_t targetSector = 0;
		Elv::Util::Aabb bounds {};
		glm::vec3 center { 0.0f };
		glm::vec3 normal { 0.0f, 0.0f, 1.0f };
		std::vector<glm::vec3> vertices;
	};

	struct SectorEntry {
		Elv::Util::Aabb bounds {};
		std::vector<std::uint32_t> drawables;
		std::vector<Portal> portals;
	};

	void traverseSector(std::uint32_t sectorIndex, const glm::vec3& eye,
						const std::vector<Elv::Util::Plane>& clipPlanes, std::uint32_t depth,
						JklDrawList& out) const;

	const JklMap* map_ = nullptr;
	std::vector<JklVertex> vertices_;
	std::vector<Drawable> drawables_;
	std::vector<std::uint32_t> triangleIndices_;
	std::vector<SectorEntry> sectors_;
	std::size_t totalPortals_ = 0;
	std::string error_;

	mutable std::vector<std::uint32_t> seenDrawable_;
	mutable std::vector<std::uint32_t> seenSector_;
	mutable std::vector<std::uint8_t> onStack_;
	mutable std::vector<std::uint32_t> visible_;
	mutable std::uint32_t frame_ = 0;
	bool portalCullingEnabled_ = true;
	std::uint32_t maxPortalDepth_ = 32u;
};

} // namespace Jkl
} // namespace Lotte

#endif // LTEJKLCULL_HPP
