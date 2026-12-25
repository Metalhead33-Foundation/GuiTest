/**
 * @file LteBspCull.cpp
 * @brief The drawable surface table, patch tessellation, brush submodels, the tree traversal and
 *        the per-frame index list.
 */
#include <Bsp/LteBspCull.hpp>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <numeric>

namespace Lotte {
namespace Bsp {
namespace {

/// @brief Marks a leaf-surface entry that has no drawable surface behind it.
constexpr std::uint32_t kNoDrawable = 0xFFFFFFFFu;
/// @brief The IBSP 46/47 surface flags that mean "this is not a surface to draw": sky, nodraw,
/// hint and skip. The reference loader refuses a shader carrying any of them (`R_LoadSurfaces`),
/// and drawing them here would show the level's tool brushes and its sky as opaque geometry.
constexpr std::uint32_t kSkipSurfaceFlags = 0x4u | 0x80u | 0x100u | 0x200u;

/// @brief Whether a surface carries a flag or shader script directive that keeps it non-drawable.
bool isSkippedSurface(const BspMap& map, const BspSurface& surface,
		const BspShaderTable* shaders) noexcept
{
	if (surface.texture >= map.textures.size())
		return false;
	const BspTexture& texture = map.textures[surface.texture];
	if ((texture.surfaceFlags & kSkipSurfaceFlags) != 0u)
		return true;
	if (shaders != nullptr) {
		const std::optional<BspShaderInfo> info = shaders->resolve(texture.name);
		if (info && info->isSkipped())
			return true;
	}
	return false;
}

/// @brief Whether an entity classname describes an invisible brush volume (triggers, clips).
bool isInvisibleSubmodelClass(std::string_view classname) noexcept
{
	return classname.rfind("trigger_", 0) == 0 ||
		   classname.rfind("func_clip", 0) == 0 ||
		   classname.rfind("func_invisible", 0) == 0;
}

/// @brief Parses `"x y z"` from an entity's `origin` key.
bool parseOrigin(std::string_view text, glm::vec3& out) noexcept
{
	float x = 0.0f;
	float y = 0.0f;
	float z = 0.0f;
	if (std::sscanf(std::string(text).c_str(), "%f %f %f", &x, &y, &z) != 3)
		return false;
	out = glm::vec3(x, y, z);
	return true;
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

/// @brief Expands @p box to include @p point.
void expandBox(Elv::Util::Aabb& box, const glm::vec3& point) noexcept
{
	box.minimum = glm::min(box.minimum, point);
	box.maximum = glm::max(box.maximum, point);
}

/// @brief Expands @p box to include @p other when @p other is non-empty.
void expandBox(Elv::Util::Aabb& box, const Elv::Util::Aabb& other) noexcept
{
	if (other.isEmpty())
		return;
	box.minimum = glm::min(box.minimum, other.minimum);
	box.maximum = glm::max(box.maximum, other.maximum);
}

/// @brief Evaluates one biquadratic Bezier patch surface and appends its vertices and triangles.
bool tessellatePatch(const BspMap& map, const BspSurface& surface, const glm::vec3& origin,
		std::uint32_t subdivisions, std::vector<BspVertex>& extraVertices,
		std::vector<std::uint32_t>& triangleIndices, Elv::Util::Aabb& outBounds)
{
	const std::uint32_t width = surface.patchWidth;
	const std::uint32_t height = surface.patchHeight;
	if (width < 3u || height < 3u || (width & 1u) == 0u || (height & 1u) == 0u)
		return false;
	const std::size_t controlCount = std::size_t(width) * height;
	if (controlCount > surface.vertexCount ||
		std::size_t(surface.firstVertex) + controlCount > map.vertices.size())
		return false;

	const std::uint32_t subX = (width - 1u) / 2u;
	const std::uint32_t subY = (height - 1u) / 2u;
	const std::uint32_t cols = subX * subdivisions + 1u;
	const std::uint32_t rows = subY * subdivisions + 1u;
	const std::uint32_t baseVertex =
		static_cast<std::uint32_t>(map.vertices.size() + extraVertices.size());

	extraVertices.reserve(extraVertices.size() + std::size_t(cols) * rows);
	for (std::uint32_t r = 0; r < rows; ++r) {
		const std::uint32_t py = std::min(r / subdivisions, subY - 1u);
		const float v = static_cast<float>(r - py * subdivisions) / static_cast<float>(subdivisions);
		const float bv[3] { (1.0f - v) * (1.0f - v), 2.0f * v * (1.0f - v), v * v };
		const float dbv[3] { -2.0f * (1.0f - v), 2.0f * (1.0f - 2.0f * v), 2.0f * v };

		for (std::uint32_t c = 0; c < cols; ++c) {
			const std::uint32_t px = std::min(c / subdivisions, subX - 1u);
			const float u = static_cast<float>(c - px * subdivisions) / static_cast<float>(subdivisions);
			const float bu[3] { (1.0f - u) * (1.0f - u), 2.0f * u * (1.0f - u), u * u };
			const float dbu[3] { -2.0f * (1.0f - u), 2.0f * (1.0f - 2.0f * u), 2.0f * u };

			glm::vec3 pos(0.0f);
			glm::vec2 uv(0.0f);
			glm::vec2 lmUv(0.0f);
			glm::vec3 normal(0.0f);
			glm::vec4 colour(0.0f);
			glm::vec3 dPdu(0.0f);
			glm::vec3 dPdv(0.0f);

			for (std::uint32_t j = 0; j < 3u; ++j) {
				const std::uint32_t rowOffset = (2u * py + j) * width;
				for (std::uint32_t i = 0; i < 3u; ++i) {
					const BspVertex& cp = map.vertices[surface.firstVertex + rowOffset + 2u * px + i];
					const float w = bu[i] * bv[j];
					pos += w * cp.position;
					uv += w * cp.uv;
					lmUv += w * cp.lightmapUv;
					normal += w * cp.normal;
					colour += w * glm::vec4(cp.colour);
					dPdu += (dbu[i] * bv[j]) * cp.position;
					dPdv += (bu[i] * dbv[j]) * cp.position;
				}
			}

			const float normalLen = glm::length(normal);
			if (normalLen > 1e-6f) {
				normal /= normalLen;
			} else {
				const glm::vec3 geoNormal = glm::cross(dPdv, dPdu);
				const float geoLen = glm::length(geoNormal);
				normal = geoLen > 1e-6f ? (geoNormal / geoLen) : glm::vec3(0.0f, 0.0f, 1.0f);
			}

			BspVertex vertex;
			vertex.position = pos + origin;
			vertex.uv = uv;
			vertex.lightmapUv = lmUv;
			vertex.normal = normal;
			vertex.colour = glm::u8vec4(
				static_cast<std::uint8_t>(std::clamp(colour.r, 0.0f, 255.0f)),
				static_cast<std::uint8_t>(std::clamp(colour.g, 0.0f, 255.0f)),
				static_cast<std::uint8_t>(std::clamp(colour.b, 0.0f, 255.0f)),
				static_cast<std::uint8_t>(std::clamp(colour.a, 0.0f, 255.0f)));
			expandBox(outBounds, vertex.position);
			extraVertices.push_back(vertex);
		}
	}

	triangleIndices.reserve(triangleIndices.size() + std::size_t(rows - 1u) * (cols - 1u) * 6u);
	for (std::uint32_t r = 0; r + 1u < rows; ++r) {
		for (std::uint32_t c = 0; c + 1u < cols; ++c) {
			const std::uint32_t v00 = baseVertex + r * cols + c;
			const std::uint32_t v10 = v00 + 1u;
			const std::uint32_t v01 = v00 + cols;
			const std::uint32_t v11 = v01 + 1u;
			triangleIndices.push_back(v00);
			triangleIndices.push_back(v10);
			triangleIndices.push_back(v01);
			triangleIndices.push_back(v10);
			triangleIndices.push_back(v11);
			triangleIndices.push_back(v01);
		}
	}
	return true;
}

} // namespace

bool BspCuller::build(const BspMap& map, const BspShaderTable* shaders)
{
	map_ = nullptr;
	drawables_.clear();
	triangleIndices_.clear();
	extraVertices_.clear();
	leafDrawables_.clear();
	submodels_.clear();
	leafBounds_.clear();
	nodeBounds_.clear();
	eyeClusters_.clear();
	lastEyeClusters_.clear();
	error_.clear();
	if (!map.isValid()) {
		error_ = "the map did not parse";
		return false;
	}
	map_ = &map;

	// Resolve brush submodel (`models[1..]`) origins and invisible-entity filters from `entities`.
	struct SubmodelMeta {
		glm::vec3 origin{0.0f};
		bool skip = false;
	};
	std::vector<SubmodelMeta> submodelMeta(map.models.size());
	for (const BspEntity& entity : map.entities) {
		const std::string* modelValue = entity.value("model");
		if (!modelValue || modelValue->size() < 2u || (*modelValue)[0] != '*')
			continue;
		char* endPtr = nullptr;
		const unsigned long modelIndex = std::strtoul(modelValue->c_str() + 1, &endPtr, 10);
		if (endPtr == modelValue->c_str() + 1 || modelIndex == 0ul || modelIndex >= map.models.size())
			continue;
		SubmodelMeta& meta = submodelMeta[modelIndex];
		if (isInvisibleSubmodelClass(entity.classname())) {
			meta.skip = true;
			continue;
		}
		if (const std::string* originText = entity.value("origin"))
			parseOrigin(*originText, meta.origin);
	}

	std::vector<glm::vec3> surfaceOrigin(map.surfaces.size(), glm::vec3(0.0f));
	std::vector<bool> surfaceEntitySkipped(map.surfaces.size(), false);
	for (std::size_t modelIndex = 1u; modelIndex < map.models.size(); ++modelIndex) {
		const BspModel& model = map.models[modelIndex];
		const SubmodelMeta& meta = submodelMeta[modelIndex];
		const std::size_t first = model.firstSurface;
		const std::size_t last = std::min(first + model.surfaceCount, map.surfaces.size());
		for (std::size_t at = first; at < last; ++at) {
			surfaceOrigin[at] = meta.origin;
			if (meta.skip)
				surfaceEntitySkipped[at] = true;
		}
	}

	std::vector<std::uint32_t> surfaceToDrawable(map.surfaces.size(), kNoDrawable);
	std::vector<Elv::Util::Aabb> surfaceBounds(map.surfaces.size());
	for (std::uint32_t index = 0; index < map.surfaces.size(); ++index) {
		const BspSurface& surface = map.surfaces[index];
		if (surfaceEntitySkipped[index])
			continue;
		if (isSkippedSurface(map, surface, shaders))
			continue;

		const std::uint32_t first = static_cast<std::uint32_t>(triangleIndices_.size());
		const glm::vec3& origin = surfaceOrigin[index];
		const bool shifted = origin != glm::vec3(0.0f);

		if (surface.kind == BspSurfaceKind::Patch) {
			if (!tessellatePatch(map, surface, origin, patchSubdivision_, extraVertices_,
								 triangleIndices_, surfaceBounds[index])) {
				triangleIndices_.resize(first);
				continue;
			}
		} else if (surface.kind == BspSurfaceKind::Planar ||
				   surface.kind == BspSurfaceKind::TriangleSoup) {
			std::uint32_t vertexBase = surface.firstVertex;
			if (shifted && surface.vertexCount > 0u) {
				vertexBase = static_cast<std::uint32_t>(map.vertices.size() + extraVertices_.size());
				extraVertices_.reserve(extraVertices_.size() + surface.vertexCount);
				for (std::uint32_t at = 0; at < surface.vertexCount; ++at) {
					const std::size_t src = std::size_t(surface.firstVertex) + at;
					if (src >= map.vertices.size())
						break;
					BspVertex copy = map.vertices[src];
					copy.position += origin;
					extraVertices_.push_back(copy);
				}
			}

			if (surface.indexCount >= 3u) {
				const std::uint32_t count = surface.indexCount - surface.indexCount % 3u;
				// The file's index list is **relative to the surface's own vertex range**: the
				// reference loader adds `firstVert` to the vertex pointer and copies the index
				// values unchanged, so a value `v` names `vertices[firstVertex + v]`. This table
				// is absolute, so a consumer's vertex buffer is `map.vertices` followed by
				// `extraVertices()`.
				bool valid = true;
				for (std::uint32_t at = 0; at < count && valid; ++at) {
					const std::uint32_t local = map.indices[surface.firstIndex + at];
					valid = shifted ? (local < surface.vertexCount)
									: (std::size_t(surface.firstVertex) + local < map.vertices.size());
				}
				if (!valid) {
					triangleIndices_.resize(first);
					continue;
				}
				for (std::uint32_t at = 0; at < count; ++at) {
					triangleIndices_.push_back(vertexBase + map.indices[surface.firstIndex + at]);
				}
			} else if (surface.vertexCount >= 3u) {
				for (std::uint32_t corner = 1; corner + 1u < surface.vertexCount; ++corner) {
					triangleIndices_.push_back(vertexBase);
					triangleIndices_.push_back(vertexBase + corner);
					triangleIndices_.push_back(vertexBase + corner + 1u);
				}
			} else {
				continue;
			}

			Elv::Util::Aabb& box = surfaceBounds[index];
			for (std::uint32_t at = 0; at < surface.vertexCount; ++at) {
				const std::size_t vertex = std::size_t(surface.firstVertex) + at;
				if (vertex >= map.vertices.size())
					break;
				expandBox(box, map.vertices[vertex].position + origin);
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

	// Brush submodels (`models[1..]`): not referenced by `leafSurfaces`, so tracked separately
	// with their world-space AABBs and frustum-culled each frame.
	for (std::size_t modelIndex = 1u; modelIndex < map.models.size(); ++modelIndex) {
		if (submodelMeta[modelIndex].skip)
			continue;
		const BspModel& model = map.models[modelIndex];
		const glm::vec3& origin = submodelMeta[modelIndex].origin;
		const std::size_t first = model.firstSurface;
		const std::size_t last = std::min(first + model.surfaceCount, map.surfaces.size());
		Submodel entry;
		if (!model.bounds.isEmpty() && model.bounds.minimum != model.bounds.maximum) {
			entry.bounds = Elv::Util::Aabb{model.bounds.minimum + origin, model.bounds.maximum + origin};
		}
		for (std::size_t at = first; at < last; ++at) {
			if (surfaceToDrawable[at] == kNoDrawable)
				continue;
			entry.drawables.push_back(surfaceToDrawable[at]);
			expandBox(entry.bounds, surfaceBounds[at]);
		}
		if (!entry.drawables.empty())
			submodels_.push_back(std::move(entry));
	}

	// The traversal's boxes: a leaf's own box is the partition cell, and a surface it lists can
	// reach far past it (a wall anchored to a small leaf). Culling on the cell alone drops the
	// surface while it is still in view, which shows up as geometry that pops in and out as the
	// camera moves. So each leaf's box is joined with the boxes of every surface it lists, and
	// each node's box with its children's - see the traversal note in the header.
	leafBounds_.resize(map.leafs.size());
	for (std::size_t index = 0; index < map.leafs.size(); ++index) {
		const BspLeaf& leaf = map.leafs[index];
		Elv::Util::Aabb& box = leafBounds_[index];
		box = leaf.bounds;
		const std::size_t last = std::min(std::size_t(leaf.firstSurface) + leaf.surfaceCount,
				map.leafSurfaces.size());
		for (std::size_t at = leaf.firstSurface; at < last; ++at)
			expandBox(box, surfaceBounds[map.leafSurfaces[at]]);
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
	const auto markVisible = [this](std::uint32_t drawable) {
		if (drawable == kNoDrawable || drawable >= drawables_.size())
			return;
		if (seen_[drawable] == frame_)
			return;
		seen_[drawable] = frame_;
		visible_.push_back(drawable);
	};
	const auto collectLeaf = [this, &markVisible](std::uint32_t leafIndex) {
		if (leafIndex >= map_->leafs.size())
			return;
		const BspLeaf& leaf = map_->leafs[leafIndex];
		const std::size_t first = leaf.firstSurface;
		const std::size_t last = std::min(first + leaf.surfaceCount, leafDrawables_.size());
		for (std::size_t at = first; at < last; ++at)
			markVisible(leafDrawables_[at]);
	};

	visible_.clear();

	// Collect the eye's cluster set: always the leaf at `eye`, plus any non-solid leaf whose
	// partition box is within `pvsProbeRadius_` of `eye`. Unioning those rows stops a free
	// camera inside a thin void cell or on a trench rim from poisoning the far PVS.
	eyeClusters_.clear();
	const auto addEyeCluster = [this](std::uint32_t cluster) {
		if (std::find(eyeClusters_.begin(), eyeClusters_.end(), cluster) == eyeClusters_.end())
			eyeClusters_.push_back(cluster);
	};
	if (const std::int32_t eyeLeaf = leafAt(eye); eyeLeaf >= 0) {
		const std::int32_t cluster = map_->leafs[static_cast<std::size_t>(eyeLeaf)].cluster;
		if (cluster >= 0)
			addEyeCluster(static_cast<std::uint32_t>(cluster));
	}
	if (pvsEnabled_ && pvsProbeRadius_ > 0.0f && map_->visibility.hasData() && !map_->nodes.empty()) {
		const float probeLimit = pvsProbeRadius_ * pvsProbeRadius_;
		stack_.clear();
		stack_.push_back(0);
		std::size_t probeVisited = 0u;
		while (!stack_.empty()) {
			const std::int32_t entry = stack_.back();
			stack_.pop_back();
			if (entry < 0) {
				const std::uint32_t leafIndex = static_cast<std::uint32_t>(-entry - 1);
				if (leafIndex >= map_->leafs.size())
					continue;
				const BspLeaf& leaf = map_->leafs[leafIndex];
				if (leaf.cluster >= 0 && squaredDistanceToBox(eye, leaf.bounds) <= probeLimit)
					addEyeCluster(static_cast<std::uint32_t>(leaf.cluster));
				continue;
			}
			const std::uint32_t nodeIndex = static_cast<std::uint32_t>(entry);
			if (nodeIndex >= map_->nodes.size())
				continue;
			if (++probeVisited > map_->nodes.size())
				break;
			const BspNode& node = map_->nodes[nodeIndex];
			if (node.plane >= map_->planes.size())
				continue;
			const float distance = map_->planes[node.plane].signedDistance(eye);
			if (distance >= -pvsProbeRadius_)
				stack_.push_back(node.children[0]);
			if (distance <= pvsProbeRadius_)
				stack_.push_back(node.children[1]);
		}
	}
	if (eyeClusters_.empty())
		eyeClusters_ = lastEyeClusters_;
	else
		lastEyeClusters_ = eyeClusters_;

	const bool pvs = pvsEnabled_ && map_->visibility.hasData() && !eyeClusters_.empty();
	const float nearLimit = pvsNearRadius_ * pvsNearRadius_;
	const auto isClusterVisible = [this](std::uint32_t targetCluster) noexcept {
		for (const std::uint32_t source : eyeClusters_) {
			if (map_->visibility.visible(source, targetCluster))
				return true;
		}
		return false;
	};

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
					!isClusterVisible(static_cast<std::uint32_t>(leaf.cluster)) &&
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

		// Brush submodels (`models[1..]`): frustum-culled by their world-space AABB.
		for (const Submodel& submodel : submodels_) {
			if (frustum.isValid() && !submodel.bounds.isEmpty() &&
				frustum.classify(submodel.bounds) == Elv::Util::Visibility::Outside)
				continue;
			for (const std::uint32_t drawable : submodel.drawables)
				markVisible(drawable);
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
