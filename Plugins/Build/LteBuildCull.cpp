/**
 * @file LteBuildCull.cpp
 * @brief 2.5D Build Engine geometry builder (walls, sloped concave/holed floors & ceilings) and
 *        recursive portal-frustum culler.
 */
#include <Build/LteBuildCull.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>

namespace Lotte {
namespace Build {
namespace {

struct Point2D {
	float x = 0.0f;
	float y = 0.0f;
};

float cross2D(Point2D a, Point2D b, Point2D c) noexcept
{
	return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
}

float signedArea2(const std::vector<Point2D>& loop) noexcept
{
	double sum = 0.0;
	const std::size_t n = loop.size();
	for (std::size_t i = 0; i < n; ++i) {
		const Point2D& a = loop[i];
		const Point2D& b = loop[(i + 1u) % n];
		sum += double(a.x) * double(b.y) - double(b.x) * double(a.y);
	}
	return static_cast<float>(sum);
}

bool pointInTriangle2D(Point2D p, Point2D a, Point2D b, Point2D c) noexcept
{
	const float c1 = cross2D(a, b, p);
	const float c2 = cross2D(b, c, p);
	const float c3 = cross2D(c, a, p);
	return (c1 >= -1e-3f && c2 >= -1e-3f && c3 >= -1e-3f) ||
		   (c1 <= 1e-3f && c2 <= 1e-3f && c3 <= 1e-3f);
}

/// @brief Bridges inner hole loops into @p outer (oriented with `signedArea2 > 0`) and ear-clips
///        the resulting simple polygon into triangles (returning vertex triplets in `outVerts`).
void triangulateLoops(std::vector<Point2D> outer, std::vector<std::vector<Point2D>> holes,
					  std::vector<Point2D>& outVerts)
{
	if (outer.size() < 3u)
		return;
	if (signedArea2(outer) < 0.0f)
		std::reverse(outer.begin(), outer.end());

	// Sort holes by rightmost vertex (descending) so bridging never crosses an unbridged hole.
	std::sort(holes.begin(), holes.end(), [](const std::vector<Point2D>& a,
											 const std::vector<Point2D>& b) {
		auto maxX = [](const std::vector<Point2D>& poly) {
			float m = poly[0].x;
			for (const Point2D& p : poly)
				m = std::max(m, p.x);
			return m;
		};
		return maxX(a) > maxX(b);
	});

	for (std::vector<Point2D>& hole : holes) {
		if (hole.size() < 3u)
			continue;
		if (signedArea2(hole) > 0.0f)
			std::reverse(hole.begin(), hole.end());

		std::size_t holeIdx = 0;
		for (std::size_t i = 1u; i < hole.size(); ++i) {
			if (hole[i].x > hole[holeIdx].x)
				holeIdx = i;
		}
		const Point2D h = hole[holeIdx];

		// Pick the closest outer vertex to the right of `h` (fallback: closest outer vertex).
		std::size_t bridgeIdx = 0;
		float bestDistSq = -1.0f;
		bool foundRight = false;
		for (std::size_t i = 0; i < outer.size(); ++i) {
			const float dx = outer[i].x - h.x;
			const float dy = outer[i].y - h.y;
			const float d2 = dx * dx + dy * dy;
			const bool isRight = dx >= -1e-3f;
			if (isRight && (!foundRight || d2 < bestDistSq)) {
				foundRight = true;
				bestDistSq = d2;
				bridgeIdx = i;
			} else if (!foundRight && (bestDistSq < 0.0f || d2 < bestDistSq)) {
				bestDistSq = d2;
				bridgeIdx = i;
			}
		}

		std::vector<Point2D> merged;
		merged.reserve(outer.size() + hole.size() + 2u);
		for (std::size_t i = 0; i <= bridgeIdx; ++i)
			merged.push_back(outer[i]);
		for (std::size_t k = 0; k < hole.size(); ++k)
			merged.push_back(hole[(holeIdx + k) % hole.size()]);
		merged.push_back(hole[holeIdx]);
		for (std::size_t i = bridgeIdx; i < outer.size(); ++i)
			merged.push_back(outer[i]);
		outer = std::move(merged);
	}

	// Ear-clipping loop (outer is oriented with `signedArea2 > 0`, so convex ears have `cross2D > 0`).
	std::vector<Point2D> poly = std::move(outer);
	std::size_t guard = poly.size() * poly.size() + 16u;
	while (poly.size() > 3u && guard-- > 0u) {
		const std::size_t n = poly.size();
		bool clipped = false;
		for (std::size_t i = 0; i < n; ++i) {
			const Point2D& prev = poly[(i + n - 1u) % n];
			const Point2D& curr = poly[i];
			const Point2D& next = poly[(i + 1u) % n];
			if (cross2D(prev, curr, next) <= 1e-4f)
				continue;
			bool containsOther = false;
			for (std::size_t j = 0; j < n; ++j) {
				if (j == i || j == (i + n - 1u) % n || j == (i + 1u) % n)
					continue;
				const Point2D& p = poly[j];
				// Ignore identical bridge vertices.
				if ((std::fabs(p.x - prev.x) < 1e-3f && std::fabs(p.y - prev.y) < 1e-3f) ||
					(std::fabs(p.x - curr.x) < 1e-3f && std::fabs(p.y - curr.y) < 1e-3f) ||
					(std::fabs(p.x - next.x) < 1e-3f && std::fabs(p.y - next.y) < 1e-3f))
					continue;
				if (pointInTriangle2D(p, prev, curr, next)) {
					containsOther = true;
					break;
				}
			}
			if (containsOther)
				continue;
			outVerts.push_back(prev);
			outVerts.push_back(curr);
			outVerts.push_back(next);
			poly.erase(poly.begin() + static_cast<std::ptrdiff_t>(i));
			clipped = true;
			break;
		}
		if (!clipped) {
			// Fallback for nearly collinear / degenerate polygons: clip the sharpest convex corner.
			std::size_t best = 0;
			float bestCross = -1e30f;
			for (std::size_t i = 0; i < n; ++i) {
				const float c = cross2D(poly[(i + n - 1u) % n], poly[i], poly[(i + 1u) % n]);
				if (c > bestCross) {
					bestCross = c;
					best = i;
				}
			}
			const Point2D& prev = poly[(best + n - 1u) % n];
			const Point2D& curr = poly[best];
			const Point2D& next = poly[(best + 1u) % n];
			if (std::fabs(bestCross) > 1e-4f) {
				outVerts.push_back(prev);
				outVerts.push_back(curr);
				outVerts.push_back(next);
			}
			poly.erase(poly.begin() + static_cast<std::ptrdiff_t>(best));
		}
	}
	if (poly.size() == 3u && std::fabs(cross2D(poly[0], poly[1], poly[2])) > 1e-4f) {
		outVerts.push_back(poly[0]);
		outVerts.push_back(poly[1]);
		outVerts.push_back(poly[2]);
	}
}

/// @brief 2D point-in-sector ray-cast using Build wall segments `[wallPtr, wallPtr + wallNum)`.
bool pointInSector2D(const BuildMap& map, const BuildSector& sec, float px, float py) noexcept
{
	bool inside = false;
	const std::size_t first = static_cast<std::size_t>(sec.wallPtr);
	const std::size_t last = first + static_cast<std::size_t>(sec.wallNum);
	for (std::size_t i = first; i < last; ++i) {
		const BuildWall& w0 = map.walls[i];
		const BuildWall& w1 = map.walls[static_cast<std::size_t>(w0.point2)];
		const float x0 = static_cast<float>(w0.x);
		const float y0 = static_cast<float>(w0.y);
		const float x1 = static_cast<float>(w1.x);
		const float y1 = static_cast<float>(w1.y);
		if (((y0 > py) != (y1 > py)) &&
			(px < (x1 - x0) * (py - y0) / (y1 - y0) + x0)) {
			inside = !inside;
		}
	}
	return inside;
}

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

float squaredDistanceToBox(const glm::vec3& point, const Elv::Util::Aabb& box) noexcept
{
	if (box.isEmpty())
		return 0.0f;
	const glm::vec3 clamped = glm::clamp(point, box.minimum, box.maximum);
	const glm::vec3 delta = point - clamped;
	return glm::dot(delta, delta);
}

void expandBox(Elv::Util::Aabb& box, const glm::vec3& point) noexcept
{
	box.minimum = glm::min(box.minimum, point);
	box.maximum = glm::max(box.maximum, point);
}

glm::vec2 tileDims(const BuildArtBank* art, std::int16_t picnum) noexcept
{
	if (art != nullptr && picnum >= 0) {
		if (const BuildTile* t = art->find(static_cast<std::uint32_t>(picnum)))
			return glm::vec2(static_cast<float>(t->width), static_cast<float>(t->height));
	}
	return glm::vec2(64.0f, 64.0f);
}

} // namespace

bool BuildCuller::build(const BuildMap& map, const BuildArtBank* art)
{
	map_ = nullptr;
	vertices_.clear();
	drawables_.clear();
	triangleIndices_.clear();
	sectors_.clear();
	totalPortals_ = 0u;
	error_.clear();

	if (!map.isValid()) {
		error_ = "the Build map did not parse";
		return false;
	}
	map_ = &map;
	sectors_.resize(map.sectors.size());

	const auto pushDrawable = [&](std::size_t sectorIndex, std::int16_t picnum,
								  std::uint32_t firstIndex, bool water = false) {
		if (triangleIndices_.size() - firstIndex < 3u) {
			triangleIndices_.resize(firstIndex);
			return;
		}
		Drawable d;
		d.picnum = picnum >= 0 ? static_cast<std::uint32_t>(picnum) : 0u;
		d.firstIndex = firstIndex;
		d.indexCount = static_cast<std::uint32_t>(triangleIndices_.size()) - firstIndex;
		d.water = water;
		const std::uint32_t idx = static_cast<std::uint32_t>(drawables_.size());
		drawables_.push_back(d);
		sectors_[sectorIndex].drawables.push_back(idx);
	};

	const auto emitWallQuad = [&](std::size_t sectorIndex, const BuildWall& w0, const BuildWall& w1,
								  float topZ0, float topZ1, float botZ0, float botZ1,
								  std::int16_t picnum) {
		// In Build, Z increases downward (`botZ > topZ`). Skip degenerate zero-height quads.
		if (botZ0 <= topZ0 + 1.0f && botZ1 <= topZ1 + 1.0f)
			return;
		const glm::vec3 p00 = buildToEngine(float(w0.x), float(w0.y), topZ0);
		const glm::vec3 p10 = buildToEngine(float(w1.x), float(w1.y), topZ1);
		const glm::vec3 p11 = buildToEngine(float(w1.x), float(w1.y), botZ1);
		const glm::vec3 p01 = buildToEngine(float(w0.x), float(w0.y), botZ0);

		glm::vec3 normal = glm::cross(p10 - p00, p01 - p00);
		const float nLen = glm::length(normal);
		normal = nLen > 1e-6f ? (normal / nLen) : glm::vec3(0.0f, 0.0f, 1.0f);

		const glm::vec2 dims = tileDims(art, picnum);
		const float uScale = (w0.xRepeat > 0 ? float(w0.xRepeat) * 8.0f : 64.0f) / dims.x;
		const float uOff = float(w0.xPanning) / dims.x;
		const float vFactor = (w0.yRepeat > 0 ? float(w0.yRepeat) : 8.0f) / (dims.y * 2048.0f);
		const float vOff = float(w0.yPanning) / 256.0f;

		const std::uint32_t base = static_cast<std::uint32_t>(vertices_.size());
		vertices_.push_back(BuildVertex { p00, normal, glm::vec2(uOff, topZ0 * vFactor + vOff) });
		vertices_.push_back(BuildVertex { p10, normal, glm::vec2(uOff + uScale, topZ1 * vFactor + vOff) });
		vertices_.push_back(BuildVertex { p11, normal, glm::vec2(uOff + uScale, botZ1 * vFactor + vOff) });
		vertices_.push_back(BuildVertex { p01, normal, glm::vec2(uOff, botZ0 * vFactor + vOff) });

		expandBox(sectors_[sectorIndex].bounds, p00);
		expandBox(sectors_[sectorIndex].bounds, p10);
		expandBox(sectors_[sectorIndex].bounds, p11);
		expandBox(sectors_[sectorIndex].bounds, p01);

		const std::uint32_t first = static_cast<std::uint32_t>(triangleIndices_.size());
		triangleIndices_.push_back(base + 0u);
		triangleIndices_.push_back(base + 1u);
		triangleIndices_.push_back(base + 2u);
		triangleIndices_.push_back(base + 0u);
		triangleIndices_.push_back(base + 2u);
		triangleIndices_.push_back(base + 3u);
		pushDrawable(sectorIndex, picnum, first);
	};

	for (std::size_t secIdx = 0; secIdx < map.sectors.size(); ++secIdx) {
		const BuildSector& sec = map.sectors[secIdx];
		if (sec.wallNum < 3)
			continue;
		const std::size_t firstWall = static_cast<std::size_t>(sec.wallPtr);
		const std::size_t wallCount = static_cast<std::size_t>(sec.wallNum);

		// 1. Emit walls & register portals.
		for (std::size_t k = 0; k < wallCount; ++k) {
			const BuildWall& w0 = map.walls[firstWall + k];
			const BuildWall& w1 = map.walls[static_cast<std::size_t>(w0.point2)];
			const float cz0 = map.heightAt(secIdx, true, float(w0.x), float(w0.y));
			const float cz1 = map.heightAt(secIdx, true, float(w1.x), float(w1.y));
			const float fz0 = map.heightAt(secIdx, false, float(w0.x), float(w0.y));
			const float fz1 = map.heightAt(secIdx, false, float(w1.x), float(w1.y));

			expandBox(sectors_[secIdx].bounds, buildToEngine(float(w0.x), float(w0.y), cz0));
			expandBox(sectors_[secIdx].bounds, buildToEngine(float(w0.x), float(w0.y), fz0));

			if (w0.nextSector < 0) {
				emitWallQuad(secIdx, w0, w1, cz0, cz1, fz0, fz1, w0.picnum);
			} else {
				const std::size_t nSec = static_cast<std::size_t>(w0.nextSector);
				const BuildSector& neighbor = map.sectors[nSec];
				const float ncz0 = map.heightAt(nSec, true, float(w0.x), float(w0.y));
				const float ncz1 = map.heightAt(nSec, true, float(w1.x), float(w1.y));
				const float nfz0 = map.heightAt(nSec, false, float(w0.x), float(w0.y));
				const float nfz1 = map.heightAt(nSec, false, float(w1.x), float(w1.y));

				// Upper step (skip when both ceilings are parallax sky).
				if (!(sec.isCeilingParallax() && neighbor.isCeilingParallax())) {
					if (ncz0 > cz0 + 1.0f || ncz1 > cz1 + 1.0f) {
						emitWallQuad(secIdx, w0, w1, cz0, cz1,
									 std::max(cz0, ncz0), std::max(cz1, ncz1), w0.picnum);
					}
				}
				// Lower step (skip when both floors are parallax sky).
				if (!(sec.isFloorParallax() && neighbor.isFloorParallax())) {
					if (nfz0 < fz0 - 1.0f || nfz1 < fz1 - 1.0f) {
						const std::int16_t lowerPic =
							(w0.nextWall >= 0 && static_cast<std::size_t>(w0.nextWall) < map.walls.size() &&
							 (w0.cstat & 0x2u) != 0u)
								? map.walls[static_cast<std::size_t>(w0.nextWall)].picnum
								: w0.picnum;
						emitWallQuad(secIdx, w0, w1,
									 std::min(fz0, nfz0), std::min(fz1, nfz1), fz0, fz1, lowerPic);
					}
				}

				// Register portal opening if non-zero height and leads to a different sector.
				if (nSec != secIdx) {
					// When both sectors have parallax sky ceilings, keep the portal open up to the
					// higher of the two ceilings (more negative Z in Build) so adjacent buildings
					// stay visible when looking up into the sky.
					const bool bothSkyCeil = sec.isCeilingParallax() && neighbor.isCeilingParallax();
					const bool bothSkyFloor = sec.isFloorParallax() && neighbor.isFloorParallax();
					const float pTop0 = bothSkyCeil ? std::min(cz0, ncz0) : std::max(cz0, ncz0);
					const float pTop1 = bothSkyCeil ? std::min(cz1, ncz1) : std::max(cz1, ncz1);
					const float pBot0 = bothSkyFloor ? std::max(fz0, nfz0) : std::min(fz0, nfz0);
					const float pBot1 = bothSkyFloor ? std::max(fz1, nfz1) : std::min(fz1, nfz1);
					if (pBot0 > pTop0 + 1.0f || pBot1 > pTop1 + 1.0f) {
						Portal portal;
						portal.targetSector = static_cast<std::uint32_t>(nSec);
						portal.vertices[0] = buildToEngine(float(w0.x), float(w0.y), pTop0);
						portal.vertices[1] = buildToEngine(float(w1.x), float(w1.y), pTop1);
						portal.vertices[2] = buildToEngine(float(w1.x), float(w1.y), pBot1);
						portal.vertices[3] = buildToEngine(float(w0.x), float(w0.y), pBot0);
						portal.center = 0.25f * (portal.vertices[0] + portal.vertices[1] +
												 portal.vertices[2] + portal.vertices[3]);
						glm::vec3 pNorm = glm::cross(portal.vertices[1] - portal.vertices[0],
													 portal.vertices[3] - portal.vertices[0]);
						const float pLen = glm::length(pNorm);
						portal.normal = pLen > 1e-6f ? (pNorm / pLen) : glm::vec3(0.0f, 0.0f, 1.0f);
						for (const glm::vec3& v : portal.vertices)
							expandBox(portal.bounds, v);
						sectors_[secIdx].portals.push_back(portal);
						++totalPortals_;
					}
				}
			}
		}

		// 2. Trace closed wall loops and triangulate floor & ceiling polygons.
		std::vector<std::uint8_t> visited(wallCount, 0u);
		std::vector<std::vector<Point2D>> loops;
		for (std::size_t k = 0; k < wallCount; ++k) {
			if (visited[k] != 0u)
				continue;
			std::vector<Point2D> loop;
			std::size_t cur = firstWall + k;
			for (std::size_t step = 0; step <= wallCount; ++step) {
				if (cur < firstWall || cur >= firstWall + wallCount)
					break;
				const std::size_t local = cur - firstWall;
				if (visited[local] != 0u)
					break;
				visited[local] = 1u;
				const BuildWall& w = map.walls[cur];
				loop.push_back(Point2D { float(w.x), float(w.y) });
				cur = static_cast<std::size_t>(w.point2);
			}
			if (loop.size() >= 3u)
				loops.push_back(std::move(loop));
		}
		if (loops.empty())
			continue;

		// Largest |area| loop is the outer boundary; remaining loops are holes (columns/islands).
		std::size_t outerIdx = 0;
		float maxArea = std::fabs(signedArea2(loops[0]));
		for (std::size_t i = 1u; i < loops.size(); ++i) {
			const float a = std::fabs(signedArea2(loops[i]));
			if (a > maxArea) {
				maxArea = a;
				outerIdx = i;
			}
		}
		std::vector<Point2D> outerLoop = std::move(loops[outerIdx]);
		std::vector<std::vector<Point2D>> holeLoops;
		for (std::size_t i = 0; i < loops.size(); ++i) {
			if (i != outerIdx && !loops[i].empty())
				holeLoops.push_back(std::move(loops[i]));
		}

		std::vector<Point2D> tris;
		triangulateLoops(std::move(outerLoop), std::move(holeLoops), tris);
		if (tris.size() < 3u)
			continue;

		const auto emitCap = [&](bool ceiling) {
			const std::uint16_t stat = ceiling ? sec.ceilingStat : sec.floorStat;
			if ((stat & BuildSector::kStatParallax) != 0u)
				return;
			const std::int16_t picnum = ceiling ? sec.ceilingPicnum : sec.floorPicnum;
			const glm::vec2 dims = tileDims(art, picnum);
			const float scale = (stat & BuildSector::kStatDoubleSmoosh) != 0u ? 8.0f : 16.0f;
			const float uPan = float(ceiling ? sec.ceilingXPanning : sec.floorXPanning) / 256.0f;
			const float vPan = float(ceiling ? sec.ceilingYPanning : sec.floorYPanning) / 256.0f;

			const std::uint32_t first = static_cast<std::uint32_t>(triangleIndices_.size());
			for (std::size_t t = 0; t + 2u < tris.size(); t += 3u) {
				const std::array<Point2D, 3> pts = ceiling
					? std::array<Point2D, 3> { tris[t], tris[t + 2u], tris[t + 1u] }
					: std::array<Point2D, 3> { tris[t], tris[t + 1u], tris[t + 2u] };
				glm::vec3 pos[3];
				for (int c = 0; c < 3; ++c) {
					const float z = map.heightAt(secIdx, ceiling, pts[c].x, pts[c].y);
					pos[c] = buildToEngine(pts[c].x, pts[c].y, z);
					expandBox(sectors_[secIdx].bounds, pos[c]);
				}
				glm::vec3 n = glm::cross(pos[1] - pos[0], pos[2] - pos[0]);
				const float nLen = glm::length(n);
				if (nLen <= 1e-6f)
					continue;
				n /= nLen;
				if ((ceiling && n.y > 0.0f) || (!ceiling && n.y < 0.0f))
					n = -n;

				const std::uint32_t base = static_cast<std::uint32_t>(vertices_.size());
				for (int c = 0; c < 3; ++c) {
					float u = pts[c].x / (dims.x * scale);
					float v = pts[c].y / (dims.y * scale);
					if ((stat & BuildSector::kStatSwapXY) != 0u)
						std::swap(u, v);
					if ((stat & BuildSector::kStatFlipX) != 0u)
						u = -u;
					if ((stat & BuildSector::kStatFlipY) != 0u)
						v = -v;
					vertices_.push_back(BuildVertex { pos[c], n, glm::vec2(u + uPan, v + vPan) });
				}
				triangleIndices_.push_back(base + 0u);
				triangleIndices_.push_back(base + 1u);
				triangleIndices_.push_back(base + 2u);
			}
			const bool isWater = (!ceiling && sec.loTag == BuildSector::kLoTagAboveWater)
				|| (ceiling && sec.loTag == BuildSector::kLoTagUnderwater);
			pushDrawable(secIdx, picnum, first, isWater);
		};

		emitCap(false); // floor
		emitCap(true);  // ceiling
	}

	if (drawables_.empty()) {
		error_ = "the Build map has no drawable surfaces";
		map_ = nullptr;
		return false;
	}

	std::vector<std::uint32_t> order(drawables_.size());
	std::iota(order.begin(), order.end(), 0u);
	std::stable_sort(order.begin(), order.end(), [this](std::uint32_t a, std::uint32_t b) {
		if (drawables_[a].water != drawables_[b].water)
			return !drawables_[a].water;
		return drawables_[a].picnum < drawables_[b].picnum;
	});
	for (std::uint32_t rank = 0; rank < order.size(); ++rank)
		drawables_[order[rank]].rank = rank;

	return true;
}

std::int32_t BuildCuller::sectorAt(const glm::vec3& enginePoint) const noexcept
{
	if (!map_ || sectors_.empty())
		return -1;
	const float bx = enginePoint.x / kBuildXyToMetres;
	const float by = enginePoint.z / kBuildXyToMetres;
	const float bz = -enginePoint.y / kBuildZToMetres;

	// Exact 2D point-in-polygon + vertical [ceilingZ, floorZ] containment. Never fall back to a
	// vertically-mismatched overlapping sector (Build room-over-room): returning -1 in the void
	// gap between stacked sectors lets `cull` fall back to frustum-culling all sectors cleanly.
	for (std::size_t i = 0; i < map_->sectors.size(); ++i) {
		const Elv::Util::Aabb& box = sectors_[i].bounds;
		if (box.isEmpty())
			continue;
		if (enginePoint.x < box.minimum.x || enginePoint.x > box.maximum.x ||
			enginePoint.z < box.minimum.z || enginePoint.z > box.maximum.z)
			continue;
		if (!pointInSector2D(*map_, map_->sectors[i], bx, by))
			continue;
		const float cz = map_->heightAt(i, true, bx, by);
		const float fz = map_->heightAt(i, false, bx, by);
		if (bz >= cz - 1024.0f && bz <= fz + 1024.0f)
			return static_cast<std::int32_t>(i);
	}
	return -1;
}

void BuildCuller::traverseSector(std::uint32_t sectorIndex, const glm::vec3& eye,
								 const std::vector<Elv::Util::Plane>& clipPlanes,
								 std::uint32_t depth, BuildDrawList& out) const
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
		constexpr float kPortalNearEpsSq = 0.25f;
		constexpr float kPortalPlaneEps = 0.15f;
		const float planeDist = std::fabs(glm::dot(portal.normal, eye - portal.center));
		if (clipPlanes.empty() || planeDist <= kPortalPlaneEps ||
			squaredDistanceToBox(eye, portal.bounds) <= kPortalNearEpsSq) {
			traverseSector(portal.targetSector, eye, clipPlanes, depth + 1u, out);
			continue;
		}

