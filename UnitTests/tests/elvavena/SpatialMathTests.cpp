/**
 * @file SpatialMathTests.cpp
 * @brief Unit tests for Obb, Capsule, ray-triangle/OBB/capsule tests, and Bvh.
 */
#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include <Elvavena/Util/Math/ElvBounds.hpp>
#include <Elvavena/Util/Math/ElvBvh.hpp>
#include <Elvavena/Util/Math/ElvFrustum.hpp>
#include <Elvavena/Util/Math/ElvRay.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace {

using Catch::Approx;
using Elv::Util::Aabb;
using Elv::Util::Bvh;
using Elv::Util::Capsule;
using Elv::Util::Frustum;
using Elv::Util::Obb;
using Elv::Util::Ray;
using Elv::Util::RayHit;
using Elv::Util::Sphere;
using Elv::Util::TriangleRayHit;

glm::mat3 rotationY(float radians)
{
	return glm::mat3(glm::rotate(glm::mat4(1.0f), radians, glm::vec3(0.0f, 1.0f, 0.0f)));
}

glm::mat3 rotationZ(float radians)
{
	return glm::mat3(glm::rotate(glm::mat4(1.0f), radians, glm::vec3(0.0f, 0.0f, 1.0f)));
}

Aabb makeBox(glm::vec3 centre, glm::vec3 half)
{
	return Aabb { centre - half, centre + half };
}

} // namespace

TEST_CASE("bounds: Obb empty, corners, bounds, containment and SAT overlap", "[elvavena][bounds][obb]")
{
	const Obb empty {};
	REQUIRE(empty.isEmpty());
	REQUIRE(empty.bounds().isEmpty());
	REQUIRE_FALSE(empty.contains(glm::vec3(0.0f)));
	REQUIRE(std::isinf(Elv::Util::squaredDistance(empty, glm::vec3(0.0f))));
	REQUIRE_FALSE(Elv::Util::intersects(empty, empty));
	REQUIRE_FALSE(Elv::Util::intersects(empty, Sphere { glm::vec3(0.0f), 1.0f }));

	// 45-degree rotated box around Y with half-extents (1, 1, 1):
	// world X/Z half-extent becomes sqrt(2).
	const float angle = glm::radians(45.0f);
	const Obb rotated { glm::vec3(1.0f, 0.0f, 0.0f), rotationY(angle), glm::vec3(1.0f) };
	REQUIRE_FALSE(rotated.isEmpty());
	const Aabb enclosing = rotated.bounds();
	const float sqrt2 = std::sqrt(2.0f);
	REQUIRE(enclosing.minimum.x == Approx(1.0f - sqrt2).margin(1e-5f));
	REQUIRE(enclosing.maximum.x == Approx(1.0f + sqrt2).margin(1e-5f));
	REQUIRE(enclosing.minimum.y == Approx(-1.0f).margin(1e-5f));
	REQUIRE(enclosing.maximum.y == Approx(1.0f).margin(1e-5f));
	REQUIRE(rotated.corners().size() == 8u);

	REQUIRE(rotated.contains(glm::vec3(1.0f, 0.0f, 0.0f)));
	// Corner along +X is at distance sqrt(2) from centre, so 1.3 is inside while (1.1, 0, 1.1)
	// is inside the enclosing AABB but outside the rotated OBB!
	REQUIRE(rotated.contains(glm::vec3(1.0f + 1.3f, 0.0f, 0.0f)));
	REQUIRE_FALSE(rotated.contains(glm::vec3(1.0f + 1.1f, 0.0f, 1.1f)));
	REQUIRE(enclosing.contains(glm::vec3(1.0f + 1.1f, 0.0f, 1.1f)));

	const glm::vec3 cp = Elv::Util::closestPoint(rotated, glm::vec3(1.0f + 5.0f, 0.0f, 0.0f));
	REQUIRE(cp.x == Approx(1.0f + sqrt2).margin(1e-5f));
	REQUIRE(cp.y == Approx(0.0f).margin(1e-5f));
	REQUIRE(cp.z == Approx(0.0f).margin(1e-5f));

	// SAT OBB vs OBB: overlapping rotated boxes, separated along rotated axis, parallel touching.
	const Obb overlap { glm::vec3(1.0f + 2.1f, 0.0f, 0.0f), rotationY(0.0f), glm::vec3(1.0f) };
	REQUIRE(Elv::Util::intersects(rotated, overlap));

	const Obb farBox { glm::vec3(1.0f + sqrt2 + 1.05f, 0.0f, 0.0f), rotationY(0.0f), glm::vec3(1.0f) };
	REQUIRE_FALSE(Elv::Util::intersects(rotated, farBox));

	const Obb parallelA { glm::vec3(0.0f), glm::mat3(1.0f), glm::vec3(1.0f) };
	const Obb parallelB { glm::vec3(2.0f, 0.0f, 0.0f), glm::mat3(1.0f), glm::vec3(1.0f) };
	REQUIRE(Elv::Util::intersects(parallelA, parallelB));
	REQUIRE(Elv::Util::intersects(rotated, makeBox(glm::vec3(1.0f + 2.1f, 0.0f, 0.0f), glm::vec3(1.0f))));
	REQUIRE_FALSE(Elv::Util::intersects(rotated, makeBox(glm::vec3(1.0f + 2.5f, 0.0f, 0.0f), glm::vec3(1.0f))));

	// OBB vs Sphere: corner separation that fools an AABB check.
	const Sphere cornerMiss { glm::vec3(1.0f + 1.3f, 0.0f, 1.3f), 0.1f };
	REQUIRE_FALSE(Elv::Util::intersects(rotated, cornerMiss));
	const Sphere faceHit { glm::vec3(1.0f + sqrt2 + 0.49f, 0.0f, 0.0f), 0.5f };
	REQUIRE(Elv::Util::intersects(rotated, faceHit));
}

