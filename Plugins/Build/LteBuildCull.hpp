#ifndef LTEBUILDCULL_HPP
#define LTEBUILDCULL_HPP
/**
 * @file LteBuildCull.hpp
 * @brief 2.5D Build Engine geometry builder and recursive portal-frustum culler: triangulates
 *        sloped concave/holed floors and ceilings, builds solid and upper/lower portal walls, and
 *        culls frames into picnum-batched index lists.
 *
 * All geometry emitted by @ref Lotte::Build::BuildCuller is already converted into right-handed
 * Y-up engine metres (`ex = bx / 512`, `ey = -bz / 8192`, `ez = by / 512`), so the renderer
 * uploads @ref Lotte::Build::BuildCuller::vertices directly and hands the engine-space camera
 * frustum and eye straight to @ref Lotte::Build::BuildCuller::cull.
 *
 * @section ltebuild_cull_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | frustum & clip planes | `Elv::Util::Frustum`, `Elv::Util::Plane` | a second plane/frustum type |
 * | sector & portal bounds | `Elv::Util::Aabb` | a second bound type |
 * | tile dimensions | `BuildArtBank` (`LteBuildArt.hpp`) | a second tile metadata table |
 */
#include <Build/BuildLib.hpp>
#include <Build/LteBuildArt.hpp>
#include <Build/LteBuildMap.hpp>
#include <Elvavena/Util/Math/ElvFrustum.hpp>
#include <glm/glm.hpp>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace Lotte {
namespace Build {

/** @brief Build-to-engine coordinate conversion scale (`512` Build XY units = `1.0` metre). */
constexpr float kBuildXyToMetres = 1.0f / 512.0f;
/** @brief Build-to-engine Z conversion scale (`16 * 512 = 8192` Build Z units = `1.0` metre). */
constexpr float kBuildZToMetres = 1.0f / 8192.0f;

/**
 * @brief Converts a Build Engine `(x, y, z)` point (`+Z` down) into right-handed Y-up metres.
 * @param bx Build X coordinate.
 * @param by Build Y coordinate.
 * @param bz Build Z coordinate (`+Z` downward).
 * @return Engine-space Y-up position in metres.
 */
[[nodiscard]] inline glm::vec3 buildToEngine(float bx, float by, float bz) noexcept
{
	return glm::vec3(bx * kBuildXyToMetres, -bz * kBuildZToMetres, by * kBuildXyToMetres);
}

/** @brief One flattened draw vertex emitted by @ref BuildCuller::build (engine Y-up metres). */
struct BuildVertex {
	/// @brief World-space position in Y-up metres.
	glm::vec3 position { 0.0f };
	/// @brief Unit surface normal in Y-up space.
	glm::vec3 normal { 0.0f, 1.0f, 0.0f };
	/// @brief Normalized texture coordinates.
	glm::vec2 uv { 0.0f };
};

/** @brief One draw call range in @ref BuildDrawList::indices for a single Build `picnum`. */
struct BuildBatch {
	/// @brief Build tile number (`picnum`).
	std::uint32_t picnum = 0;
	/// @brief First index of the batch in @ref BuildDrawList::indices.
	std::uint32_t firstIndex = 0;
	/// @brief Number of indices in the batch.
	std::uint32_t indexCount = 0;
	/// @brief True when this batch represents a water surface (`loTag` 1 floor / `loTag` 2 ceiling).
	bool water = false;
};

/** @brief Per-frame output of @ref BuildCuller::cull. */
struct BuildDrawList {
	/// @brief Visible triangle indices addressing @ref BuildCuller::vertices, in `picnum` batch order.
	std::vector<std::uint32_t> indices;
	/// @brief One batch per visible `picnum`.
	std::vector<BuildBatch> batches;
	/// @brief Drawable surfaces (walls, floors, ceilings) emitted this frame.
	std::uint32_t visibleSurfaces = 0;
	/// @brief Distinct sectors visited this frame.
	std::uint32_t visibleSectors = 0;
	/// @brief Portal transitions accepted during traversal.
	std::uint32_t traversedPortals = 0;

	/** @brief Empties the list while retaining capacity. */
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
 * @brief 2.5D sector geometry builder and recursive portal-frustum culler for one @ref BuildMap.
 */
class MH_BUILD_API BuildCuller {
public:
	BuildCuller() = default;

	/**
	 * @brief Builds walls, triangulated floors/ceilings and the sector-portal graph from @p map.
	 * @param map Parsed Build v7 level; must outlive this culler.
	 * @param art Optional loaded tile bank used to query exact `(width, height)` per `picnum` for
	 *        UV scaling (defaults to `64x64` when omitted or missing).
	 * @return True when at least one drawable surface was emitted.
	 */
	bool build(const BuildMap& map, const BuildArtBank* art = nullptr);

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
	/** @brief Static vertex array in engine Y-up metres. */
	[[nodiscard]] const std::vector<BuildVertex>& vertices() const noexcept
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
	/** @brief Total number of directed portal walls in the sector graph. */
	[[nodiscard]] std::size_t portalCount() const noexcept
	{
		return totalPortals_;
	}

	/**
	 * @brief Finds the sector containing @p enginePoint (engine Y-up metres).
	 * @param enginePoint World-space position in Y-up metres.
	 * @return Sector index, or `-1` when outside every sector.
	 */
	[[nodiscard]] std::int32_t sectorAt(const glm::vec3& enginePoint) const noexcept;

	/**
	 * @brief Culls one frame via recursive 3D portal-frustum traversal into @p out.
	 * @param frustum Camera view frustum in engine Y-up space.
	 * @param eye Camera position in engine Y-up metres.
	 * @param out Receives the picnum-sorted index list and counters.
	 */
	void cull(const Elv::Util::Frustum& frustum, const glm::vec3& eye, BuildDrawList& out) const;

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
		std::uint32_t picnum = 0;
		std::uint32_t firstIndex = 0;
		std::uint32_t indexCount = 0;
		std::uint32_t rank = 0;
		bool water = false;
	};

	struct Portal {
		std::uint32_t targetSector = 0;
		Elv::Util::Aabb bounds {};
		glm::vec3 center { 0.0f };
		glm::vec3 normal { 0.0f, 0.0f, 1.0f };
		glm::vec3 vertices[4] {};
	};

	struct SectorEntry {
		Elv::Util::Aabb bounds {};
		std::vector<std::uint32_t> drawables;
		std::vector<Portal> portals;
	};

	void traverseSector(std::uint32_t sectorIndex, const glm::vec3& eye,
						const std::vector<Elv::Util::Plane>& clipPlanes, std::uint32_t depth,
						BuildDrawList& out) const;

	const BuildMap* map_ = nullptr;
	std::vector<BuildVertex> vertices_;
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

} // namespace Build
} // namespace Lotte

#endif // LTEBUILDCULL_HPP
