#ifndef ELVBVH_HPP
#define ELVBVH_HPP
/**
 * @file ElvBvh.hpp
 * @brief Flat rebuildable and refittable axis-aligned bounding-volume hierarchy.
 *
 * `SpatialHash` works well when volumes share a similar world scale, but uniform grids
 * waste cells or clamp large bounds when a scene mixes centimetre props with kilometre
 * terrain. `Bvh` stores a compact binary tree over integer item indices and supports
 * O(depth) single-item refit, full bottom-up refit, box queries, frustum queries and
 * nearest-child-first ray traversal.
 *
 * @section elv_bvh_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | bounding volume and overlap | `Aabb`, `intersects` (`ElvBounds.hpp`) | a second box type |
 * | ray/box slab test | `Ray`, `intersects` (`ElvRay.hpp`) | a duplicate ray test |
 * | frustum classification | `Frustum`, `Frustum::classify` (`ElvFrustum.hpp`) | a duplicate plane test |
 *
 * The hierarchy owns no geometry or scene nodes; it stores caller-supplied item indices,
 * matching `SpatialHash`'s ownership model.
 */
#include <Elvavena/Util/Math/ElvBounds.hpp>
#include <Elvavena/Util/Math/ElvFrustum.hpp>
#include <Elvavena/Util/Math/ElvRay.hpp>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <utility>
#include <vector>

namespace Elv {
namespace Util {

/**
 * @brief Flat binary BVH over caller-indexed @ref Aabb volumes.
 *
 * Queries write each matching item index once, sorted ascending, so results are
 * deterministic regardless of build partitioning or traversal order.
 */
class Bvh {
public:
	/// @brief Sentinel marking an absent parent or child node index.
	static constexpr std::uint32_t kInvalidNode = ~std::uint32_t(0);

	/** @brief One internal or leaf node in the flat node array. */
	struct Node {
		/// @brief Enclosing axis-aligned bounds of this node's subtree.
		Aabb bounds;
		/// @brief Index of the parent node, or @ref kInvalidNode at the root.
		std::uint32_t parent = kInvalidNode;
		/// @brief First item offset in the index array for leaves, or left child index for internal nodes.
		std::uint32_t leftOrFirst = 0;
		/// @brief Right child index for internal nodes (valid when @ref count is zero).
		std::uint32_t right = kInvalidNode;
		/// @brief Item count in this leaf; zero marks an internal node.
		std::uint32_t count = 0;

		/** @brief Reports whether this node is a leaf. */
		[[nodiscard]] bool isLeaf() const noexcept { return count != 0; }
	};

	/** @brief Removes every node and item from the hierarchy. */
	void clear() noexcept
	{
		nodes_.clear();
		indices_.clear();
		itemBounds_.clear();
		itemToNode_.clear();
	}

	/** @brief Reports whether the hierarchy holds no non-empty items. */
	[[nodiscard]] bool empty() const noexcept { return nodes_.empty(); }

	/** @brief Number of items supplied to the last @ref build (including empty boxes). */
	[[nodiscard]] std::size_t itemCount() const noexcept { return itemBounds_.size(); }

	/** @brief Number of nodes in the flat tree. */
	[[nodiscard]] std::size_t nodeCount() const noexcept { return nodes_.size(); }

	/** @brief Bounds of the root node, or an empty box when the hierarchy is empty. */
	[[nodiscard]] Aabb rootBounds() const noexcept
	{
		return nodes_.empty() ? Aabb {} : nodes_[0].bounds;
	}

	/**
	 * @brief Rebuilds the hierarchy from @p volumes, using each slot's position as its item index.
	 * @param volumes Span of world-space bounding boxes; empty boxes are skipped cleanly.
	 * @return Number of non-empty items inserted into the tree.
	 */
	std::size_t build(std::span<const Aabb> volumes)
	{
		clear();
		itemBounds_.assign(volumes.begin(), volumes.end());
		itemToNode_.assign(volumes.size(), kInvalidNode);
		indices_.reserve(volumes.size());
		for (std::size_t i = 0; i < volumes.size(); ++i) {
			if (!volumes[i].isEmpty()) {
				indices_.push_back(static_cast<std::uint32_t>(i));
			}
		}
		if (indices_.empty()) {
			return 0;
		}
		nodes_.reserve(indices_.size() * 2u);
		buildSubtree(0, static_cast<std::uint32_t>(indices_.size()), kInvalidNode);
		return indices_.size();
	}