TEST_CASE("bounds: Capsule empty, bounds, containment and overlaps", "[elvavena][bounds][capsule]")
{
	const Capsule empty {};
	REQUIRE(empty.isEmpty());
	REQUIRE(empty.bounds().isEmpty());
	REQUIRE_FALSE(empty.contains(glm::vec3(0.0f)));
	REQUIRE(std::isinf(Elv::Util::squaredDistance(empty, glm::vec3(0.0f))));
	REQUIRE_FALSE(Elv::Util::intersects(empty, makeBox(glm::vec3(0.0f), glm::vec3(1.0f))));

	const Capsule vertical { glm::vec3(0.0f, -1.0f, 0.0f), glm::vec3(0.0f, 1.0f, 0.0f), 0.5f };
	const Aabb vb = vertical.bounds();
	REQUIRE(vb.minimum == glm::vec3(-0.5f, -1.5f, -0.5f));
	REQUIRE(vb.maximum == glm::vec3(0.5f, 1.5f, 0.5f));
	REQUIRE(vertical.contains(glm::vec3(0.0f, 1.49f, 0.0f)));
	REQUIRE_FALSE(vertical.contains(glm::vec3(0.0f, 1.51f, 0.0f)));
	REQUIRE(Elv::Util::squaredDistance(vertical, glm::vec3(1.5f, 0.0f, 0.0f)) == Approx(1.0f).margin(1e-5f));
	REQUIRE(Elv::Util::closestPoint(vertical, glm::vec3(2.0f, 0.0f, 0.0f)).x == Approx(0.5f).margin(1e-5f));

	// Capsule vs Capsule.
	const Capsule crossing { glm::vec3(-1.0f, 0.0f, 0.8f), glm::vec3(1.0f, 0.0f, 0.8f), 0.4f };
	REQUIRE(Elv::Util::intersects(vertical, crossing));
	const Capsule distant { glm::vec3(-1.0f, 0.0f, 1.5f), glm::vec3(1.0f, 0.0f, 1.5f), 0.4f };
	REQUIRE_FALSE(Elv::Util::intersects(vertical, distant));

	// Capsule vs Sphere.
	REQUIRE(Elv::Util::intersects(vertical, Sphere { glm::vec3(0.9f, 0.5f, 0.0f), 0.45f }));
	REQUIRE_FALSE(Elv::Util::intersects(vertical, Sphere { glm::vec3(1.1f, 0.5f, 0.0f), 0.45f }));

	// Capsule vs AABB: segment midpoint grazing an edge while both endpoints are outside radius!
	const Capsule diagonal { glm::vec3(-2.0f, 2.5f, 0.0f), glm::vec3(2.0f, 2.5f, 0.0f), 0.6f };
	const Aabb unitBox = makeBox(glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(1.0f)); // top y = 2.0
	REQUIRE(Elv::Util::intersects(diagonal, unitBox)); // mid-segment at y=2.5 is 0.5 from top face
	const Capsule tooHigh { glm::vec3(-2.0f, 2.7f, 0.0f), glm::vec3(2.0f, 2.7f, 0.0f), 0.6f };
	REQUIRE_FALSE(Elv::Util::intersects(tooHigh, unitBox)); // 0.7 > 0.6
	// Corner grazing by a slanted capsule.
	const Capsule slantHit { glm::vec3(2.0f, 0.0f, 0.0f), glm::vec3(0.0f, 2.0f, 0.0f), 0.3f };
	REQUIRE(Elv::Util::intersects(slantHit, makeBox(glm::vec3(0.0f), glm::vec3(0.8f))));
	const Capsule slantMiss { glm::vec3(2.0f, 0.0f, 0.0f), glm::vec3(0.0f, 2.0f, 0.0f), 0.1f };
	REQUIRE_FALSE(Elv::Util::intersects(slantMiss, makeBox(glm::vec3(0.0f), glm::vec3(0.8f))));
	// Interior capsule.
	const Capsule inside { glm::vec3(-0.1f, 0.0f, 0.0f), glm::vec3(0.1f, 0.0f, 0.0f), 0.2f };
	REQUIRE(Elv::Util::intersects(inside, makeBox(glm::vec3(0.0f), glm::vec3(1.0f))));
}

