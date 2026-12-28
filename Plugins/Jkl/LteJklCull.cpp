/**
 * @file LteJklCull.cpp
 * @brief Drawable mesh builder and recursive 3D sector-portal culler for `.jkl` levels.
 */
#include <Jkl/LteJklCull.hpp>
#include <algorithm>
#include <cmath>
#include <numeric>

namespace Lotte {
namespace Jkl {
namespace {

/// @brief Default texture size used to normalize `.jkl` texel UVs when no material size is supplied.
constexpr float kDefaultTexSize = 64.0f;

/// @brief Conservative AABB test against an arbitrary list of inward-pointing clip planes.
bool boxIntersectsPlanes(const Elv::Util::Aabb& box,
						 const std::vector<Elv::Util::Plane>& planes) noexcept
{
	if (box.isEmpty())
		return true;
	for (const Elv::Util::Plane& plane : planes) {
		const glm::vec3 positive(
			plane.normal.x >= 0.0f ? box.maximum.x : box.minimum.x,
			plane.normal.y >= 0.0f ? box.maximum.y : box.minimum.y,
			plane.normal.z >= 0.0f ? box.maximum.z : box.minimum.z);
		if (plane.signedDistance(positive) < 0.0f)
			return false;
	}
	return true;
}

/// @brief Squared distance from a point to an AABB (zero when inside).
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

/// @brief True when a `.jkl` surface index references a renderable non-sky polygon.
bool isDrawableSurface(const JklMap& map, std::int32_t surfaceIndex) noexcept
{
	if (surfaceIndex < 0 || static_cast<std::size_t>(surfaceIndex) >= map.surfaces.size())
		return false;
	const JklSurface& surf = map.surfaces[static_cast<std::size_t>(surfaceIndex)];
	return surf.vertices.size() >= 3u && surf.geoMode != 0u && !surf.isSky();
}

/// @brief Representative center point for a sector (uses `center` when `radius > 0`, else box center).
glm::vec3 sectorCenterOf(const JklMap& map, std::int32_t sectorIndex,
						 const Elv::Util::Aabb& fallbackBounds) noexcept
{
	if (sectorIndex >= 0 && static_cast<std::size_t>(sectorIndex) < map.sectors.size()) {
		const JklSector& sec = map.sectors[static_cast<std::size_t>(sectorIndex)];
		if (sec.radius > 0.0f)
			return sec.center;
	}
	if (!fallbackBounds.isEmpty())
		return 0.5f * (fallbackBounds.minimum + fallbackBounds.maximum);
	return glm::vec3(0.0f);
}

} // namespace

bool JklCuller::build(const JklMap& map, std::span<const glm::uvec2> materialSizes)
{
	map_ = nullptr;
	vertices_.clear();
	drawables_.clear();
	triangleIndices_.clear();
	sectors_.clear();
	totalPortals_ = 0u;
	error_.clear();

	if (!map.isValid()) {
		error_ = "the JKL map did not parse";
		return false;
	}
	map_ = &map;
	sectors_.resize(map.sectors.size());
	for (std::size_t i = 0; i < map.sectors.size(); ++i)
		sectors_[i].bounds = map.sectors[i].bounds;

	for (std::size_t surfIdx = 0; surfIdx < map.surfaces.size(); ++surfIdx) {
		const JklSurface& surf = map.surfaces[surfIdx];
		if (surf.sector < 0 || static_cast<std::size_t>(surf.sector) >= sectors_.size())
			continue;
		if (surf.vertices.size() < 3u)
			continue;

		SectorEntry& sector = sectors_[static_cast<std::size_t>(surf.sector)];

		// Register outgoing portal link if this surface carries a valid mirrored adjoin.
		if (surf.adjoin >= 0 && static_cast<std::size_t>(surf.adjoin) < map.adjoins.size()) {
			const JklAdjoin& adj = map.adjoins[static_cast<std::size_t>(surf.adjoin)];
			if (adj.mirror >= 0 && static_cast<std::size_t>(adj.mirror) < map.adjoins.size()) {
				const JklAdjoin& mirrorAdj = map.adjoins[static_cast<std::size_t>(adj.mirror)];
				if (mirrorAdj.sector >= 0 &&
					static_cast<std::size_t>(mirrorAdj.sector) < sectors_.size() &&
					mirrorAdj.sector != surf.sector) {
					Portal portal;
					portal.targetSector = static_cast<std::uint32_t>(mirrorAdj.sector);
					portal.normal = surf.normal;
					portal.vertices.reserve(surf.vertices.size());
					glm::vec3 sum(0.0f);
					for (const JklSurfaceVertex& sv : surf.vertices) {
						const glm::vec3& p = map.vertices[sv.vertex];
						portal.vertices.push_back(p);
						expandBox(portal.bounds, p);
						sum += p;
					}
					portal.center = sum / static_cast<float>(portal.vertices.size());
					sector.portals.push_back(std::move(portal));
					++totalPortals_;
				}
			}
		}

		// Non-rendered surfaces (`geoMode == 0`, open portals) and sky surfaces are skipped.
		if (surf.geoMode == 0u || surf.isSky())
			continue;

		float invW = 1.0f / kDefaultTexSize;
		float invH = 1.0f / kDefaultTexSize;
		if (surf.material >= 0 &&
			static_cast<std::size_t>(surf.material) < materialSizes.size()) {
			const glm::uvec2 sz = materialSizes[static_cast<std::size_t>(surf.material)];
			if (sz.x > 0u)
				invW = 1.0f / static_cast<float>(sz.x);
			if (sz.y > 0u)
				invH = 1.0f / static_cast<float>(sz.y);
		}

		const std::uint32_t baseVertex = static_cast<std::uint32_t>(vertices_.size());
		for (const JklSurfaceVertex& sv : surf.vertices) {
			JklVertex v;
			v.position = map.vertices[sv.vertex];
			v.normal = surf.normal;
			if (sv.texCoord >= 0 &&
				static_cast<std::size_t>(sv.texCoord) < map.texCoords.size()) {
				const glm::vec2& rawUv = map.texCoords[static_cast<std::size_t>(sv.texCoord)];
				v.uv = glm::vec2(rawUv.x * invW, rawUv.y * invH);
			}
			v.intensity = sv.intensity;
			expandBox(sector.bounds, v.position);
			vertices_.push_back(v);
		}

		// Fan triangulation of the convex polygon surface.
		const std::uint32_t firstIndex = static_cast<std::uint32_t>(triangleIndices_.size());
		const std::uint32_t n = static_cast<std::uint32_t>(surf.vertices.size());
		for (std::uint32_t i = 1u; i + 1u < n; ++i) {
			triangleIndices_.push_back(baseVertex);
			triangleIndices_.push_back(baseVertex + i);
			triangleIndices_.push_back(baseVertex + i + 1u);
		}

		Drawable drawable;
		drawable.material = surf.material;
		drawable.firstIndex = firstIndex;
		drawable.indexCount = static_cast<std::uint32_t>(triangleIndices_.size()) - firstIndex;
		drawable.translucent = surf.isTranslucent();
		drawable.water = [&]() {
			if (surf.material >= 0
				&& static_cast<std::size_t>(surf.material) < map.materials.size()) {
				std::string lower = map.materials[static_cast<std::size_t>(surf.material)].name;
				for (char& ch : lower) {
					if (ch >= 'A' && ch <= 'Z')
						ch = static_cast<char>(ch - 'A' + 'a');
				}
				if (lower.find("water") != std::string::npos || lower.rfind("wat", 0) == 0)
					return true;
			}
			return false;
		}();
		drawable.surfaceIndex = static_cast<std::uint32_t>(surfIdx);
		if (surf.adjoin >= 0 && static_cast<std::size_t>(surf.adjoin) < map.adjoins.size()) {
			const JklAdjoin& adj = map.adjoins[static_cast<std::size_t>(surf.adjoin)];
			if (adj.mirror >= 0 && static_cast<std::size_t>(adj.mirror) < map.adjoins.size()) {
				const JklAdjoin& mirrorAdj = map.adjoins[static_cast<std::size_t>(adj.mirror)];
				if (surf.sector >= 0 && static_cast<std::size_t>(surf.sector) < map.sectors.size()
					&& mirrorAdj.sector >= 0
					&& static_cast<std::size_t>(mirrorAdj.sector) < map.sectors.size()) {
					if (map.sectors[static_cast<std::size_t>(surf.sector)].isUnderwater()
						!= map.sectors[static_cast<std::size_t>(mirrorAdj.sector)].isUnderwater()) {
						drawable.water = true;
					}
				}
				if (mirrorAdj.surface >= 0 &&
					mirrorAdj.surface != static_cast<std::int32_t>(surfIdx) &&
					mirrorAdj.sector >= 0 &&
					static_cast<std::size_t>(mirrorAdj.sector) < sectors_.size() &&
					mirrorAdj.sector != surf.sector &&
					isDrawableSurface(map, mirrorAdj.surface)) {
					drawable.hasDrawableMirror = true;
					drawable.mirrorSurfaceIndex = static_cast<std::uint32_t>(mirrorAdj.surface);
					glm::vec3 surfCenter(0.0f);
					for (const JklSurfaceVertex& sv : surf.vertices)
						surfCenter += map.vertices[sv.vertex];
					surfCenter /= static_cast<float>(surf.vertices.size());
					drawable.cullPlanePoint = surfCenter;
					glm::vec3 n = surf.normal;
					const float nLen = glm::length(n);
					n = nLen > 1e-6f ? (n / nLen) : glm::vec3(0.0f, 0.0f, 1.0f);
					// Orient the culling plane normal strictly into `surf.sector` so the
					// side-of-plane test keeps only the viewer-facing half of coplanar
					// mirrored adjoins (such as water surfaces) regardless of winding.
					const glm::vec3 myCenter =
						sectorCenterOf(map, surf.sector, sectors_[static_cast<std::size_t>(surf.sector)].bounds);
					const glm::vec3 otherCenter =
						sectorCenterOf(map, mirrorAdj.sector,
									   sectors_[static_cast<std::size_t>(mirrorAdj.sector)].bounds);
					const glm::vec3 intoMySector = myCenter - otherCenter;
					if (glm::dot(intoMySector, intoMySector) > 1e-8f) {
						if (glm::dot(n, intoMySector) < 0.0f)
							n = -n;
					} else {
						const glm::vec3 fallback = myCenter - surfCenter;
						if (glm::dot(fallback, fallback) > 1e-8f && glm::dot(n, fallback) < 0.0f)
							n = -n;
					}
					drawable.cullPlaneNormal = n;
				}
			}
		}
		const std::uint32_t drawableIndex = static_cast<std::uint32_t>(drawables_.size());
		drawables_.push_back(drawable);
		sector.drawables.push_back(drawableIndex);
	}

	if (drawables_.empty()) {
		error_ = "the JKL map has no drawable surfaces";
		map_ = nullptr;
		return false;
	}

	// Assign a stable rank placing all opaque drawables before translucent drawables, and
	// grouping by material within each queue so batches stay contiguous.
	std::vector<std::uint32_t> order(drawables_.size());
	std::iota(order.begin(), order.end(), 0u);
	std::stable_sort(order.begin(), order.end(), [this](std::uint32_t a, std::uint32_t b) {
		if (drawables_[a].water != drawables_[b].water)
			return !drawables_[a].water;
		if (drawables_[a].translucent != drawables_[b].translucent)
			return !drawables_[a].translucent;
		return drawables_[a].material < drawables_[b].material;
	});
	for (std::uint32_t rank = 0; rank < order.size(); ++rank)
		drawables_[order[rank]].rank = rank;

	return true;
}

std::int32_t JklCuller::sectorAt(const glm::vec3& point) const noexcept
{
	if (!map_ || sectors_.empty())
		return -1;

	// Prefer a sector whose bounding box contains `point` and has the smallest volume (tightest
	// fit when adjacent sectors share a face or overlap slightly in their AABBs).
	std::int32_t best = -1;
	float bestVolume = 0.0f;
	for (std::size_t i = 0; i < sectors_.size(); ++i) {
		const Elv::Util::Aabb& box = sectors_[i].bounds;
		if (box.isEmpty())
			continue;
		if (point.x < box.minimum.x || point.x > box.maximum.x ||
			point.y < box.minimum.y || point.y > box.maximum.y ||
			point.z < box.minimum.z || point.z > box.maximum.z)
			continue;
		const glm::vec3 extent = box.maximum - box.minimum;
		const float volume = extent.x * extent.y * extent.z;
		if (best < 0 || volume < bestVolume) {
			best = static_cast<std::int32_t>(i);
			bestVolume = volume;
		}
	}
	return best;
}

void JklCuller::traverseSector(std::uint32_t sectorIndex, const glm::vec3& eye,
							   const std::vector<Elv::Util::Plane>& clipPlanes, std::uint32_t depth,
							   JklDrawList& out) const
{
	if (sectorIndex >= sectors_.size() || onStack_[sectorIndex] != 0u)
		return;
	const SectorEntry& sector = sectors_[sectorIndex];

	if (seenSector_[sectorIndex] != frame_) {
		seenSector_[sectorIndex] = frame_;
		++out.visibleSectors;
		for (const std::uint32_t d : sector.drawables) {
			if (seenDrawable_[d] != frame_) {
				seenDrawable_[d] = frame_;
				visible_.push_back(d);
			}
		}
	}

	if (depth >= maxPortalDepth_)
		return;

	onStack_[sectorIndex] = 1u;
	for (const Portal& portal : sector.portals) {
		if (onStack_[portal.targetSector] != 0u)
			continue;
		if (!clipPlanes.empty() && !boxIntersectsPlanes(portal.bounds, clipPlanes))
			continue;

		++out.traversedPortals;

		// Build a tightened clip-plane set through this portal's 3D polygon edges. When the eye
		// is very close to the portal box (straddling a doorway), keep the parent clip planes
		// unchanged so adjacent rooms never clip away.
		constexpr float kPortalNearEpsSq = 0.04f;
		if (clipPlanes.empty() || squaredDistanceToBox(eye, portal.bounds) <= kPortalNearEpsSq) {
			traverseSector(portal.targetSector, eye, clipPlanes, depth + 1u, out);
			continue;
		}

		std::vector<Elv::Util::Plane> childPlanes = clipPlanes;
		const std::size_t n = portal.vertices.size();
		childPlanes.reserve(clipPlanes.size() + n);
		const glm::vec3 toCenter = portal.center - eye;
		for (std::size_t i = 0; i < n; ++i) {
			const glm::vec3& a = portal.vertices[i];
			const glm::vec3& b = portal.vertices[(i + 1u) % n];
			glm::vec3 normal = glm::cross(a - eye, b - eye);
			const float len = glm::length(normal);
			if (len <= 1e-6f)
				continue;
			normal /= len;
			if (glm::dot(normal, toCenter) < 0.0f)
				normal = -normal;
			childPlanes.push_back(Elv::Util::Plane { normal, -glm::dot(normal, eye) });
		}
		traverseSector(portal.targetSector, eye, childPlanes, depth + 1u, out);
	}
	onStack_[sectorIndex] = 0u;
}

void JklCuller::cull(const Elv::Util::Frustum& frustum, const glm::vec3& eye,
					 JklDrawList& out) const
{
	out.clear();
	if (!map_ || drawables_.empty())
		return;

	if (seenDrawable_.size() != drawables_.size())
		seenDrawable_.assign(drawables_.size(), 0u);
	if (seenSector_.size() != sectors_.size())
		seenSector_.assign(sectors_.size(), 0u);
	if (onStack_.size() != sectors_.size())
		onStack_.assign(sectors_.size(), 0u);
	if (++frame_ == 0u) {
		std::fill(seenDrawable_.begin(), seenDrawable_.end(), 0u);
		std::fill(seenSector_.begin(), seenSector_.end(), 0u);
		frame_ = 1u;
	}
	visible_.clear();

	std::vector<Elv::Util::Plane> initialPlanes;
	if (frustum.isValid()) {
		initialPlanes.assign(frustum.planes.begin(), frustum.planes.end());
	}

	const std::int32_t startSector = portalCullingEnabled_ ? sectorAt(eye) : -1;
	if (startSector >= 0) {
		traverseSector(static_cast<std::uint32_t>(startSector), eye, initialPlanes, 0u, out);
	} else {
		// Outside every sector (or portal culling disabled): frustum-cull all sectors directly.
		for (std::size_t i = 0; i < sectors_.size(); ++i) {
			const SectorEntry& sector = sectors_[i];
			if (!initialPlanes.empty() && !boxIntersectsPlanes(sector.bounds, initialPlanes))
				continue;
			++out.visibleSectors;
			for (const std::uint32_t d : sector.drawables) {
				if (seenDrawable_[d] != frame_) {
					seenDrawable_[d] = frame_;
					visible_.push_back(d);
				}
			}
		}
	}

	std::sort(visible_.begin(), visible_.end(), [this](std::uint32_t a, std::uint32_t b) {
		return drawables_[a].rank < drawables_[b].rank;
	});
	const bool cullMirroredAdjoins = frustum.isValid() || portalCullingEnabled_;
	for (const std::uint32_t idx : visible_) {
		const Drawable& d = drawables_[idx];
		if (d.indexCount == 0u)
			continue;
		if (cullMirroredAdjoins && d.hasDrawableMirror) {
			const float side = glm::dot(d.cullPlaneNormal, eye - d.cullPlanePoint);
			if (side < -1e-5f || (std::abs(side) <= 1e-5f && d.surfaceIndex > d.mirrorSurfaceIndex))
				continue;
		}
		if (!out.batches.empty() && out.batches.back().material == d.material &&
			out.batches.back().translucent == d.translucent &&
			out.batches.back().water == d.water) {
			out.batches.back().indexCount += d.indexCount;
		} else {
			out.batches.push_back(JklBatch { d.material,
											 static_cast<std::uint32_t>(out.indices.size()),
											 d.indexCount,
											 d.translucent,
											 d.water });
		}
		out.indices.insert(out.indices.end(), triangleIndices_.begin() + d.firstIndex,
						   triangleIndices_.begin() + d.firstIndex + d.indexCount);
		++out.visibleSurfaces;
	}
}

} // namespace Jkl
} // namespace Lotte