	/**
	 * @brief Updates one item's box and refits its leaf and ancestors up to the root.
	 * @param index Item index originally passed to @ref build.
	 * @param bounds New non-empty bounding box for the item.
	 * @return True when the item existed in the tree and was refitted.
	 */
	bool update(std::uint32_t index, const Aabb& bounds)
	{
		if (index >= itemBounds_.size()) return false;
		const std::uint32_t nodeIdx = itemToNode_[index];
		if (nodeIdx == kInvalidNode || bounds.isEmpty()) return false;
		itemBounds_[index] = bounds;

		std::uint32_t cursor = nodeIdx;
		while (cursor != kInvalidNode) {
			Node& node = nodes_[cursor];
			Aabb combined;
			if (node.isLeaf()) {
				for (std::uint32_t offset = 0; offset < node.count; ++offset) {
					combined.unionWith(itemBounds_[indices_[node.leftOrFirst + offset]]);
				}
			} else {
				combined.unionWith(nodes_[node.leftOrFirst].bounds);
				combined.unionWith(nodes_[node.right].bounds);
			}
			node.bounds = combined;
			cursor = node.parent;
		}
		return true;
	}

	/** @brief Recomputes every node's bounds bottom-up from the current item boxes. */
	void refit() noexcept
	{
		for (std::size_t i = nodes_.size(); i > 0; --i) {
			Node& node = nodes_[i - 1];
			Aabb combined;
			if (node.isLeaf()) {
				for (std::uint32_t offset = 0; offset < node.count; ++offset) {
					combined.unionWith(itemBounds_[indices_[node.leftOrFirst + offset]]);
				}
			} else {
				combined.unionWith(nodes_[node.leftOrFirst].bounds);
				combined.unionWith(nodes_[node.right].bounds);
			}
			node.bounds = combined;
		}
	}

	/**
	 * @brief Collects sorted unique item indices whose boxes overlap @p bounds.
	 * @param bounds Query box in world space.
	 * @param output Destination span; only as many indices as fit are written.
	 * @return Number of indices written to @p output.
	 */
	std::size_t queryBox(const Aabb& bounds, std::span<std::uint32_t> output) const
	{
		if (nodes_.empty() || bounds.isEmpty() || output.empty()) return 0;
		std::vector<std::uint32_t> hits;
		std::vector<std::uint32_t> stack;
		stack.reserve(64);
		stack.push_back(0);
		while (!stack.empty()) {
			const Node& node = nodes_[stack.back()];
			stack.pop_back();
			if (!intersects(node.bounds, bounds)) continue;
			if (node.isLeaf()) {
				for (std::uint32_t i = 0; i < node.count; ++i) {
					const std::uint32_t item = indices_[node.leftOrFirst + i];
					if (intersects(itemBounds_[item], bounds)) hits.push_back(item);
				}
			} else {
				stack.push_back(node.right);
				stack.push_back(node.leftOrFirst);
			}
		}
		return finalizeOutput(hits, output);
	}

	/**
	 * @brief Collects sorted unique item indices visible inside @p frustum.
	 * @param frustum Frustum to test against.
	 * @param output Destination span; only as many indices as fit are written.
	 * @return Number of indices written to @p output.
	 */
	std::size_t queryFrustum(const Frustum& frustum, std::span<std::uint32_t> output) const
	{
		if (nodes_.empty() || output.empty()) return 0;
		std::vector<std::uint32_t> hits;
		std::vector<std::uint32_t> stack;
		stack.reserve(64);
		stack.push_back(0);
		while (!stack.empty()) {
			const Node& node = nodes_[stack.back()];
			stack.pop_back();
			const Visibility vis = frustum.classify(node.bounds);
			if (vis == Visibility::Outside) continue;
			if (vis == Visibility::Inside) {
				collectSubtree(node, hits);
				continue;
			}
			if (node.isLeaf()) {
				for (std::uint32_t i = 0; i < node.count; ++i) {
					const std::uint32_t item = indices_[node.leftOrFirst + i];
					if (frustum.classify(itemBounds_[item]) != Visibility::Outside) {
						hits.push_back(item);
					}
				}
			} else {
				stack.push_back(node.right);
				stack.push_back(node.leftOrFirst);
			}
		}
		return finalizeOutput(hits, output);
	}