		std::vector<Elv::Util::Plane> childPlanes = clipPlanes;
		childPlanes.reserve(clipPlanes.size() + 4u);
		const glm::vec3 toCenter = portal.center - eye;
		for (int i = 0; i < 4; ++i) {
			const glm::vec3& a = portal.vertices[i];
			const glm::vec3& b = portal.vertices[(i + 1) & 3];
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

void BuildCuller::cull(const Elv::Util::Frustum& frustum, const glm::vec3& eye,
					   BuildDrawList& out) const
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
	if (frustum.isValid())
		initialPlanes.assign(frustum.planes.begin(), frustum.planes.end());

	const std::int32_t startSector = portalCullingEnabled_ ? sectorAt(eye) : -1;
	if (startSector >= 0) {
		traverseSector(static_cast<std::uint32_t>(startSector), eye, initialPlanes, 0u, out);
	} else {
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
	for (const std::uint32_t idx : visible_) {
		const Drawable& d = drawables_[idx];
		if (d.indexCount == 0u)
			continue;
		if (!out.batches.empty() && out.batches.back().picnum == d.picnum
			&& out.batches.back().water == d.water) {
			out.batches.back().indexCount += d.indexCount;
		} else {
			out.batches.push_back(BuildBatch { d.picnum,
											   static_cast<std::uint32_t>(out.indices.size()),
											   d.indexCount,
											   d.water });
		}
		out.indices.insert(out.indices.end(), triangleIndices_.begin() + d.firstIndex,
						   triangleIndices_.begin() + d.firstIndex + d.indexCount);
		++out.visibleSurfaces;
	}
}

} // namespace Build
} // namespace Lotte