TEST_CASE("ray: Moller-Trumbore triangle intersection", "[elvavena][ray][triangle]")
{
	const glm::vec3 v0 { 0.0f, 0.0f, 0.0f };
	const glm::vec3 v1 { 2.0f, 0.0f, 0.0f };
	const glm::vec3 v2 { 0.0f, 2.0f, 0.0f };

	// Front-face hit near centroid.
	const Ray frontRay { glm::vec3(0.5f, 0.5f, 3.0f), glm::vec3(0.0f, 0.0f, -1.0f) };
	const TriangleRayHit frontHit = Elv::Util::intersectTriangle(frontRay, v0, v1, v2, false);
	REQUIRE(frontHit.hit);
	REQUIRE(frontHit.frontFace);
	REQUIRE(frontHit.distance == Approx(3.0f).margin(1e-5f));
	REQUIRE(frontHit.u == Approx(0.25f).margin(1e-5f));
	REQUIRE(frontHit.v == Approx(0.25f).margin(1e-5f));
	REQUIRE(frontHit.point.z == Approx(0.0f).margin(1e-5f));
	REQUIRE(frontHit.normal.z == Approx(1.0f).margin(1e-5f));

	// Backface culling vs double-sided.
	const Ray backRay { glm::vec3(0.5f, 0.5f, -3.0f), glm::vec3(0.0f, 0.0f, 1.0f) };
	REQUIRE_FALSE(Elv::Util::intersectTriangle(backRay, v0, v1, v2, false).hit);
	const TriangleRayHit backHit = Elv::Util::intersectTriangle(backRay, v0, v1, v2, true);
	REQUIRE(backHit.hit);
	REQUIRE_FALSE(backHit.frontFace);
	REQUIRE(backHit.distance == Approx(3.0f).margin(1e-5f));

	// Edge and vertex hits.
	const Ray edgeRay { glm::vec3(1.0f, 1.0f, 2.0f), glm::vec3(0.0f, 0.0f, -1.0f) };
	const TriangleRayHit edgeHit = Elv::Util::intersectTriangle(edgeRay, v0, v1, v2);
	REQUIRE(edgeHit.hit);
	REQUIRE(edgeHit.u + edgeHit.v == Approx(1.0f).margin(1e-5f));

	// Miss, maxDistance clamp, degenerate triangle, degenerate ray.
	REQUIRE_FALSE(Elv::Util::intersectTriangle(
		Ray { glm::vec3(1.5f, 1.5f, 2.0f), glm::vec3(0.0f, 0.0f, -1.0f) }, v0, v1, v2).hit);
	REQUIRE_FALSE(Elv::Util::intersectTriangle(frontRay, v0, v1, v2, true, 2.0f).hit);
	REQUIRE_FALSE(Elv::Util::intersectTriangle(frontRay, v0, v1, v0).hit);
	REQUIRE_FALSE(Elv::Util::intersectTriangle(
		Ray { glm::vec3(0.5f, 0.5f, 1.0f), glm::vec3(0.0f) }, v0, v1, v2).hit);
}