	/**
	 * @brief Traverses leaves hit by @p ray nearest-child-first, allowing @p onLeaf to shrink @p maxDistance.
	 * @tparam LeafFn Callable invoked as `onLeaf(std::uint32_t itemIndex, float& maxDistance)`.
	 * @param ray Ray to cast.
	 * @param maxDistance Maximum accepted entry distance; narrowed by the callback when a closer hit is found.
	 * @param onLeaf Leaf visitor invoked for each item whose AABB intersects within the active distance limit.
	 */
	template <class LeafFn>
	void raycast(const Ray& ray, float maxDistance, LeafFn&& onLeaf) const
	{
		if (nodes_.empty() || ray.isDegenerate()) return;
		float rootNear = 0.0f;
		if (!intersects(ray, nodes_[0].bounds, &rootNear) || rootNear > maxDistance) return;

		std::vector<std::pair<std::uint32_t, float>> stack;
		stack.reserve(64);
		stack.emplace_back(0u, rootNear);
		while (!stack.empty()) {
			const auto [nodeIdx, nodeNear] = stack.back();
			stack.pop_back();
			if (nodeNear > maxDistance) continue;
			const Node& node = nodes_[nodeIdx];
			if (node.isLeaf()) {
				for (std::uint32_t i = 0; i < node.count; ++i) {
					const std::uint32_t item = indices_[node.leftOrFirst + i];
					float itemNear = 0.0f;
					if (intersects(ray, itemBounds_[item], &itemNear) && itemNear <= maxDistance) {
						onLeaf(item, maxDistance);
					}
				}
				continue;
			}
			float leftNear = 0.0f;
			float rightNear = 0.0f;
			const bool hitLeft = intersects(ray, nodes_[node.leftOrFirst].bounds, &leftNear) &&
								 leftNear <= maxDistance;
			const bool hitRight = intersects(ray, nodes_[node.right].bounds, &rightNear) &&
								  rightNear <= maxDistance;
			if (hitLeft && hitRight) {
				// Push farther child first so the nearer child is popped next.
				if (leftNear <= rightNear) {
					stack.emplace_back(node.right, rightNear);
					stack.emplace_back(node.leftOrFirst, leftNear);
				} else {
					stack.emplace_back(node.leftOrFirst, leftNear);
					stack.emplace_back(node.right, rightNear);
				}
			} else if (hitLeft) {
				stack.emplace_back(node.leftOrFirst, leftNear);
			} else if (hitRight) {
				stack.emplace_back(node.right, rightNear);
			}
		}
	}

	/**
	 * @brief Collects sorted unique item indices whose boxes are intersected by @p ray.
	 * @param ray Ray to cast.
	 * @param output Destination span; only as many indices as fit are written.
	 * @param maxDistance Maximum entry distance along @p ray.
	 * @return Number of indices written to @p output.
	 */
	std::size_t queryRay(const Ray& ray, std::span<std::uint32_t> output,
						 float maxDistance = std::numeric_limits<float>::infinity()) const
	{
		if (output.empty()) return 0;
		std::vector<std::uint32_t> hits;
		raycast(ray, maxDistance, [&](std::uint32_t item, float&) { hits.push_back(item); });
		return finalizeOutput(hits, output);
	}

private:
	static constexpr std::uint32_t kMaxLeafSize = 4;

