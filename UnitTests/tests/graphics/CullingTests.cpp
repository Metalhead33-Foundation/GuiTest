/**
 * @file CullingTests.cpp
 * @brief Checks the Elvavena bounds vocabulary and the frustum culler.
 *
 * The point of the geometry being in Elvavena is that a culling bug is a *math* bug, and math
 * is testable without a device. These checks pin the three answers (`Outside`/`Partial`/
 * `Inside`), the depth-convention split, and the extension point: a project type with its own
 * `classify` overload is culled by the same template.
 */
#include <catch2/catch_test_macros.hpp>
#include <Elvavena/Util/Math/ElvBounds.hpp>
#include <Elvavena/Util/Math/ElvFrustum.hpp>
#include <Elvavena/Util/Math/ElvSpatialHash.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <cmath>
#include <span>
#include <vector>

namespace {

using Elv::Util::Aabb;
using Elv::Util::Frustum;
using Elv::Util::Sphere;
using Elv::Util::Visibility;

/// @brief A box from two corners, for brevity.
Aabb box(glm::vec3 minimum, glm::vec3 maximum)
{
	Aabb result;
	result.minimum = minimum;
	result.maximum = maximum;
	return result;
}

/// @brief A cube around one point.
Aabb cube(glm::vec3 centre, float halfExtent = 0.5f)
{
	return box(centre - glm::vec3(halfExtent), centre + glm::vec3(halfExtent));
}

/// @brief A camera at `z = +5` looking down `-z`, with a `[0, 1]`-depth projection.
Frustum cameraFrustum(Elv::Util::ClipDepthRange range = Elv::Util::ClipDepthRange::ZeroToOne)
{
	const glm::mat4 view = glm::lookAtRH(glm::vec3(0.0f, 0.0f, 5.0f), glm::vec3(0.0f),
										 glm::vec3(0.0f, 1.0f, 0.0f));
	const glm::mat4 projection =
		range == Elv::Util::ClipDepthRange::ZeroToOne
			? glm::perspectiveRH_ZO(glm::radians(60.0f), 1.0f, 0.1f, 100.0f)
			: glm::perspectiveRH_NO(glm::radians(60.0f), 1.0f, 0.1f, 100.0f);
	return Frustum::fromViewProjection(projection * view, range);
}

} // namespace

TEST_CASE("bounds: a default box is empty and accumulates cleanly", "[elvavena][bounds]")
{
	Aabb empty;
	REQUIRE(empty.isEmpty());
	REQUIRE(empty.volume() == 0.0f);
	REQUIRE(empty.centre() == glm::vec3(0.0f));
	REQUIRE(empty.corners().size() == 8u);
	REQUIRE_FALSE(empty.contains(glm::vec3(0.0f)));

	// An empty box contributes nothing to a union, which is what makes it a good accumulator.
	Aabb grown = empty;
	grown.expandToInclude(glm::vec3(-1.0f, 2.0f, -3.0f));
	REQUIRE_FALSE(grown.isEmpty());
	grown.expandToInclude(glm::vec3(4.0f, 2.0f, 0.0f));
	grown.unionWith(empty);
	REQUIRE(grown.minimum == glm::vec3(-1.0f, 2.0f, -3.0f));
	REQUIRE(grown.maximum == glm::vec3(4.0f, 2.0f, 0.0f));
	REQUIRE(grown.volume() == 0.0f);

	const Aabb unit = box(glm::vec3(-1.0f), glm::vec3(1.0f));
	REQUIRE(unit.volume() == 8.0f);
	REQUIRE(unit.halfExtent() == glm::vec3(1.0f));
	REQUIRE(unit.contains(glm::vec3(1.0f)));
	REQUIRE_FALSE(unit.contains(glm::vec3(1.01f)));
	REQUIRE(unit.contains(box(glm::vec3(-0.5f), glm::vec3(0.5f))));
	REQUIRE(unit.expanded(1.0f).maximum == glm::vec3(2.0f));
}

