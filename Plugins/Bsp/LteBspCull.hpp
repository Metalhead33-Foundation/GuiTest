#ifndef LTEBSPCULL_HPP
#define LTEBSPCULL_HPP
/**
 * @file LteBspCull.hpp
 * @brief The drawable form of a map and the per-frame culler: one traversal, one index list,
 *        one draw per (texture, lightmap) batch.
 *
 * The obvious way to draw a level of this format is a draw call per BSP node, or one static mesh
 * for the whole map. Both are wrong here for the same reason: the level is a few megabytes of
 * tiny triangles sharing a handful of textures, and the hardware wants one big indexed draw per
 * texture. So the vertex array is uploaded once, and **each frame rewrites one index buffer**:
 * the culler walks the tree, keeps the leaves the frustum and the visibility matrix allow, and
 * appends their surfaces' triangles to the index list in batch order. The index list is the
 * whole per-frame output, and a caller uploads it into a buffer it already owns.
 *
 * @section ltebsp_cull_traversal What the traversal does
 *
 * 1. Find the leaf the eye is in by descending the tree (`leafAt`) and take its cluster.
 * 2. From the root, visit both children of every node whose bounds touch the frustum (an
 *    explicit stack, so a deep tree cannot overflow the call stack). The boxes the traversal
 *    tests are **grown**, not the ones the file stores: a leaf's box is the spatial partition's
 *    cell, while a surface the leaf lists can be a wall that reaches far past it (the reference
 *    renderer never frustum-culls a leaf's surfaces by the leaf's own box either). `build`
 *    therefore stores, per leaf, its box joined with the boxes of every surface it lists, and
 *    per node, its box joined with its children's - so a frustum verdict can only drop a leaf
 *    whose *surfaces* are all outside the view.
 * 3. At a leaf: skip it when the visibility matrix says the camera's cluster cannot see the
 *    leaf's cluster. A leaf with no cluster (`cluster == -1`) is never skipped - it has no row
 *    to refuse it, and drawing one leaf too many is the safe direction. Two rules keep the row
 *    from lying about a camera that is not standing in a room:
 *    - when the eye's leaf has no cluster (the camera clipped into solid) the culler keeps the
 *      last cluster it had instead of turning the matrix off - off shows everything behind the
 *      wall and snaps back the frame after;
 *    - `setPvsNearRadius` keeps every leaf whose grown box is closer than the radius, which is
 *      the case of the void cells the format creates inside walls: their cluster's row is not
 *      the room's, and geometry right in front of the eye must not vanish because of it.
 * 4. Collect the leaf's drawable surfaces, once each (a surface may be named by more than one
 *    leaf), sort them by their batch rank and append their triangles.
 *
 * The per-frame index list is therefore `BspDrawList::indices`, and `BspDrawList::batches` says
 * which range of it belongs to which (texture, lightmap) pair - one draw per batch, in order.
 *
 * @section ltebsp_cull_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | frustum | `Elv::Util::Frustum` (`ElvFrustum.hpp`) | a second plane extraction |
 * | node/leaf bounds | `Elv::Util::Aabb` | a second bound type |
 * | plane tests | `Elv::Util::Plane::signedDistance` | a second plane equation |
 * | the parsed level | `BspMap` (`LteBspMap.hpp`) | a second copy of the format |
 *
 * @note `cull` keeps its scratch (the dedupe stamps, the visible-surface list and the traversal
 *       stack) inside the culler and reuses it, so one culler is neither re-entrant nor safe to
 *       share between threads. One culler per thread is the intended use.
 */
#include <Bsp/BspLib.hpp>
#include <Bsp/LteBspMap.hpp>
#include <Elvavena/Util/Math/ElvFrustum.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <string>
#include <vector>

namespace Lotte {
namespace Bsp {

/** @brief One draw a frame makes: an index range and the (texture, lightmap) key it belongs to. */
struct BspBatch {
	/// @brief Index into @ref BspMap::textures.
	std::uint32_t texture = 0;
	/// @brief Index into the lightmap array, or `-1` for an unlit surface.
	std::int32_t lightmap = -1;
	/// @brief First index of the batch in @ref BspDrawList::indices.
	std::uint32_t firstIndex = 0;
	/// @brief Number of indices the batch draws.
	std::uint32_t indexCount = 0;
};

/**
 * @brief One frame's output: the index list and the batches over it.
 *
 * The indices address the level's vertex array in the order @ref BspMap::vertices holds it, which
 * is the order the caller uploads that array in.
 */
struct BspDrawList {
	/// @brief The frame's indices, in batch order.
	std::vector<std::uint32_t> indices;
	/// @brief One entry per (texture, lightmap) pair the frame draws, in index order.
	std::vector<BspBatch> batches;
	/// @brief Surfaces that contributed indices this frame.
	std::uint32_t visibleSurfaces = 0;
	/// @brief Leaves the traversal accepted.
	std::uint32_t visibleLeafs = 0;
	/// @brief Nodes the traversal expanded.
	std::uint32_t visitedNodes = 0;