	std::uint32_t buildSubtree(std::uint32_t first, std::uint32_t count, std::uint32_t parent)
	{
		const std::uint32_t nodeIdx = static_cast<std::uint32_t>(nodes_.size());
		nodes_.push_back(Node {});
		nodes_[nodeIdx].parent = parent;

		Aabb nodeBounds;
		Aabb centroidBounds;
		for (std::uint32_t i = 0; i < count; ++i) {
			const Aabb& b = itemBounds_[indices_[first + i]];
			nodeBounds.unionWith(b);
			centroidBounds.expandToInclude(b.centre());
		}
		nodes_[nodeIdx].bounds = nodeBounds;

		if (count <= kMaxLeafSize) {
			nodes_[nodeIdx].leftOrFirst = first;
			nodes_[nodeIdx].count = count;
			for (std::uint32_t i = 0; i < count; ++i) {
				itemToNode_[indices_[first + i]] = nodeIdx;
			}
			return nodeIdx;
		}

		const glm::vec3 extent = centroidBounds.size();
		int axis = 0;
		if (extent.y > extent.x) axis = 1;
		if (extent.z > extent[axis]) axis = 2;

		const std::uint32_t mid = first + count / 2u;
		if (extent[axis] <= 1.0e-12f) {
			// Coincident centroids: split evenly by position so recursion always terminates.
		} else {
			const float split = (centroidBounds.minimum[axis] + centroidBounds.maximum[axis]) * 0.5f;
			const auto begin = indices_.begin() + std::ptrdiff_t(first);
			const auto end = begin + std::ptrdiff_t(count);
			const auto partitionPoint = std::partition(begin, end, [&](std::uint32_t item) {
				return itemBounds_[item].centre()[axis] < split;
			});
			const auto leftCount = static_cast<std::uint32_t>(partitionPoint - begin);
			if (leftCount > 0 && leftCount < count) {
				const std::uint32_t left = buildSubtree(first, leftCount, nodeIdx);
				const std::uint32_t right = buildSubtree(first + leftCount, count - leftCount, nodeIdx);
				nodes_[nodeIdx].leftOrFirst = left;
				nodes_[nodeIdx].right = right;
				return nodeIdx;
			}
			std::nth_element(begin, indices_.begin() + std::ptrdiff_t(mid), end,
							 [&](std::uint32_t a, std::uint32_t b) {
								 return itemBounds_[a].centre()[axis] < itemBounds_[b].centre()[axis];
							 });
		}

		const std::uint32_t leftCount = mid - first;
		const std::uint32_t left = buildSubtree(first, leftCount, nodeIdx);
		const std::uint32_t right = buildSubtree(mid, count - leftCount, nodeIdx);
		nodes_[nodeIdx].leftOrFirst = left;
		nodes_[nodeIdx].right = right;
		return nodeIdx;
	}

	void collectSubtree(const Node& root, std::vector<std::uint32_t>& hits) const
	{
		if (root.isLeaf()) {
			for (std::uint32_t i = 0; i < root.count; ++i) {
				hits.push_back(indices_[root.leftOrFirst + i]);
			}
			return;
		}
		std::vector<std::uint32_t> stack;
		stack.push_back(root.right);
		stack.push_back(root.leftOrFirst);
		while (!stack.empty()) {
			const Node& node = nodes_[stack.back()];
			stack.pop_back();
			if (node.isLeaf()) {
				for (std::uint32_t i = 0; i < node.count; ++i) {
					hits.push_back(indices_[node.leftOrFirst + i]);
				}
			} else {
				stack.push_back(node.right);
				stack.push_back(node.leftOrFirst);
			}
		}
	}

	static std::size_t finalizeOutput(std::vector<std::uint32_t>& hits,
									  std::span<std::uint32_t> output)
	{
		std::sort(hits.begin(), hits.end());
		hits.erase(std::unique(hits.begin(), hits.end()), hits.end());
		const std::size_t count = std::min(hits.size(), output.size());
		std::copy_n(hits.begin(), count, output.begin());
		return count;
	}

	std::vector<Node> nodes_;
	std::vector<std::uint32_t> indices_;
	std::vector<Aabb> itemBounds_;
	std::vector<std::uint32_t> itemToNode_;
};

} // namespace Util
} // namespace Elv

#endif // ELVBVH_HPP