TEST_CASE("bounds: overlap is exact for boxes, spheres and the pair", "[elvavena][bounds]")
{
	const Aabb first = box(glm::vec3(0.0f), glm::vec3(1.0f));
	const Aabb touching = box(glm::vec3(1.0f), glm::vec3(2.0f));
	const Aabb apart = box(glm::vec3(1.01f), glm::vec3(2.0f));
	REQUIRE(Elv::Util::intersects(first, touching));
	REQUIRE_FALSE(Elv::Util::intersects(first, apart));
	REQUIRE_FALSE(Elv::Util::intersects(first, Aabb {}));

	// A sphere touching a face of the box, one that misses it, and one that only reaches a
	// corner region - the corner case is why the test uses the closest point, not the centre.
	const Sphere touchingSphere { glm::vec3(1.5f, 0.5f, 0.5f), 0.5f };
	const Sphere missingSphere { glm::vec3(1.6f, 0.5f, 0.5f), 0.5f };
	const Sphere cornerSphere { glm::vec3(1.5f, 1.5f, 1.5f), 0.9f };
	REQUIRE(Elv::Util::intersects(first, touchingSphere));
	REQUIRE_FALSE(Elv::Util::intersects(first, missingSphere));
	REQUIRE(Elv::Util::intersects(first, cornerSphere));
	REQUIRE(Elv::Util::intersects(touchingSphere, Sphere { glm::vec3(2.5f, 0.5f, 0.5f), 0.5f }));
	REQUIRE_FALSE(
		Elv::Util::intersects(touchingSphere, Sphere { glm::vec3(2.6f, 0.5f, 0.5f), 0.5f }));
	REQUIRE_FALSE(
		Elv::Util::intersects(touchingSphere, Sphere { glm::vec3(2.0f, 0.5f, 0.5f), -0.1f }));

	// The closest point is clamped, so a point in the corner region measures to the corner.
	REQUIRE(Elv::Util::closestPoint(first, glm::vec3(2.0f, 2.0f, 2.0f)) == glm::vec3(1.0f));
	REQUIRE(Elv::Util::squaredDistance(first, glm::vec3(2.0f, 0.5f, 0.5f)) == 1.0f);
	REQUIRE(Elv::Util::squaredDistance(first, glm::vec3(0.5f)) == 0.0f);
	REQUIRE(std::isinf(Elv::Util::squaredDistance(Aabb {}, glm::vec3(0.0f))));

	REQUIRE(Sphere { glm::vec3(0.0f), 2.0f }.contains(glm::vec3(2.0f, 0.0f, 0.0f)));
	REQUIRE(Sphere { glm::vec3(0.0f), 2.0f }.bounds().maximum == glm::vec3(2.0f));
}

TEST_CASE("frustum: a box in front is inside, behind the camera is outside", "[elvavena][frustum]")
{
	for (const auto range : { Elv::Util::ClipDepthRange::ZeroToOne,
  Elv::Util::ClipDepthRange::MinusOneToOne }) {
		const Frustum frustum = cameraFrustum(range);
		CAPTURE(int(range));
		REQUIRE(frustum.isValid());
		// The camera sits at z = +5 looking towards the origin.
		REQUIRE(frustum.classify(cube(glm::vec3(0.0f))) == Visibility::Inside);
		REQUIRE(frustum.classify(cube(glm::vec3(0.0f, 0.0f, 30.0f))) == Visibility::Outside);
		REQUIRE(frustum.classify(cube(glm::vec3(0.0f, 0.0f, 6.0f))) == Visibility::Outside);
		REQUIRE(frustum.classify(cube(glm::vec3(40.0f, 0.0f, 0.0f))) == Visibility::Outside);
		REQUIRE(frustum.classify(cube(glm::vec3(0.0f, 40.0f, 0.0f))) == Visibility::Outside);
		// Across the near plane: kept, because part of it is visible.
		const Visibility straddling = frustum.classify(cube(glm::vec3(0.0f, 0.0f, 4.9f), 0.3f));
		REQUIRE(straddling != Visibility::Outside);
		// Between the eye and the near plane: clipped away entirely. This is the case that
		// catches a `[0, 1]`-depth extraction which takes `row3` (the plane through the eye)
		// as the near plane - it reports this box as visible.
		REQUIRE(frustum.classify(cube(glm::vec3(0.0f, 0.0f, 4.95f), 0.02f)) ==
				Visibility::Outside);
	}
}