TEST_CASE("ray: intersect Obb and Capsule", "[elvavena][ray][obb][capsule]")
{
	// Rotated OBB hit + outward normal transformed back to world space.
	const glm::mat3 rot = rotationZ(glm::radians(45.0f));
	const Obb box { glm::vec3(0.0f), rot, glm::vec3(1.0f) };
	const Ray obbRay { glm::vec3(3.0f, 3.0f, 0.0f), glm::normalize(glm::vec3(-1.0f, -1.0f, 0.0f)) };
	const RayHit obbHit = Elv::Util::intersect(obbRay, box);
	REQUIRE(obbHit.hit);
	REQUIRE(obbHit.distance == Approx(std::sqrt(18.0f) - 1.0f).margin(1e-4f));
	REQUIRE(obbHit.normal.x == Approx(std::sqrt(0.5f)).margin(1e-4f));
	REQUIRE(obbHit.normal.y == Approx(std::sqrt(0.5f)).margin(1e-4f));

	// Inside OBB returns distance 0.
	const RayHit insideObb = Elv::Util::intersect(
		Ray { glm::vec3(0.1f, 0.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f) }, box);
	REQUIRE(insideObb.hit);
	REQUIRE(insideObb.distance == Approx(0.0f).margin(1e-6f));

	// Capsule cylinder body hit.
	const Capsule cap { glm::vec3(0.0f, -2.0f, 0.0f), glm::vec3(0.0f, 2.0f, 0.0f), 0.5f };
	const RayHit bodyHit = Elv::Util::intersect(
		Ray { glm::vec3(3.0f, 0.5f, 0.0f), glm::vec3(-1.0f, 0.0f, 0.0f) }, cap);
	REQUIRE(bodyHit.hit);
	REQUIRE(bodyHit.distance == Approx(2.5f).margin(1e-5f));
	REQUIRE(bodyHit.normal.x == Approx(1.0f).margin(1e-5f));

	// Capsule upper hemisphere cap hit.
	const RayHit topHit = Elv::Util::intersect(
		Ray { glm::vec3(0.0f, 5.0f, 0.0f), glm::vec3(0.0f, -1.0f, 0.0f) }, cap);
	REQUIRE(topHit.hit);
	REQUIRE(topHit.distance == Approx(2.5f).margin(1e-5f));
	REQUIRE(topHit.normal.y == Approx(1.0f).margin(1e-5f));

	// Zero-length capsule degenerates to a sphere.
	const Capsule sphereCap { glm::vec3(0.0f), glm::vec3(0.0f), 1.0f };
	const RayHit sphereHit = Elv::Util::intersect(
		Ray { glm::vec3(0.0f, 0.0f, 4.0f), glm::vec3(0.0f, 0.0f, -1.0f) }, sphereCap);
	REQUIRE(sphereHit.hit);
	REQUIRE(sphereHit.distance == Approx(3.0f).margin(1e-5f));

	// Origin inside capsule returns distance 0.
	const RayHit insideCap = Elv::Util::intersect(
		Ray { glm::vec3(0.2f, 0.0f, 0.0f), glm::vec3(1.0f, 0.0f, 0.0f) }, cap);
	REQUIRE(insideCap.hit);
	REQUIRE(insideCap.distance == Approx(0.0f).margin(1e-6f));
}

