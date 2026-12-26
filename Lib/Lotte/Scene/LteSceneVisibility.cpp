#include <Lotte/Scene/LteSceneVisibility.hpp>
#include <algorithm>
#include <cmath>
#include <limits>

namespace Lotte {
namespace Scene {
namespace {

bool isValidPlane(const Elv::Util::Plane& plane) noexcept
{
	return glm::dot(plane.normal, plane.normal) > 1e-8f;
}

glm::vec3 computeNewellNormal(std::span<const glm::vec3> polygon) noexcept
{
	glm::vec3 normal(0.0f);
	const std::size_t n = polygon.size();
	for (std::size_t i = 0u; i < n; ++i) {
		const glm::vec3& a = polygon[i];
		const glm::vec3& b = polygon[(i + 1u) % n];
		normal.x += (a.y - b.y) * (a.z + b.z);
		normal.y += (a.z - b.z) * (a.x + b.x);
		normal.z += (a.x - b.x) * (a.y + b.y);
	}
	const float len = glm::length(normal);
	return len > 1e-8f ? normal / len : glm::vec3(0.0f);
}

glm::vec3 computeCentroid(std::span<const glm::vec3> polygon) noexcept
{
	if (polygon.empty())
		return glm::vec3(0.0f);
	glm::vec3 sum(0.0f);
	for (const glm::vec3& p : polygon)
		sum += p;
	return sum / static_cast<float>(polygon.size());
}

Elv::Util::Aabb computeBounds(std::span<const glm::vec3> polygon) noexcept
{
	Elv::Util::Aabb box;
	for (const glm::vec3& p : polygon)
		box.expandToInclude(p);
	return box;
}

bool boxIntersectsPlanes(const Elv::Util::Aabb& box,
		const std::vector<Elv::Util::Plane>& planes) noexcept
{
	if (box.isEmpty())
		return true;
	for (const Elv::Util::Plane& plane : planes) {
		if (!isValidPlane(plane))
			continue;
		const glm::vec3 positive(
			plane.normal.x >= 0.0f ? box.maximum.x : box.minimum.x,
			plane.normal.y >= 0.0f ? box.maximum.y : box.minimum.y,
			plane.normal.z >= 0.0f ? box.maximum.z : box.minimum.z);
		if (plane.signedDistance(positive) < -1e-4f)
			return false;
	}
	return true;
}

std::vector<glm::vec3> clipPolygonAgainstPlanes(std::span<const glm::vec3> input,
		const std::vector<Elv::Util::Plane>& planes)
{
	std::vector<glm::vec3> poly(input.begin(), input.end());
	std::vector<glm::vec3> next;
	next.reserve(poly.size() + 4u);
	for (const Elv::Util::Plane& plane : planes) {
		if (!isValidPlane(plane) || poly.size() < 3u)
			break;
		next.clear();
		const std::size_t n = poly.size();
		for (std::size_t i = 0u; i < n; ++i) {
			const glm::vec3& current = poly[i];
			const glm::vec3& subsequent = poly[(i + 1u) % n];
			const float d0 = plane.signedDistance(current);
			const float d1 = plane.signedDistance(subsequent);
			const bool in0 = d0 >= -1e-5f;
			const bool in1 = d1 >= -1e-5f;
			if (in0)
				next.push_back(current);
			if (in0 != in1) {
				const float denom = d0 - d1;
				const float t = std::abs(denom) > 1e-12f ? std::clamp(d0 / denom, 0.0f, 1.0f) : 0.0f;
				next.push_back(current + (subsequent - current) * t);
			}
		}
		poly.swap(next);
	}
	return poly;
}

bool makeEdgePlane(const glm::vec3& eye, const glm::vec3& a, const glm::vec3& b,
		const glm::vec3& interiorPoint, Elv::Util::Plane& outPlane) noexcept
{
	glm::vec3 normal = glm::cross(a - eye, b - eye);
	const float len = glm::length(normal);
	if (len <= 1e-7f)
		return false;
	normal /= len;
	if (glm::dot(normal, interiorPoint - eye) < 0.0f)
		normal = -normal;
	outPlane.normal = normal;
	outPlane.offset = -glm::dot(normal, eye);
	return true;
}

float boxVolume(const Elv::Util::Aabb& box) noexcept
{
	if (box.isEmpty())
		return std::numeric_limits<float>::infinity();
	const glm::vec3 extent = glm::max(box.maximum - box.minimum, glm::vec3(0.0f));
	return extent.x * extent.y * extent.z;
}

} // namespace

AntiPortal AntiPortal::fromQuad(const glm::vec3& centre, const glm::vec3& rightAxis,
		const glm::vec3& upAxis, glm::vec2 halfExtent, bool doubleSided, std::string name)
{
	AntiPortal portal;
	portal.name = std::move(name);
	portal.doubleSided = doubleSided;
	const float rLen = glm::length(rightAxis);
	const float uLen = glm::length(upAxis);
	if (rLen <= 1e-6f || uLen <= 1e-6f || halfExtent.x <= 0.0f || halfExtent.y <= 0.0f)
		return portal;
	const glm::vec3 r = (rightAxis / rLen) * halfExtent.x;
	const glm::vec3 u = (upAxis / uLen) * halfExtent.y;
	portal.vertices = {
		centre - r - u,
		centre + r - u,
		centre + r + u,
		centre - r + u,
	};
	return portal;
}

Elv::Util::Aabb AntiPortal::bounds() const noexcept
{
	return computeBounds(vertices);
}

bool AntiPortalVolume::occludes(const Elv::Util::Aabb& box) const noexcept
{
	if (box.isEmpty() || !isValid())
		return false;
	for (const Elv::Util::Plane& plane : planes) {
		const glm::vec3 negative(
			plane.normal.x >= 0.0f ? box.minimum.x : box.maximum.x,
			plane.normal.y >= 0.0f ? box.minimum.y : box.maximum.y,
			plane.normal.z >= 0.0f ? box.minimum.z : box.maximum.z);
		if (plane.signedDistance(negative) < 0.0f)
			return false;
	}
	return true;
}

std::size_t AntiPortalSet::add(AntiPortal portal)
{
	const std::size_t index = portals_.size();
	portals_.push_back(std::move(portal));
	return index;
}

void AntiPortalSet::clear() noexcept
{
	portals_.clear();
	volumes_.clear();
}

void AntiPortalSet::setEnabled(std::size_t index, bool enabled) noexcept
{
	if (index < portals_.size())
		portals_[index].enabled = enabled;
}

void AntiPortalSet::prepare(const glm::vec3& eye)
{
	volumes_.clear();
	for (const AntiPortal& portal : portals_) {
		if (!portal.enabled || portal.vertices.size() < 3u)
			continue;
		glm::vec3 normal = computeNewellNormal(portal.vertices);
		if (glm::dot(normal, normal) <= 1e-8f)
			continue;
		const glm::vec3 centroid = computeCentroid(portal.vertices);
		const float eyeDist = glm::dot(normal, eye - centroid);
		if (std::abs(eyeDist) <= 1e-5f)
			continue;
		if (eyeDist < 0.0f) {
			if (!portal.doubleSided)
				continue;
			normal = -normal;
		}
		AntiPortalVolume volume;
		volume.planes.reserve(portal.vertices.size() + 1u);
		// Near cap plane faces away from the eye into the occluded shadow region.
		const glm::vec3 capNormal = -normal;
		volume.planes.push_back(Elv::Util::Plane { capNormal, -glm::dot(capNormal, centroid) });
		const std::size_t n = portal.vertices.size();
		for (std::size_t i = 0u; i < n; ++i) {
			Elv::Util::Plane edge;
			if (makeEdgePlane(eye, portal.vertices[i], portal.vertices[(i + 1u) % n],
					centroid, edge)) {
				volume.planes.push_back(edge);
			}
		}
		if (volume.isValid())
			volumes_.push_back(std::move(volume));
	}
}

bool AntiPortalSet::isOccluded(const Elv::Util::Aabb& box) const noexcept
{
	if (box.isEmpty())
		return false;
	for (const AntiPortalVolume& volume : volumes_) {
		if (volume.occludes(box))
			return true;
	}
	return false;
}

AntiPortalGate::AntiPortalGate(const AntiPortalSet* set) noexcept
	: set_(set)
{
}

bool AntiPortalGate::isReady() const noexcept
{
	return set_ != nullptr && set_->activeVolumeCount() > 0u;
}

Gfx::OcclusionVerdict AntiPortalGate::test(const Elv::Util::Aabb& bounds) const
{
	if (!isReady())
		return Gfx::OcclusionVerdict::Unknown;
	return set_->isOccluded(bounds) ? Gfx::OcclusionVerdict::Occluded
		: Gfx::OcclusionVerdict::Visible;
}

bool SectorVisibilityResult::isSectorVisible(SectorId sector) const noexcept
{
	return sector < sectorVisible.size() && sectorVisible[sector] != 0u;
}

bool SectorVisibilityResult::boxVisibleInSector(SectorId sector,
		const Elv::Util::Aabb& box) const noexcept
{
	if (!isSectorVisible(sector))
		return false;
	if (box.isEmpty() || sector >= sectorVolumes.size() || sectorVolumes[sector].empty())
		return true;
	for (const SectorClipVolume& volume : sectorVolumes[sector]) {
		if (boxIntersectsPlanes(box, volume.planes))
			return true;
	}
	return false;
}

bool SectorVisibilityResult::isNodeVisible(SceneNodeId node,
		const Elv::Util::Aabb& bounds) const noexcept
{
	const auto it = nodeAssignments.find(node);
	if (it == nodeAssignments.end() || it->second.empty())
		return true;
	for (SectorId sec : it->second) {
		if (boxVisibleInSector(sec, bounds))
			return true;
	}
	return false;
}

SectorId SectorPortalGraph::addSector(const Elv::Util::Aabb& bounds, std::string name)
{
	const SectorId id = static_cast<SectorId>(sectors_.size());
	Sector sec;
	sec.name = std::move(name);
	sec.bounds = bounds;
	sectors_.push_back(std::move(sec));
	return id;
}

bool SectorPortalGraph::addPortal(SectorId fromSector, SectorPortal portal)
{
	if (fromSector >= sectors_.size() || portal.targetSector >= sectors_.size()
			|| portal.targetSector == fromSector || portal.vertices.size() < 3u)
		return false;
	portal.bounds = computeBounds(portal.vertices);
	portal.centre = computeCentroid(portal.vertices);
	if (glm::dot(portal.normal, portal.normal) <= 1e-8f)
		portal.normal = computeNewellNormal(portal.vertices);
	else
		portal.normal = glm::normalize(portal.normal);
	sectors_[fromSector].portals.push_back(std::move(portal));
	return true;
}

bool SectorPortalGraph::addBidirectionalPortal(SectorId sectorA, SectorId sectorB,
		std::span<const glm::vec3> polygon, bool open)
{
	if (sectorA >= sectors_.size() || sectorB >= sectors_.size() || sectorA == sectorB
			|| polygon.size() < 3u)
		return false;
	SectorPortal ab;
	ab.targetSector = sectorB;
	ab.vertices.assign(polygon.begin(), polygon.end());
	ab.open = open;
	ab.doubleSided = true;
	SectorPortal ba;
	ba.targetSector = sectorA;
	ba.vertices.assign(polygon.rbegin(), polygon.rend());
	ba.open = open;
	ba.doubleSided = true;
	return addPortal(sectorA, std::move(ab)) && addPortal(sectorB, std::move(ba));
}

void SectorPortalGraph::setPortalOpen(SectorId sector, std::size_t portalIndex, bool open) noexcept
{
	if (sector < sectors_.size() && portalIndex < sectors_[sector].portals.size())
		sectors_[sector].portals[portalIndex].open = open;
}

void SectorPortalGraph::assignNode(SectorId sector, SceneNodeId node)
{
	if (sector >= sectors_.size() || node == InvalidSceneNodeId)
		return;
	auto& secNodes = sectors_[sector].nodes;
	if (std::find(secNodes.begin(), secNodes.end(), node) == secNodes.end())
		secNodes.push_back(node);
	auto& list = nodeAssignments_[node];
	if (std::find(list.begin(), list.end(), sector) == list.end())
		list.push_back(sector);
}

void SectorPortalGraph::removeNode(SceneNodeId node)
{
	const auto it = nodeAssignments_.find(node);
	if (it == nodeAssignments_.end())
		return;
	for (SectorId sec : it->second) {
		if (sec >= sectors_.size())
			continue;
		auto& nodes = sectors_[sec].nodes;
		nodes.erase(std::remove(nodes.begin(), nodes.end(), node), nodes.end());
	}
	nodeAssignments_.erase(it);
}

void SectorPortalGraph::clearNodes() noexcept
{
	for (Sector& sec : sectors_)
		sec.nodes.clear();
	nodeAssignments_.clear();
}

void SectorPortalGraph::clear() noexcept
{
	sectors_.clear();
	nodeAssignments_.clear();
}

const Sector* SectorPortalGraph::sector(SectorId id) const noexcept
{
	return id < sectors_.size() ? &sectors_[id] : nullptr;
}

SectorId SectorPortalGraph::sectorAt(const glm::vec3& point) const noexcept
{
	SectorId best = InvalidSectorId;
	float bestVol = std::numeric_limits<float>::infinity();
	for (SectorId id = 0u; id < sectors_.size(); ++id) {
		const Elv::Util::Aabb& box = sectors_[id].bounds;
		if (box.isEmpty())
			continue;
		if (point.x >= box.minimum.x && point.x <= box.maximum.x
				&& point.y >= box.minimum.y && point.y <= box.maximum.y
				&& point.z >= box.minimum.z && point.z <= box.maximum.z) {
			const float vol = boxVolume(box);
			if (vol < bestVol) {
				bestVol = vol;
				best = id;
			}
		}
	}
	return best;
}

SectorVisibilityResult SectorPortalGraph::cull(const Elv::Util::Frustum& frustum,
		const glm::vec3& eye, std::uint32_t maxDepth, const AntiPortalSet* antiPortals) const
{
	SectorVisibilityResult result;
	result.sectorVisible.assign(sectors_.size(), 0u);
	result.sectorVolumes.resize(sectors_.size());
	result.nodeAssignments = nodeAssignments_;
	if (sectors_.empty())
		return result;

	std::vector<Elv::Util::Plane> basePlanes;
	basePlanes.reserve(Elv::Util::Frustum::SideCount);
	for (const Elv::Util::Plane& plane : frustum.planes) {
		if (isValidPlane(plane))
			basePlanes.push_back(plane);
	}
	const bool hasNear = isValidPlane(frustum.planes[Elv::Util::Frustum::Near]);
	const bool hasFar = isValidPlane(frustum.planes[Elv::Util::Frustum::Far]);

	result.eyeSector = sectorAt(eye);
	if (result.eyeSector == InvalidSectorId) {
		for (SectorId id = 0u; id < sectors_.size(); ++id) {
			if (!boxIntersectsPlanes(sectors_[id].bounds, basePlanes))
				continue;
			if (antiPortals != nullptr && antiPortals->isOccluded(sectors_[id].bounds))
				continue;
			result.sectorVisible[id] = 1u;
			result.visibleSectors.push_back(id);
			result.sectorVolumes[id].push_back(SectorClipVolume { basePlanes });
		}
		return result;
	}

	std::vector<std::uint8_t> inStack(sectors_.size(), 0u);
	const auto traverse = [&](SectorId current, const std::vector<Elv::Util::Plane>& activePlanes,
			std::uint32_t depth, auto&& recurse) -> void {
		if (result.sectorVisible[current] == 0u) {
			result.sectorVisible[current] = 1u;
			result.visibleSectors.push_back(current);
		}
		result.sectorVolumes[current].push_back(SectorClipVolume { activePlanes });
		if (depth >= maxDepth)
			return;

		for (const SectorPortal& portal : sectors_[current].portals) {
			if (!portal.open || portal.targetSector >= sectors_.size()
					|| inStack[portal.targetSector] != 0u || portal.vertices.size() < 3u)
				continue;
			if (!portal.doubleSided && glm::dot(portal.normal, eye - portal.centre) < -1e-4f)
				continue;
			if (!boxIntersectsPlanes(portal.bounds, activePlanes))
				continue;
			if (antiPortals != nullptr && antiPortals->isOccluded(portal.bounds))
				continue;
			const std::vector<glm::vec3> clipped =
				clipPolygonAgainstPlanes(portal.vertices, activePlanes);
			if (clipped.size() < 3u)
				continue;
			const glm::vec3 centroid = computeCentroid(clipped);
			std::vector<Elv::Util::Plane> childPlanes;
			childPlanes.reserve(clipped.size() + 2u);
			if (hasNear)
				childPlanes.push_back(frustum.planes[Elv::Util::Frustum::Near]);
			if (hasFar)
				childPlanes.push_back(frustum.planes[Elv::Util::Frustum::Far]);
			const std::size_t n = clipped.size();
			for (std::size_t i = 0u; i < n; ++i) {
				Elv::Util::Plane edge;
				if (makeEdgePlane(eye, clipped[i], clipped[(i + 1u) % n], centroid, edge))
					childPlanes.push_back(edge);
			}
			++result.traversedPortals;
			inStack[portal.targetSector] = 1u;
			recurse(portal.targetSector, childPlanes, depth + 1u, recurse);
			inStack[portal.targetSector] = 0u;
		}
	};

	inStack[result.eyeSector] = 1u;
	traverse(result.eyeSector, basePlanes, 0u, traverse);
	inStack[result.eyeSector] = 0u;
	return result;
}

} // namespace Scene
} // namespace Lotte