TEST_CASE("frustum: spheres get the same three answers", "[elvavena][frustum]")
{
	const Frustum frustum = cameraFrustum();
	REQUIRE(frustum.classify(Sphere { glm::vec3(0.0f), 1.0f }) == Visibility::Inside);
	REQUIRE(frustum.classify(Sphere { glm::vec3(200.0f), 1.0f }) == Visibility::Outside);
	// A sphere whose centre is outside but which crosses the far plane is partial.
	const Visibility far = frustum.classify(Sphere { glm::vec3(0.0f, 0.0f, -94.0f), 10.0f });
	REQUIRE(far == Visibility::Partial);
	// An empty sphere is never inside anything.
	REQUIRE(frustum.classify(Sphere { glm::vec3(0.0f), -1.0f }) == Visibility::Outside);
	REQUIRE(frustum.intersects(Sphere { glm::vec3(0.0f), 1.0f }));
	REQUIRE_FALSE(frustum.intersects(Sphere { glm::vec3(200.0f), 1.0f }));
}

TEST_CASE("frustum: a default frustum is invalid and keeps everything", "[elvavena][frustum]")
{
	const Frustum unset;
	REQUIRE_FALSE(unset.isValid());
	// Every plane has a zero normal, so nothing can be outside: an unbuilt frustum keeps
	// everything. That is the safe direction for a culler (a black screen is worse than a slow
	// frame); a caller that needs to know uses isValid().
	REQUIRE(unset.classify(cube(glm::vec3(0.0f))) == Visibility::Inside);
	REQUIRE(unset.intersects(cube(glm::vec3(1.0e6f))));
}

TEST_CASE("frustum: cullByFrustum writes indices and respects the output budget", "[elvavena][frustum]")
{
	const Frustum frustum = cameraFrustum();
	const std::vector<Aabb> boxes { cube(glm::vec3(0.0f)),        // 0 visible
									cube(glm::vec3(0.0f, 0.0f, 30.0f)), // 1 behind
									cube(glm::vec3(2.0f, 0.0f, -2.0f)), // 2 visible
									cube(glm::vec3(200.0f)) };         // 3 far away
	std::vector<std::uint32_t> visible(boxes.size(), 99u);
	const std::size_t count = Elv::Util::cullByFrustum(frustum, std::span<const Aabb>(boxes),
													 std::span<std::uint32_t>(visible));
	REQUIRE(count == 2u);
	REQUIRE(visible[0] == 0u);
	REQUIRE(visible[1] == 2u);

	// A shorter budget truncates instead of overrunning.
	std::vector<std::uint32_t> small(1, 99u);
	const std::size_t truncated = Elv::Util::cullByFrustum(
frustum, std::span<const Aabb>(boxes), std::span<std::uint32_t>(small));
	REQUIRE(truncated == 1u);
	REQUIRE(small[0] == 0u);
}

namespace test_volumes {

/// @brief A project type that carries its own bounds.
struct Sector {
	Elv::Util::Aabb box;
};

/// @brief The extension point: a `classify` overload found by ADL, no adapter needed.
Visibility classify(const Frustum& frustum, const Sector& sector)
{
	return frustum.classify(sector.box);
}

} // namespace test_volumes

TEST_CASE("frustum: the culler accepts a project volume through ADL", "[elvavena][frustum]")
{
	const Frustum frustum = cameraFrustum();
	const std::vector<test_volumes::Sector> sectors { { cube(glm::vec3(0.0f)) },
													 { cube(glm::vec3(0.0f, 0.0f, 40.0f)) },
													 { cube(glm::vec3(-2.0f, 0.0f, 1.0f)) } };
	std::vector<std::uint32_t> visible(sectors.size(), 99u);
	const std::size_t count = Elv::Util::cullByFrustum(
frustum, std::span<const test_volumes::Sector>(sectors), std::span<std::uint32_t>(visible));
	REQUIRE(count == 2u);
	REQUIRE(visible[0] == 0u);
	REQUIRE(visible[1] == 2u);
}

