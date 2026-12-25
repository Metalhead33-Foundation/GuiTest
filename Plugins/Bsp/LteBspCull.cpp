/**
 * @file LteBspCull.cpp
 * @brief The drawable surface table, the tree traversal and the per-frame index list.
 */
#include <Bsp/LteBspCull.hpp>
#include <algorithm>
#include <numeric>

namespace Lotte {
namespace Bsp {
namespace {

/// @brief Marks a leaf-surface entry that has no drawable surface behind it.
constexpr std::uint32_t kNoDrawable = 0xFFFFFFFFu;
/// @brief A leaf-surface index with no cluster is never PVS-culled.
constexpr std::uint32_t kNoCluster = 0xFFFFFFFFu;
/// @brief The IBSP 46/47 surface flags that mean "this is not a surface to draw": sky, nodraw,
/// hint and skip. The reference loader refuses a shader carrying any of them (`R_LoadSurfaces`),
/// and drawing them here would show the level's tool brushes and its sky as opaque geometry.
constexpr std::uint32_t kSkipSurfaceFlags = 0x4u | 0x80u | 0x100u | 0x200u;

/// @brief Whether a surface carries a flag that keeps it out of the drawable table.
bool isSkippedSurface(const BspMap& map, const BspSurface& surface) noexcept
{
	if (surface.texture >= map.textures.size())
		return false;
	return (map.textures[surface.texture].surfaceFlags & kSkipSurfaceFlags) != 0u;
}

/// @brief Squared distance from a point to a box; zero for a point inside it.
float squaredDistanceToBox(const glm::vec3& point, const Elv::Util::Aabb& box) noexcept
{
	if (box.isEmpty())
		return 0.0f;
	const glm::vec3 clamped = glm::clamp(point, box.minimum, box.maximum);
	const glm::vec3 delta = point - clamped;
	return glm::dot(delta, delta);
}

} // namespace

bool BspCuller::build(const BspMap& map)
{
	map_ = nullptr;
	drawables_.clear();
	triangleIndices_.clear();
	leafDrawables_.clear();
	leafBounds_.clear();
	nodeBounds_.clear();
	lastEyeCluster_ = kNoCluster;
	error_.clear();
	if (!map.isValid()) {
		error_ = "the map did not parse";
		return false;
	}
	map_ = &map;

	std::vector<std::uint32_t> surfaceToDrawable(map.surfaces.size(), kNoDrawable);
	for (std::uint32_t index = 0; index < map.surfaces.size(); ++index) {
		const BspSurface& surface = map.surfaces[index];
		if (surface.kind != BspSurfaceKind::Planar && surface.kind != BspSurfaceKind::TriangleSoup)
			continue;
		if (isSkippedSurface(map, surface))
			continue;
		const std::uint32_t first = static_cast<std::uint32_t>(triangleIndices_.size());
		if (surface.indexCount >= 3u) {
			const std::uint32_t count = surface.indexCount - surface.indexCount % 3u;
			// The file's index list is **relative to the surface's own vertex range**: the
			// reference loader adds `firstVert` to the vertex pointer and copies the index values
			// unchanged, so a value `v` names `vertices[firstVertex + v]`. This table is absolute,
			// so a consumer's vertex buffer is the level's vertex array exactly as it stands.
			bool valid = true;
			for (std::uint32_t at = 0; at < count && valid; ++at) {
				const std::uint32_t local = map.indices[surface.firstIndex + at];
				valid = std::size_t(surface.firstVertex) + local < map.vertices.size();
			}
			if (!valid) {
				triangleIndices_.resize(first);
				continue;
			}
			for (std::uint32_t at = 0; at < count; ++at) {
				triangleIndices_.push_back(surface.firstVertex + map.indices[surface.firstIndex + at]);
			}
		} else if (surface.vertexCount >= 3u) {
			for (std::uint32_t corner = 1; corner + 1u < surface.vertexCount; ++corner) {
				triangleIndices_.push_back(surface.firstVertex);
				triangleIndices_.push_back(surface.firstVertex + corner);
				triangleIndices_.push_back(surface.firstVertex + corner + 1u);
			}
		} else {
			continue;
		}
		if (triangleIndices_.size() - first < 3u) {
			triangleIndices_.resize(first);
			continue;
		}
		Drawable drawable;
		drawable.texture = surface.texture;
		drawable.lightmap = surface.lightmap;
		drawable.firstIndex = first;
		drawable.indexCount = static_cast<std::uint32_t>(triangleIndices_.size()) - first;
		surfaceToDrawable[index] = static_cast<std::uint32_t>(drawables_.size());
		drawables_.push_back(drawable);
	}
	if (drawables_.empty()) {
		error_ = "the map has no drawable surfaces";
		map_ = nullptr;
		return false;
	}

	// One stable order over the whole level: the per-frame sort then only orders what is visible,
	// and two frames with the same visible set produce the same index list.
	std::vector<std::uint32_t> order(drawables_.size());
	std::iota(order.begin(), order.end(), 0u);
	std::stable_sort(order.begin(), order.end(), [this](std::uint32_t left, std::uint32_t right) {
		const Drawable& a = drawables_[left];
		const Drawable& b = drawables_[right];
		if (a.texture != b.texture)
			return a.texture < b.texture;
		return a.lightmap < b.lightmap;
	});
	for (std::uint32_t rank = 0; rank < order.size(); ++rank)
		drawables_[order[rank]].rank = rank;

	// Leaf surface -> drawable surface, in the same order the leaf ranges describe.
	leafDrawables_.assign(map.leafSurfaces.size(), kNoDrawable);
	for (std::size_t index = 0; index < map.leafSurfaces.size(); ++index)
		leafDrawables_[index] = surfaceToDrawable[map.leafSurfaces[index]];

	// The traversal's boxes: a leaf's own box is the partition cell, and a surface it lists can
	// reach far past it (a wall anchored to a small leaf). Culling on the cell alone drops the
	// surface while it is still in view, which shows up as geometry that pops in and out as the
	// camera moves. So each leaf's box is joined with the boxes of every surface it lists, and
	// each node's box with its children's - see the traversal note in the header.
	std::vector<Elv::Util::Aabb> surfaceBounds(map.surfaces.size());
	for (std::uint32_t index = 0; index < map.surfaces.size(); ++index) {
		// Only what can be drawn grows a box: a skipped or undrawable surface (a sky brush, a tool
		// brush, a flare) would otherwise widen the leaf's box and cost the culler its pruning.
		if (surfaceToDrawable[index] == kNoDrawable)
			continue;
		const BspSurface& surface = map.surfaces[index];
		Elv::Util::Aabb& box = surfaceBounds[index];
		for (std::uint32_t at = 0; at < surface.vertexCount; ++at) {
			const std::size_t vertex = std::size_t(surface.firstVertex) + at;
			if (vertex >= map.vertices.size())
				break;
			const glm::vec3& point = map.vertices[vertex].position;
			box.minimum = glm::min(box.minimum, point);
			box.maximum = glm::max(box.maximum, point);
		}
	}
	leafBounds_.resize(map.leafs.size());
	for (std::size_t index = 0; index < map.leafs.size(); ++index) {
		const BspLeaf& leaf = map.leafs[index];
		Elv::Util::Aabb& box = leafBounds_[index];
		box = leaf.bounds;
		const std::size_t last = std::min(std::size_t(leaf.firstSurface) + leaf.surfaceCount,
				map.leafSurfaces.size());
		for (std::size_t at = leaf.firstSurface; at < last; ++at) {
			const Elv::Util::Aabb& surfaceBox = surfaceBounds[map.leafSurfaces[at]];
			if (surfaceBox.isEmpty())
				continue;
			box.minimum = glm::min(box.minimum, surfaceBox.minimum);
			box.maximum = glm::max(box.maximum, surfaceBox.maximum);
		}
	}
	nodeBounds_.resize(map.nodes.size());
	for (std::size_t index = 0; index < map.nodes.size(); ++index)
		nodeBounds_[index] = map.nodes[index].bounds;
	// Bottom-up: each pass lifts one level of children into their parents, and the loop stops as
	// soon as a pass changes nothing. A malformed tree that points at its own ancestors cannot
	// loop here: the boxes only ever grow and the pass count is bounded by the node count.
	bool changed = true;
	for (std::size_t pass = 0; changed && pass <= map.nodes.size(); ++pass) {
		changed = false;
		for (std::size_t index = 0; index < map.nodes.size(); ++index) {
			const BspNode& node = map.nodes[index];
			Elv::Util::Aabb& box = nodeBounds_[index];
			for (const std::int32_t child : node.children) {
				const Elv::Util::Aabb* other = nullptr;
				if (child < 0) {
					const std::size_t leaf = static_cast<std::size_t>(-child - 1);
					if (leaf < leafBounds_.size())
						other = &leafBounds_[leaf];
				} else if (static_cast<std::size_t>(child) < nodeBounds_.size()) {
					other = &nodeBounds_[static_cast<std::size_t>(child)];
				}
				if (other == nullptr || other->isEmpty())
					continue;
				const glm::vec3 minimum = glm::min(box.minimum, other->minimum);
				const glm::vec3 maximum = glm::max(box.maximum, other->maximum);
				if (minimum != box.minimum || maximum != box.maximum) {
					box.minimum = minimum;
					box.maximum = maximum;
					changed = true;
				}
			}
		}
	}
	return true;
}

std::int32_t BspCuller::leafAt(const glm::vec3& point) const noexcept
{
	if (!map_ || map_->nodes.empty())
		return -1;
	std::uint32_t node = 0u;
	for (std::size_t guard = 0; guard <= map_->nodes.size(); ++guard) {
		const BspNode& current = map_->nodes[node];
		if (current.plane >= map_->planes.size())
			return -1;
		const float distance = map_->planes[current.plane].signedDistance(point);
		const std::int32_t child = distance >= 0.0f ? current.children[0] : current.children[1];
		if (child < 0) {
			const std::int32_t leaf = -(child + 1);
			return leaf >= 0 && static_cast<std::size_t>(leaf) < map_->leafs.size() ? leaf : -1;
		}
		if (static_cast<std::size_t>(child) >= map_->nodes.size())
			return -1;
		node = static_cast<std::uint32_t>(child);
	}
	return -1;
}

void BspCuller::cull(const Elv::Util::Frustum& frustum, const glm::vec3& eye, BspDrawList& out) const
{
	out.clear();
	if (!map_ || drawables_.empty())
		return;
	if (seen_.size() != drawables_.size())
		seen_.assign(drawables_.size(), 0u);
	if (++frame_ == 0u) {
		std::fill(seen_.begin(), seen_.end(), 0u);
		frame_ = 1u;
	}
	const auto markVisible = [this, &out](std::uint32_t drawable) {
		if (drawable == kNoDrawable || drawable >= drawables_.size())
			return;
		if (seen_[drawable] == frame_)
			return;
		seen_[drawable] = frame_;
		visible_.push_back(drawable);
	};
	const auto collectLeaf = [this, &out, &markVisible](std::uint32_t leafIndex) {
		if (leafIndex >= map_->leafs.size())
			return;
		const BspLeaf& leaf = map_->leafs[leafIndex];
		const std::size_t first = leaf.firstSurface;
		const std::size_t last = std::min(first + leaf.surfaceCount, leafDrawables_.size());
		for (std::size_t at = first; at < last; ++at)
			markVisible(leafDrawables_[at]);
	};

	visible_.clear();

	// Which cluster the eye is in, and so which visibility row applies (none when the map has no
	// matrix or the eye has not been in a leaf with a cluster yet). A camera that clips into
	// solid - a leaf with no cluster - keeps the last cluster it had: turning the matrix off for
	// a frame would show everything behind the wall and snap back on the next one.
	std::uint32_t eyeCluster = kNoCluster;
	if (const std::int32_t eyeLeaf = leafAt(eye); eyeLeaf >= 0) {
		const std::int32_t cluster = map_->leafs[static_cast<std::size_t>(eyeLeaf)].cluster;
		if (cluster >= 0)
			eyeCluster = static_cast<std::uint32_t>(cluster);
	}
	if (eyeCluster == kNoCluster)
		eyeCluster = lastEyeCluster_;
	else
		lastEyeCluster_ = eyeCluster;
	const bool pvs = map_->visibility.hasData() && eyeCluster != kNoCluster;
	const float nearLimit = pvsNearRadius_ * pvsNearRadius_;

	if (map_->nodes.empty()) {
		// No tree to walk: everything is visible, and the batch order is still the level's.
		for (std::uint32_t drawable = 0; drawable < drawables_.size(); ++drawable)
			markVisible(drawable);
		out.visibleLeafs = static_cast<std::uint32_t>(map_->leafs.size());
	} else {
		stack_.clear();
		stack_.push_back(0);
		while (!stack_.empty()) {
			const std::int32_t entry = stack_.back();
			stack_.pop_back();
			if (entry < 0) {
				const std::uint32_t leafIndex = static_cast<std::uint32_t>(-entry - 1);
				if (leafIndex >= map_->leafs.size())
					continue;
				const BspLeaf& leaf = map_->leafs[leafIndex];
				// The grown box, not the leaf's own: a surface the leaf lists can reach far past
				// the partition cell (see the traversal note in the header).
				const Elv::Util::Aabb& bounds =
					leafIndex < leafBounds_.size() ? leafBounds_[leafIndex] : leaf.bounds;
				if (frustum.isValid() && frustum.classify(bounds) == Elv::Util::Visibility::Outside)
					continue;
				if (pvs && leaf.cluster >= 0 &&
					!map_->visibility.visible(eyeCluster, static_cast<std::uint32_t>(leaf.cluster)) &&
					(pvsNearRadius_ <= 0.0f || squaredDistanceToBox(eye, bounds) > nearLimit))
					continue;
				++out.visibleLeafs;
				collectLeaf(leafIndex);
				continue;
			}
			const std::uint32_t nodeIndex = static_cast<std::uint32_t>(entry);
			if (nodeIndex >= map_->nodes.size())
				continue;
			++out.visitedNodes;
			// A node may only be expanded once: a malformed tree that points back at one of its
			// own ancestors is stopped here instead of looping forever.
			if (out.visitedNodes > map_->nodes.size())
				break;
			const BspNode& node = map_->nodes[nodeIndex];
			const Elv::Util::Aabb& nodeBounds =
				nodeIndex < nodeBounds_.size() ? nodeBounds_[nodeIndex] : node.bounds;
			if (frustum.isValid() && frustum.classify(nodeBounds) == Elv::Util::Visibility::Outside)
				continue;
			stack_.push_back(node.children[1]);
			stack_.push_back(node.children[0]);
		}
	}

	// Batch order: the level's own stable rank, so the index list depends only on what is visible.
	std::sort(visible_.begin(), visible_.end(), [this](std::uint32_t left, std::uint32_t right) {
		return drawables_[left].rank < drawables_[right].rank;
	});
	for (const std::uint32_t index : visible_) {
		const Drawable& drawable = drawables_[index];
		if (drawable.indexCount == 0u)
			continue;
		if (!out.batches.empty() && out.batches.back().texture == drawable.texture &&
			out.batches.back().lightmap == drawable.lightmap) {
			out.batches.back().indexCount += drawable.indexCount;
		} else {
			out.batches.push_back(BspBatch{drawable.texture, drawable.lightmap,
										   static_cast<std::uint32_t>(out.indices.size()), drawable.indexCount});
		}
		out.indices.insert(out.indices.end(), triangleIndices_.begin() + drawable.firstIndex,
						   triangleIndices_.begin() + drawable.firstIndex + drawable.indexCount);
		++out.visibleSurfaces;
	}
}

} // namespace Bsp
} // namespace Lotte
