/**
 * @file BuildTests.cpp
 * @brief Clean-room unit tests for `Plugins/Build`: synthetic `PALETTE.DAT`, column-major `.ART`
 *        tiles, `.MAP` v7 parsing, sloped heights, concave/holed sector triangulation, and
 *        recursive portal-frustum culling.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Build/LteBuildArt.hpp>
#include <Build/LteBuildCull.hpp>
#include <Build/LteBuildMap.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <cstring>
#include <vector>

namespace {

using Lotte::Build::BuildArtBank;
using Lotte::Build::BuildCuller;
using Lotte::Build::BuildDrawList;
using Lotte::Build::BuildMap;
using Lotte::Build::BuildPalette;
using Lotte::Build::BuildSector;
using Lotte::Build::buildToEngine;

template <typename T>
void appendPod(std::vector<std::byte>& out, T value)
{
	const std::size_t at = out.size();
	out.resize(at + sizeof(T));
	std::memcpy(out.data() + at, &value, sizeof(T));
}

struct TestWall {
	std::int32_t x = 0;
	std::int32_t y = 0;
	std::int16_t point2 = 0;
	std::int16_t nextWall = -1;
	std::int16_t nextSector = -1;
	std::int16_t picnum = 1;
};

struct TestSector {
	std::int16_t wallPtr = 0;
	std::int16_t wallNum = 0;
	std::int32_t ceilZ = -32768;
	std::int32_t floorZ = 0;
	std::uint16_t ceilStat = 0;
	std::uint16_t floorStat = 0;
	std::int16_t ceilPic = 2;
	std::int16_t ceilHeinum = 0;
	std::int16_t floorPic = 3;
	std::int16_t floorHeinum = 0;
};

std::vector<std::byte> makeBuildMap(const std::vector<TestSector>& sectors,
									const std::vector<TestWall>& walls,
									std::int32_t startX = 512, std::int32_t startY = 512,
									std::int32_t startZ = -16384)
{
	std::vector<std::byte> out;
	appendPod<std::uint32_t>(out, 7u);
	appendPod<std::int32_t>(out, startX);
	appendPod<std::int32_t>(out, startY);
	appendPod<std::int32_t>(out, startZ);
	appendPod<std::int16_t>(out, 0);
	appendPod<std::int16_t>(out, 0);
	appendPod<std::uint16_t>(out, static_cast<std::uint16_t>(sectors.size()));
	for (const TestSector& s : sectors) {
		appendPod<std::int16_t>(out, s.wallPtr);
		appendPod<std::int16_t>(out, s.wallNum);
		appendPod<std::int32_t>(out, s.ceilZ);
		appendPod<std::int32_t>(out, s.floorZ);
		appendPod<std::uint16_t>(out, s.ceilStat);
		appendPod<std::uint16_t>(out, s.floorStat);
		appendPod<std::int16_t>(out, s.ceilPic);
		appendPod<std::int16_t>(out, s.ceilHeinum);
		appendPod<std::int8_t>(out, 0);  // ceilShade
		appendPod<std::uint8_t>(out, 0); // ceilPal
		appendPod<std::uint8_t>(out, 0); // ceilXPan
		appendPod<std::uint8_t>(out, 0); // ceilYPan
		appendPod<std::int16_t>(out, s.floorPic);
		appendPod<std::int16_t>(out, s.floorHeinum);
		appendPod<std::int8_t>(out, 0);  // floorShade
		appendPod<std::uint8_t>(out, 0); // floorPal
		appendPod<std::uint8_t>(out, 0); // floorXPan
		appendPod<std::uint8_t>(out, 0); // floorYPan
		appendPod<std::uint8_t>(out, 0); // visibility
		appendPod<std::uint8_t>(out, 0); // filler
		appendPod<std::int16_t>(out, 0); // lotag
		appendPod<std::int16_t>(out, 0); // hitag
		appendPod<std::int16_t>(out, -1); // extra
	}
	appendPod<std::uint16_t>(out, static_cast<std::uint16_t>(walls.size()));
	for (const TestWall& w : walls) {
		appendPod<std::int32_t>(out, w.x);
		appendPod<std::int32_t>(out, w.y);
		appendPod<std::int16_t>(out, w.point2);
		appendPod<std::int16_t>(out, w.nextWall);
		appendPod<std::int16_t>(out, w.nextSector);
		appendPod<std::uint16_t>(out, 0u); // cstat
		appendPod<std::int16_t>(out, w.picnum);
		appendPod<std::int16_t>(out, 0); // overpicnum
		appendPod<std::int8_t>(out, 0);  // shade
		appendPod<std::uint8_t>(out, 0); // pal
		appendPod<std::uint8_t>(out, 8); // xrepeat
		appendPod<std::uint8_t>(out, 8); // yrepeat
		appendPod<std::uint8_t>(out, 0); // xpan
		appendPod<std::uint8_t>(out, 0); // ypan
		appendPod<std::int16_t>(out, 0); // lotag
		appendPod<std::int16_t>(out, 0); // hitag
		appendPod<std::int16_t>(out, -1); // extra
	}
	appendPod<std::uint16_t>(out, 0u); // numSprites
	return out;
}

} // namespace

TEST_CASE("BuildPalette and BuildArtBank transpose column-major ART tiles", "[build]")
{
	std::vector<std::byte> palBytes(768u, std::byte { 0 });
	palBytes[1u * 3u + 0u] = std::byte { 63u }; // index 1 = full red (6-bit 63 -> 255)
	palBytes[2u * 3u + 2u] = std::byte { 63u }; // index 2 = full blue

	const BuildPalette pal = BuildPalette::parse(palBytes);
	REQUIRE(pal.isValid());
	CHECK(pal.rgb[1u * 3u + 0u] == 255u);
	CHECK(pal.rgb[2u * 3u + 2u] == 255u);

	// 2x3 tile (width=2, height=3) stored column-major: col0 = [1, 1, 255], col1 = [2, 2, 2].
	std::vector<std::byte> artBytes;
	appendPod<std::uint32_t>(artBytes, 1u);   // version
	appendPod<std::uint32_t>(artBytes, 1u);   // numTiles
	appendPod<std::uint32_t>(artBytes, 10u);  // tileStart
	appendPod<std::uint32_t>(artBytes, 10u);  // tileEnd
	appendPod<std::int16_t>(artBytes, 2);     // width
	appendPod<std::int16_t>(artBytes, 3);     // height
	appendPod<std::uint32_t>(artBytes, 0u);   // picanm
	artBytes.insert(artBytes.end(), {
		std::byte { 1u }, std::byte { 1u }, std::byte { 255u }, // col 0 (x=0, y=0..2)
		std::byte { 2u }, std::byte { 2u }, std::byte { 2u }    // col 1 (x=1, y=0..2)
	});

	BuildArtBank bank;
	REQUIRE(bank.loadArt(artBytes, pal));
	const auto* tile = bank.find(10u);
	REQUIRE(tile != nullptr);
	CHECK(tile->width == 2u);
	CHECK(tile->height == 3u);
	const auto px = tile->image.getPixels();
	// Row 0: (x=0 -> red, x=1 -> blue); Row 2, x=0 -> transparent (index 255).
	CHECK(px[0 * 2 + 0].r == 255u);
	CHECK(px[0 * 2 + 1].b == 255u);
	CHECK(px[2 * 2 + 0].a == 0u);
}

TEST_CASE("BuildMap parses v7 sectors, walls and evaluates sloped heights", "[build]")
{
	// Square sector [0..1024, 0..1024] with sloped floor (heinum = 4096 -> 45 deg down).
	TestSector s;
	s.wallPtr = 0;
	s.wallNum = 4;
	s.floorStat = BuildSector::kStatSloped;
	s.floorHeinum = 4096;
	const std::vector<TestWall> walls {
		{ 0, 0, 1, -1, -1, 1 },
		{ 1024, 0, 2, -1, -1, 1 },
		{ 1024, 1024, 3, -1, -1, 1 },
		{ 0, 1024, 0, -1, -1, 1 },
	};
	const BuildMap map = BuildMap::parse(makeBuildMap({ s }, walls), "slope_test");
	REQUIRE(map.isValid());
	CHECK(map.sectors.size() == 1u);
	CHECK(map.walls.size() == 4u);
	CHECK(map.heightAt(0, false, 512.0f, 0.0f) == Catch::Approx(0.0f));
	// Perpendicular distance 512 into the sector with heinum 4096 -> deltaZ = 4096 * 512 / 256 = 8192.
	CHECK(map.heightAt(0, false, 512.0f, 512.0f) == Catch::Approx(8192.0f));
}

TEST_CASE("BuildCuller triangulates holed sectors and culls portals behind the camera", "[build]")
{
	// Sector 0: [0..1024, 0..1024] with an inner square pillar hole [256..768, 256..768] and a
	// portal on its east wall (x = 1024) to Sector 1 ([1024..2048, 0..1024], parallax ceiling).
	TestSector s0;
	s0.wallPtr = 0;
	s0.wallNum = 8; // 4 outer + 4 hole walls
	s0.ceilPic = 10;
	s0.floorPic = 11;

	TestSector s1;
	s1.wallPtr = 8;
	s1.wallNum = 4;
	s1.ceilStat = BuildSector::kStatParallax; // parallax sky ceiling skipped!
	s1.floorPic = 12;

	const std::vector<TestWall> walls {
		// Sector 0 outer loop (0..3): wall 1 is east portal to Sector 1 (wall 11)
		{ 0, 0, 1, -1, -1, 1 },
		{ 1024, 0, 2, 11, 1, 1 },
		{ 1024, 1024, 3, -1, -1, 1 },
		{ 0, 1024, 0, -1, -1, 1 },
		// Sector 0 inner hole loop (4..7, counter-clockwise)
		{ 256, 256, 5, -1, -1, 1 },
		{ 256, 768, 6, -1, -1, 1 },
		{ 768, 768, 7, -1, -1, 1 },
		{ 768, 256, 4, -1, -1, 1 },
		// Sector 1 outer loop (8..11): wall 11 is west portal back to Sector 0 (wall 1)
		{ 1024, 0, 9, -1, -1, 2 },
		{ 2048, 0, 10, -1, -1, 2 },
		{ 2048, 1024, 11, -1, -1, 2 },
		{ 1024, 1024, 8, 1, 0, 2 },
	};

	const BuildMap map = BuildMap::parse(makeBuildMap({ s0, s1 }, walls), "portal_hole");
	REQUIRE(map.isValid());
	BuildCuller culler;
	REQUIRE(culler.build(map));
	CHECK(culler.portalCount() == 2u);

	const glm::vec3 eyeInS0 = buildToEngine(128.0f, 512.0f, -16384.0f);
	const glm::vec3 eyeInS1 = buildToEngine(1536.0f, 512.0f, -16384.0f);
	CHECK(culler.sectorAt(eyeInS0) == 0);
	CHECK(culler.sectorAt(eyeInS1) == 1);

	const glm::mat4 proj = glm::perspective(glm::radians(60.0f), 1.0f, 0.1f, 50.0f);
	// Looking +X from Sector 0 toward the portal at x = 2.0 m: sees BOTH sectors.
	const glm::mat4 viewEast = glm::lookAt(eyeInS0, eyeInS0 + glm::vec3(1.0f, 0.0f, 0.0f),
		glm::vec3(0.0f, 1.0f, 0.0f));
	const Elv::Util::Frustum frustumEast = Elv::Util::Frustum::fromViewProjection(
		proj * viewEast, Elv::Util::ClipDepthRange::MinusOneToOne);
	BuildDrawList list;
	culler.cull(frustumEast, eyeInS0, list);
	CHECK(list.visibleSectors == 2u);
	CHECK(list.traversedPortals >= 1u);

	// Looking -X away from the portal: portal is behind the camera -> only Sector 0!
	const glm::mat4 viewWest = glm::lookAt(eyeInS0, eyeInS0 + glm::vec3(-1.0f, 0.0f, 0.0f),
		glm::vec3(0.0f, 1.0f, 0.0f));
	const Elv::Util::Frustum frustumWest = Elv::Util::Frustum::fromViewProjection(
		proj * viewWest, Elv::Util::ClipDepthRange::MinusOneToOne);
	culler.cull(frustumWest, eyeInS0, list);
	CHECK(list.visibleSectors == 1u);
	CHECK(list.traversedPortals == 0u);
}