TEST_CASE("spatial hash: candidate queries are unique, sorted and bounded",
	  "[elvavena][spatial]")
{
	using namespace Elv::Util;
	auto boxAt = [](const glm::vec3& centre, float half) {
		Aabb box;
		box.minimum = centre - glm::vec3(half);
		box.maximum = centre + glm::vec3(half);
		return box;
	};
	const std::vector<Aabb> volumes {
		boxAt(glm::vec3(0.0f), 0.5f),
		boxAt(glm::vec3(8.0f), 0.5f),
		boxAt(glm::vec3(16.0f), 0.5f),
		boxAt(glm::vec3(8.0f, 8.0f, 8.0f), 0.5f),
	};
	SpatialHash index(4.0f);
	CHECK(index.empty());
	REQUIRE(index.build(volumes) == 4u);
	CHECK_FALSE(index.empty());
	std::vector<std::uint32_t> output(8, 999u);
	const std::size_t count = index.query(boxAt(glm::vec3(0.0f), 1.0f),
					      std::span<std::uint32_t>(output));
	REQUIRE(count == 1u);
	CHECK(output[0] == 0u);
	// A query covering several cells returns each index once in ascending order.
	const std::size_t wideCount = index.query(boxAt(glm::vec3(8.0f), 9.0f),
						  std::span<std::uint32_t>(output));
	REQUIRE(wideCount == 4u);
	CHECK(output[0] == 0u);
	CHECK(output[1] == 1u);
	CHECK(output[2] == 2u);
	CHECK(output[3] == 3u);
	// An output span smaller than the candidate set truncates instead of overflowing.
	std::array<std::uint32_t, 1> tiny {};
	CHECK(index.query(boxAt(glm::vec3(8.0f), 9.0f), std::span<std::uint32_t>(tiny)) == 1u);
	CHECK(tiny[0] == 0u);
	CHECK(index.candidateCount(boxAt(glm::vec3(-40.0f), 1.0f)) == 0u);
	index.setCellSize(2.0f);
	CHECK(index.empty());
	CHECK(index.cellSize() == 2.0f);
}

TEST_CASE("clipBoxVisible: the clip-space vote keeps margins and behind-eye boxes",
		  "[elvavena][frustum]")
{
	const glm::mat4 view = glm::lookAtRH(glm::vec3(0.0f, 0.0f, 5.0f), glm::vec3(0.0f),
										 glm::vec3(0.0f, 1.0f, 0.0f));
	const glm::mat4 projection =
		glm::perspectiveRH_ZO(glm::radians(60.0f), 1.0f, 0.1f, 100.0f);
	const glm::mat4 viewProjection = projection * view;
	// A box in front of the camera inside the frustum is kept.
	CHECK(Elv::Util::clipBoxVisible(viewProjection, cube(glm::vec3(0.0f))));
	// Half the NDC width at the origin's depth (distance 5, 60 degrees vertical, aspect 1).
	const float halfWidth = 5.0f * std::tan(glm::radians(30.0f));
	// A box just outside the NDC right edge: rejected without a margin, kept by the 0.2 margin
	// (`-1.2..1.2`), the padded window the GPU-vote card asks for.
	const Aabb edge = cube(glm::vec3(halfWidth + 0.1f, 0.0f, 0.0f), 0.05f);
	CHECK_FALSE(Elv::Util::clipBoxVisible(viewProjection, edge));
	CHECK(Elv::Util::clipBoxVisible(viewProjection, edge, 0.2f));
	// A negative margin is clamped to zero, not an inverted window.
	CHECK(Elv::Util::clipBoxVisible(viewProjection, edge, -1.0f)
		  == Elv::Util::clipBoxVisible(viewProjection, edge, 0.0f));
	// Beyond the far plane: outside.
	CHECK_FALSE(Elv::Util::clipBoxVisible(viewProjection, cube(glm::vec3(0.0f, 0.0f, -200.0f), 1.0f)));
	// Behind the eye: projected corners are not a usable test, so the box is kept.
	CHECK(Elv::Util::clipBoxVisible(viewProjection, cube(glm::vec3(0.0f, 0.0f, 10.0f))));
	// An empty box is outside.
	CHECK_FALSE(Elv::Util::clipBoxVisible(viewProjection, Aabb {}));
	// In front of the camera the clip vote and the plane frustum agree.
	const Frustum frustum = Frustum::fromViewProjection(viewProjection, Elv::Util::ClipDepthRange::ZeroToOne);
	const std::array<Aabb, 4> boxes { cube(glm::vec3(0.0f)), cube(glm::vec3(3.1f, 0.0f, 0.0f), 0.1f),
		cube(glm::vec3(0.0f, 0.0f, -30.0f), 1.0f), cube(glm::vec3(0.0f, 40.0f, 0.0f), 1.0f) };
	for (const Aabb& box : boxes) {
		const bool planeVisible = frustum.classify(box) != Visibility::Outside;
		CHECK(planeVisible == Elv::Util::clipBoxVisible(viewProjection, box));
	}
}