	/** @brief Empties the list but keeps its capacity, so the next frame allocates nothing. */
	void clear() noexcept
	{
		indices.clear();
		batches.clear();
		visibleSurfaces = 0;
		visibleLeafs = 0;
		visitedNodes = 0;
	}
};

/**
 * @brief The drawable form of one map and its per-frame culler.
 *
 * Build it once per map (@ref build), then call @ref cull once per frame. The map it points at
 * must outlive the culler.
 */
class MH_BSP_API BspCuller {
public:
	BspCuller() = default;
	/**
	 * @brief Builds the culler for one map.
	 * @param map The parsed level; must outlive this culler.
	 */
	explicit BspCuller(const BspMap& map)
	{
		build(map);
	}

	/**
	 * @brief Builds the drawable surface table for @p map.
	 * @param map The parsed level; must outlive this culler.
	 * @return True when at least one drawable surface was found.
	 */
	bool build(const BspMap& map);

	/** @brief True when the culler has a map and something to draw. */
	[[nodiscard]] bool isValid() const noexcept
	{
		return map_ != nullptr && !drawables_.empty();
	}
	/** @brief Why @ref build found nothing; empty otherwise. */
	[[nodiscard]] const std::string& error() const noexcept
	{
		return error_;
	}
	/** @brief Number of drawable surfaces (planar and triangle-soup surfaces with triangles). */
	[[nodiscard]] std::size_t drawableSurfaceCount() const noexcept
	{
		return drawables_.size();
	}
	/** @brief Total number of indices every drawable surface owns. */
	[[nodiscard]] std::size_t indexCount() const noexcept
	{
		return triangleIndices_.size();
	}

	/**
	 * @brief Finds the leaf containing a point.
	 * @param point World-space position.
	 * @return The leaf index, or `-1` when the map has no tree or the point falls outside it.
	 */
	[[nodiscard]] std::int32_t leafAt(const glm::vec3& point) const noexcept;

	/**
	 * @brief Culls one frame into @p out.
	 * @param frustum The view frustum, world space; an invalid frustum culls nothing.
	 * @param eye Camera position, used to find the viewer's leaf and cluster.
	 * @param out Receives the index list, the batches and the counters; cleared first.
	 */
	void cull(const Elv::Util::Frustum& frustum, const glm::vec3& eye, BspDrawList& out) const;

	/**
	 * @brief Radius around the eye inside which the visibility matrix cannot hide a leaf.
	 * @param radius World units; `0` (the default) applies the matrix as the level compiled it.
	 *
	 * The reference renderer only ever views a level from a player's leaf, inside a room. A free
	 * camera also passes through the thin void cells the format leaves inside walls, whose
	 * cluster's row is not the room's - from there the matrix hides the floor a few dozen units
	 * ahead. A leaf whose grown box is closer than this radius is kept whatever the row says;
	 * the matrix still culls everything farther away.
	 */
	void setPvsNearRadius(float radius) noexcept
	{
		pvsNearRadius_ = radius > 0.0f ? radius : 0.0f;
	}
	/** @brief The radius set by @ref setPvsNearRadius; `0` when the matrix is applied as is. */
	[[nodiscard]] float pvsNearRadius() const noexcept
	{
		return pvsNearRadius_;
	}

private:
	/// @brief One drawable surface: a batch key and a range in @ref triangleIndices_.
	struct Drawable {
		std::uint32_t texture = 0;
		std::int32_t lightmap = -1;
		std::uint32_t firstIndex = 0;
		std::uint32_t indexCount = 0;
		std::uint32_t rank = 0;
	};

	const BspMap* map_ = nullptr;
	std::vector<Drawable> drawables_;
	std::vector<std::uint32_t> triangleIndices_;
	std::vector<std::uint32_t> leafDrawables_;
	/// @brief Per-leaf bounds joined with the surfaces the leaf lists (see the traversal note).
	std::vector<Elv::Util::Aabb> leafBounds_;
	/// @brief Per-node bounds joined with its children's grown bounds.
	std::vector<Elv::Util::Aabb> nodeBounds_;
	std::string error_;

	// Scratch, reused across frames; see the note about threading in the file block.
	mutable std::vector<std::uint32_t> seen_;
	mutable std::vector<std::uint32_t> visible_;
	mutable std::vector<std::int32_t> stack_;
	mutable std::uint32_t frame_ = 0;
	/// @brief The last cluster the eye was in; kept while the eye is inside solid (see `cull`).
	mutable std::uint32_t lastEyeCluster_ = ~std::uint32_t(0);
	/// @brief Radius inside which the visibility matrix cannot hide a leaf; `0` applies it as is.
	float pvsNearRadius_ = 0.0f;
};

} // namespace Bsp
} // namespace Lotte

#endif // LTEBSPCULL_HPP