TEST_CASE("bvh: build, mixed-scale queryBox, queryFrustum, raycast and refit", "[elvavena][bvh]")
{
	Bvh bvh;
	REQUIRE(bvh.empty());
	std::vector<std::uint32_t> out(64);
	REQUIRE(bvh.queryBox(makeBox(glm::vec3(0.0f), glm::vec3(1.0f)), out) == 0u);

	// Single item and coincident centroids must build and query cleanly.
	const std::vector<Aabb> single { makeBox(glm::vec3(1.0f), glm::vec3(0.5f)) };
	REQUIRE(bvh.build(single) == 1u);
	REQUIRE(bvh.queryBox(makeBox(glm::vec3(1.0f), glm::vec3(0.1f)), out) == 1u);
	REQUIRE(out[0] == 0u);

	std::vector<Aabb> coincident(12, makeBox(glm::vec3(0.0f), glm::vec3(0.5f)));
	REQUIRE(bvh.build(coincident) == 12u);
	REQUIRE(bvh.queryBox(makeBox(glm::vec3(0.0f), glm::vec3(0.1f)), out) == 12u);

	// Mixed-scale scene: tiny 0.05m props plus a 500m terrain block and one empty slot.
	std::vector<Aabb> volumes;
	volumes.push_back(Aabb {}); // index 0 empty (must be skipped)
	volumes.push_back(makeBox(glm::vec3(0.0f, -10.0f, 0.0f), glm::vec3(500.0f, 1.0f, 500.0f)));
	for (int i = 0; i < 30; ++i) {
		const float x = float((i % 6) * 4 - 10);
		const float z = float((i / 6) * 4 - 10);
		volumes.push_back(makeBox(glm::vec3(x, 0.0f, z), glm::vec3(0.05f)));
	}
	REQUIRE(bvh.build(volumes) == volumes.size() - 1u);

	// Box query matches brute force exactly.
	const Aabb query = makeBox(glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3(6.5f, 12.0f, 6.5f));
	std::vector<std::uint32_t> expectedBox;
	for (std::uint32_t i = 0; i < volumes.size(); ++i) {
		if (Elv::Util::intersects(volumes[i], query)) expectedBox.push_back(i);
	}
	const std::size_t boxCount = bvh.queryBox(query, out);
	REQUIRE(boxCount == expectedBox.size());
	REQUIRE(std::vector<std::uint32_t>(out.begin(), out.begin() + std::ptrdiff_t(boxCount)) == expectedBox);

	// Frustum query matches brute-force cullByFrustum.
	const glm::mat4 view = glm::lookAtRH(glm::vec3(0.0f, 4.0f, 18.0f), glm::vec3(0.0f, 0.0f, 0.0f),
										 glm::vec3(0.0f, 1.0f, 0.0f));
	const glm::mat4 proj = glm::perspectiveRH_ZO(glm::radians(50.0f), 1.5f, 0.1f, 100.0f);
	const Frustum frustum = Frustum::fromViewProjection(proj * view, Elv::Util::ClipDepthRange::ZeroToOne);
	std::vector<std::uint32_t> expectedFrustum;
	for (std::uint32_t i = 0; i < volumes.size(); ++i) {
		if (!volumes[i].isEmpty() && frustum.classify(volumes[i]) != Elv::Util::Visibility::Outside) {
			expectedFrustum.push_back(i);
		}
	}
	const std::size_t frustumCount = bvh.queryFrustum(frustum, out);
	REQUIRE(frustumCount == expectedFrustum.size());
	REQUIRE(std::vector<std::uint32_t>(out.begin(), out.begin() + std::ptrdiff_t(frustumCount)) == expectedFrustum);

	// Raycast shrinks maxDistance and returns the nearest hit.
	const Ray ray { glm::vec3(-10.0f, 0.0f, 20.0f), glm::vec3(0.0f, 0.0f, -1.0f) };
	std::uint32_t nearestIdx = Bvh::kInvalidNode;
	float nearestDist = std::numeric_limits<float>::infinity();
	bvh.raycast(ray, nearestDist, [&](std::uint32_t item, float& maxDist) {
		const RayHit hit = Elv::Util::intersect(ray, volumes[item], maxDist);
		if (hit.hit && hit.distance < maxDist) {
			maxDist = hit.distance;
			nearestDist = hit.distance;
			nearestIdx = item;
		}
	});
	REQUIRE(nearestIdx != Bvh::kInvalidNode);
	REQUIRE(volumes[nearestIdx].centre().x == Approx(-10.0f).margin(1e-4f));
	REQUIRE(volumes[nearestIdx].centre().z == Approx(6.0f).margin(1e-4f));

	// Dynamic update moves an item far away; old location misses and new location hits.
	const std::uint32_t moved = nearestIdx;
	REQUIRE(bvh.update(moved, makeBox(glm::vec3(200.0f, 50.0f, 200.0f), glm::vec3(1.0f))));
	REQUIRE_FALSE(bvh.update(0u, makeBox(glm::vec3(0.0f), glm::vec3(1.0f)))); // empty skipped item
	REQUIRE(bvh.queryBox(makeBox(glm::vec3(200.0f, 50.0f, 200.0f), glm::vec3(0.5f)), out) == 1u);
	REQUIRE(out[0] == moved);
	bvh.refit();
	REQUIRE(bvh.rootBounds().contains(glm::vec3(200.0f, 50.0f, 200.0f)));
}
