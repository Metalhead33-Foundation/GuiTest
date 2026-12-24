/**
 * @file LightClusterTests.cpp
 * @brief Checks the clustered light assignment.
 *
 * The implementation fixes four things a rendering bug would otherwise hide: the clip-space depth
 * convention, the inclusive end index, the ring-buffer overwrite when a cluster is full, and a
 * volume that crosses the eye plane. Each test below fails if one of them comes back.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/GFX/LteLightClusters.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <cmath>
#include <stdexcept>
#include <vector>

namespace {

using Lotte::Gfx::ClipDepthRange;
using Lotte::Gfx::ClusterGrid;
using Lotte::Gfx::LightBounds;

/// @brief A box around one point, half a unit in every direction.
LightBounds boxAround(float x, float y, float z, float halfExtent = 0.5f)
{
	LightBounds bounds;
	bounds.minimum = glm::vec3(x - halfExtent, y - halfExtent, z - halfExtent);
	bounds.maximum = glm::vec3(x + halfExtent, y + halfExtent, z + halfExtent);
	return bounds;
}

} // namespace

TEST_CASE("cluster lights: an identity projection maps the clip volume onto the grid", "[lotte][clusters]")
{
	ClusterGrid grid;
	grid.x = 2;
	grid.y = 2;
	grid.z = 2;
	grid.depthRange = ClipDepthRange::MinusOneToOne;

	LightBounds everything;
	everything.minimum = glm::vec3(-1.0f);
	everything.maximum = glm::vec3(1.0f);

	const Lotte::Gfx::ClipBounds clip = Lotte::Gfx::projectBounds(glm::mat4(1.0f), everything);
	REQUIRE_FALSE(clip.unbounded);
	REQUIRE(clip.minimum.x == -1.0f);
	REQUIRE(clip.maximum.z == 1.0f);

	const Lotte::Gfx::ClusterRange range = Lotte::Gfx::clusterRangeFor(grid, clip);
	REQUIRE_FALSE(range.empty());
	REQUIRE(range.xBegin == 0u);
	REQUIRE(range.xEnd == 2u);
	REQUIRE(range.yEnd == 2u);
	REQUIRE(range.zEnd == 2u);

	const Lotte::Gfx::ClusterLightLists lists =
		Lotte::Gfx::assignLightsToClusters(grid, std::span<const LightBounds>(&everything, 1),
										   glm::mat4(1.0f), 4u);
	REQUIRE(lists.clusterCount() == 8u);
	for (std::size_t cluster = 0; cluster < lists.clusterCount(); ++cluster) {
		REQUIRE(lists.count(cluster) == 1u);
		REQUIRE(lists.lights(cluster).front() == 0u);
	}
	REQUIRE(lists.totalDropped() == 0u);
}

TEST_CASE("cluster lights: a small box touches exactly the cell it lands in", "[lotte][clusters]")
{
	ClusterGrid grid;
	grid.x = 2;
	grid.y = 2;
	grid.z = 2;

	// A box from 0.1 to 0.9 on every axis: floor(0.55 * 2) == 1 is the start and
	// ceil(0.95 * 2) == 2 is the exclusive end, so one cell covers it.
	const LightBounds small = boxAround(0.5f, 0.5f, 0.5f, 0.4f);
	const Lotte::Gfx::ClusterLightLists lists =
		Lotte::Gfx::assignLightsToClusters(grid, std::span<const LightBounds>(&small, 1),
										   glm::mat4(1.0f), 4u);
	REQUIRE(lists.clusterCount() == 8u);
	std::size_t touched = 0;
	for (std::size_t cluster = 0; cluster < lists.clusterCount(); ++cluster) {
		if (lists.count(cluster) != 0u) {
			++touched;
			// The linearisation is X fastest, then Y, then Z.
			REQUIRE(cluster == 7u);
		}
	}
	REQUIRE(touched == 1u);
}

TEST_CASE("cluster lights: a box outside the volume touches nothing", "[lotte][clusters]")
{
	ClusterGrid grid;
	grid.x = 4;
	grid.y = 4;
	grid.z = 4;

	std::vector<LightBounds> lights;
	lights.push_back(boxAround(4.0f, 0.0f, 0.0f, 0.25f));  // right of the volume
	lights.push_back(boxAround(0.0f, -4.0f, 0.0f, 0.25f)); // below it
	lights.push_back(boxAround(0.0f, 0.0f, -4.0f, 0.25f)); // behind it

	const Lotte::Gfx::ClusterLightLists lists = Lotte::Gfx::assignLightsToClusters(
		grid, std::span<const LightBounds>(lights), glm::mat4(1.0f), 4u);
	REQUIRE(lists.totalDropped() == 0u);
	for (std::size_t cluster = 0; cluster < lists.clusterCount(); ++cluster) {
		REQUIRE(lists.count(cluster) == 0u);
	}
}

TEST_CASE("cluster lights: the depth convention decides which slices a box covers", "[lotte][clusters]")
{
	// A box over the upper half of zero-to-one depth, with a single column of two slices.
	Lotte::Gfx::ClipBounds clip;
	clip.minimum = glm::vec3(-1.0f, -1.0f, 0.0f);
	clip.maximum = glm::vec3(1.0f, 1.0f, 1.0f);

	ClusterGrid grid;
	grid.x = 1;
	grid.y = 1;
	grid.z = 2;
	grid.depthRange = ClipDepthRange::ZeroToOne;
	Lotte::Gfx::ClusterRange range = Lotte::Gfx::clusterRangeFor(grid, clip);
	REQUIRE(range.zBegin == 0u);
	REQUIRE(range.zEnd == 2u);

	grid.depthRange = ClipDepthRange::MinusOneToOne;
	range = Lotte::Gfx::clusterRangeFor(grid, clip);
	REQUIRE(range.zBegin == 1u);
	REQUIRE(range.zEnd == 2u);

	// A box below minus one is outside an OpenGL clip volume entirely.
	clip.minimum.z = -4.0f;
	clip.maximum.z = -3.0f;
	REQUIRE(Lotte::Gfx::clusterRangeFor(grid, clip).empty());
}

TEST_CASE("cluster lights: logarithmic slices follow log view distance", "[lotte][clusters][lighting]")
{
	// Two Z slices over [-1, 1] depth with the projection planes near 1, far 100. The logarithmic
	// distribution puts the slice boundaries at `n (f/n)^(k/z)`: the geometric mean 10 between the
	// planes, so slice 0 covers [1, 10] and slice 1 [10, 100] - an equal ratio per slice.
	ClusterGrid grid;
	grid.x = 2;
	grid.y = 2;
	grid.z = 2;
	grid.depthRange = ClipDepthRange::MinusOneToOne;
	grid.nearPlane = 1.0f;
	grid.farPlane = 100.0f;

	// Linear (the default) ignores the planes; its slice boundary at half depth is the inverse
	// projection depth, 200/101, which is the "thin near, fat far" behaviour.
	REQUIRE(Lotte::Gfx::clusterSliceViewDepth(grid, 1.0f) == Catch::Approx(200.0f / 101.0f).margin(1e-4f));

	grid.slices = Lotte::Gfx::ClusterSliceDistribution::Logarithmic;
	REQUIRE(Lotte::Gfx::clusterViewDepth(grid, 0.5f) == Catch::Approx(200.0f / 101.0f).margin(1e-4f));
	REQUIRE(Lotte::Gfx::clusterSliceViewDepth(grid, 0.0f) == Catch::Approx(1.0f).margin(1e-6f));
	REQUIRE(Lotte::Gfx::clusterSliceViewDepth(grid, 1.0f) == Catch::Approx(10.0f).margin(1e-4f));
	REQUIRE(Lotte::Gfx::clusterSliceViewDepth(grid, 2.0f) == Catch::Approx(100.0f).margin(1e-3f));
	// Every slice is the same factor thicker than the one before it.
	const float firstThickness = Lotte::Gfx::clusterSliceViewDepth(grid, 1.0f)
		- Lotte::Gfx::clusterSliceViewDepth(grid, 0.0f);
	const float secondThickness = Lotte::Gfx::clusterSliceViewDepth(grid, 2.0f)
		- Lotte::Gfx::clusterSliceViewDepth(grid, 1.0f);
	REQUIRE(secondThickness > firstThickness);

	// The clip-space ends land exactly on slice coordinates 0 and 2, and halfway in unit depth
	// lands at `z * ln(viewDepth / near) / ln(far / near)`.
	REQUIRE(Lotte::Gfx::clusterSliceCoordinate(grid, -1.0f) == Catch::Approx(0.0f).margin(1e-6f));
	REQUIRE(Lotte::Gfx::clusterSliceCoordinate(grid, 1.0f) == Catch::Approx(2.0f).margin(1e-5f));
	REQUIRE(Lotte::Gfx::clusterSliceCoordinate(grid, 0.0f)
			== Catch::Approx(2.0f * std::log((200.0f / 101.0f)) / std::log(100.0f)).margin(1e-4f));

	// A box spanning view depths 2..9 is slice 0 of the logarithmic distribution; the linear
	// mapping, whose first slice already ends at 1.98, puts the same box in its fat second slice.
	const auto clipForViewDepth = [&grid](float viewDepth) {
		const float unit = grid.farPlane * (1.0f - grid.nearPlane / viewDepth)
			/ (grid.farPlane - grid.nearPlane);
		return unit * 2.0f - 1.0f; // minus-one-to-one clip depth
	};
	Lotte::Gfx::ClipBounds clip;
	clip.minimum = glm::vec3(-1.0f, -1.0f, clipForViewDepth(2.0f));
	clip.maximum = glm::vec3(1.0f, 1.0f, clipForViewDepth(9.0f));
	Lotte::Gfx::ClusterRange range = Lotte::Gfx::clusterRangeFor(grid, clip);
	REQUIRE(range.zBegin == 0u);
	REQUIRE(range.zEnd == 1u);
	grid.slices = Lotte::Gfx::ClusterSliceDistribution::Linear;
	range = Lotte::Gfx::clusterRangeFor(grid, clip);
	REQUIRE(range.zBegin == 1u);
	REQUIRE(range.zEnd == 2u);

	// A logarithmic grid without usable planes falls back to the linear mapping.
	ClusterGrid planeless;
	planeless.z = 4;
	planeless.slices = Lotte::Gfx::ClusterSliceDistribution::Logarithmic;
	planeless.nearPlane = 0.0f;
	planeless.farPlane = 100.0f;
	REQUIRE(Lotte::Gfx::clusterSliceCoordinate(planeless, 0.25f)
			== Catch::Approx(((0.25f * 0.5f + 0.5f)) * 4.0f).margin(1e-5f));
	REQUIRE(Lotte::Gfx::clusterSliceViewDepth(planeless, 1.0f) == Catch::Approx(0.0f));
}

TEST_CASE("cluster lights: a volume crossing the eye plane covers the whole grid", "[lotte][clusters]")
{
	const glm::mat4 projection = glm::perspective(glm::radians(60.0f), 1.0f, 0.1f, 100.0f);
	// The camera looks down -Z, so a box around the origin has corners on both sides of the eye
	// and `w` changes sign inside it: the projected extent is unbounded.
	const LightBounds aroundEye = boxAround(0.0f, 0.0f, 0.0f, 0.5f);
	const Lotte::Gfx::ClipBounds clip = Lotte::Gfx::projectBounds(projection, aroundEye);
	REQUIRE(clip.unbounded);

	ClusterGrid grid;
	grid.x = 3;
	grid.y = 3;
	grid.z = 3;
	const Lotte::Gfx::ClusterRange range = Lotte::Gfx::clusterRangeFor(grid, clip);
	REQUIRE_FALSE(range.empty());
	REQUIRE(range.xEnd == 3u);
	REQUIRE(range.yEnd == 3u);
	REQUIRE(range.zEnd == 3u);
}

TEST_CASE("cluster lights: a full cluster drops lights instead of overwriting them", "[lotte][clusters]")
{
	ClusterGrid grid;
	grid.x = 1;
	grid.y = 1;
	grid.z = 1;

	std::vector<LightBounds> lights;
	lights.push_back(boxAround(0.0f, 0.0f, 0.0f, 0.9f));
	lights.push_back(boxAround(0.0f, 0.0f, 0.0f, 0.9f));

	const Lotte::Gfx::ClusterLightLists squeezed = Lotte::Gfx::assignLightsToClusters(
		grid, std::span<const LightBounds>(lights), glm::mat4(1.0f), 1u);
	REQUIRE(squeezed.maxLightsPerCluster() == 1u);
	REQUIRE(squeezed.count(0) == 1u);
	REQUIRE(squeezed.lights(0).size() == 1u);
	REQUIRE(squeezed.lights(0).front() == 0u);
	REQUIRE(squeezed.dropped(0) == 1u);
	REQUIRE(squeezed.totalDropped() == 1u);

	const Lotte::Gfx::ClusterLightLists roomy = Lotte::Gfx::assignLightsToClusters(
		grid, std::span<const LightBounds>(lights), glm::mat4(1.0f), 2u);
	REQUIRE(roomy.count(0) == 2u);
	REQUIRE(roomy.dropped(0) == 0u);
	REQUIRE(roomy.lights(0)[0] == 0u);
	REQUIRE(roomy.lights(0)[1] == 1u);

	// A zero capacity is the "count overlaps only" mode, which the GPU path also supports.
	const Lotte::Gfx::ClusterLightLists counted = Lotte::Gfx::assignLightsToClusters(
		grid, std::span<const LightBounds>(lights), glm::mat4(1.0f), 0u);
	REQUIRE(counted.count(0) == 0u);
	REQUIRE(counted.totalDropped() == 2u);
}

TEST_CASE("cluster lights: a conservative grid keeps every overlapping light", "[lotte][clusters]")
{
	Lotte::Gfx::ClusterGrid grid;
	grid.x = 1;
	grid.y = 1;
	grid.z = 1;
	grid.depthRange = Elv::Util::ClipDepthRange::ZeroToOne;
	std::vector<Lotte::Gfx::LightBounds> lights;
	for (int index = 0; index < 8; ++index) {
		Lotte::Gfx::LightBounds bounds;
		bounds.minimum = glm::vec3(-0.5f);
		bounds.maximum = glm::vec3(0.5f);
		lights.push_back(bounds);
	}
	const Lotte::Gfx::ClusterLightLists lists = Lotte::Gfx::assignLightsToClusters(
		grid, lights, glm::mat4(1.0f), 32);
	REQUIRE(lists.clusterCount() == 1u);
	CHECK(lists.count(0) == 8u);
	CHECK(lists.totalDropped() == 0u);
}

TEST_CASE("cluster lights: an empty grid is rejected", "[lotte][clusters]")
{
	ClusterGrid grid;
	grid.x = 0;
	std::vector<LightBounds> lights;
	REQUIRE_THROWS_AS(Lotte::Gfx::assignLightsToClusters(
						  grid, std::span<const LightBounds>(lights), glm::mat4(1.0f), 4u),
					  std::invalid_argument);
}
