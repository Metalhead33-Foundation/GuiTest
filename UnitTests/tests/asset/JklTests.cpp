/**
 * @file JklTests.cpp
 * @brief Clean-room unit tests for `Plugins/Jkl`: synthetic `.gob` 2.0 archives, `.cmp`/`.mat`
 *        decoders, `.jkl` ASCII level parsing, and 3D sector-portal frustum culling.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Elvavena/Io/ElvDataStream.hpp>
#include <Euphemy/Io/EuphConstBufferDevice.hpp>
#include <Euphemy/Io/EuphMemoryDevice.hpp>
#include <Jkl/LteJklArchive.hpp>
#include <Jkl/LteJklCull.hpp>
#include <Jkl/LteJklMap.hpp>
#include <Jkl/LteJklMaterial.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <array>
#include <cstring>
#include <span>
#include <string>
#include <vector>

namespace {

using Lotte::Jkl::GobArchive;
using Lotte::Jkl::JklColormap;
using Lotte::Jkl::JklCuller;
using Lotte::Jkl::JklDrawList;
using Lotte::Jkl::JklMap;
using Lotte::Jkl::JklMaterialImage;

using LeMemoryStream = Elv::Io::DataStream<Elv::Util::Endian::Little, Euph::Io::MemoryDevice>;

std::vector<std::byte> makeGob(const std::vector<std::pair<std::string, std::string>>& files)
{
	Euph::Io::MemoryDevice dev(Elv::Io::Mode::READ_WRITE);
	LeMemoryStream stream(dev);
	stream << std::array<char, 4>{ 'G', 'O', 'B', ' ' }
		   << std::uint32_t{ 0x14u } // version 20
		   << std::uint32_t{ 12u }   // directory offset
		   << static_cast<std::uint32_t>(files.size());

	std::uint32_t dataOffset = static_cast<std::uint32_t>(16u + files.size() * 136u);
	for (const auto& [name, payload] : files) {
		stream << dataOffset << static_cast<std::uint32_t>(payload.size());
		std::array<char, 128> nameField {};
		const std::size_t copyLen = std::min<std::size_t>(name.size(), 127u);
		std::memcpy(nameField.data(), name.data(), copyLen);
		stream << nameField;
		dataOffset += static_cast<std::uint32_t>(payload.size());
	}
	for (const auto& [name, payload] : files) {
		(void)name;
		if (!payload.empty())
			stream << std::as_bytes(std::span<const char>(payload.data(), payload.size()));
	}
	return dev.getBuffer();
}

/// @brief Two connected 3D sectors separated by a doorway portal at x = 2.
///
/// Sector 0 spans x in [0, 2], y in [-1, 1], z in [0, 2] (floor + open portal at x = 2).
/// Sector 1 spans x in [2, 4], y in [-1, 1], z in [0, 2] (floor + mirror portal at x = 2 + sky roof).
const char* kTwoSectorJkl = R"(
SECTION: MATERIALS
World materials 2
0: wall01.mat 1.0 1.0
1: floor01.mat 1.0 1.0

SECTION: GEORESOURCE
World Colormaps 1
0: level.cmp

World vertices 12
0: 0.0 -1.0 0.0
1: 2.0 -1.0 0.0
2: 2.0  1.0 0.0
3: 0.0  1.0 0.0
4: 2.0 -1.0 2.0
5: 2.0  1.0 2.0
6: 4.0 -1.0 0.0
7: 4.0  1.0 0.0
8: 4.0 -1.0 2.0
9: 4.0  1.0 2.0
10: 0.0 -1.0 2.0
11: 0.0  1.0 2.0

World texture vertices 4
0: 0.0 0.0
1: 64.0 0.0
2: 64.0 64.0
3: 0.0 64.0

World adjoins 2
0: 0x7 1 1.0
1: 0x7 0 1.0

World surfaces 5
# Sector 0 floor (drawable, mat 0)
0: 0 0x4 0x0 4 3 1 -1 0.0 4 0,0 1,1 2,2 3,3 1.0 1.0 1.0 1.0
# Sector 0 portal to Sector 1 (geo 0, adjoin 0)
1: -1 0x0 0x0 0 3 1 0 0.0 4 1,-1 2,-1 5,-1 4,-1 1.0 1.0 1.0 1.0
# Sector 1 floor (drawable, mat 1)
2: 1 0x4 0x0 4 3 1 -1 0.0 4 1,0 6,1 7,2 2,3 1.0 1.0 1.0 1.0
# Sector 1 mirror portal back to Sector 0 (geo 0, adjoin 1)
3: -1 0x0 0x0 0 3 1 1 0.0 4 2,-1 1,-1 4,-1 5,-1 1.0 1.0 1.0 1.0
# Sector 1 sky ceiling (flagged 0x400 -> skipped by culler)
4: 0 0x400 0x0 4 3 1 -1 0.0 4 4,0 8,1 9,2 5,3 1.0 1.0 1.0 1.0

Section: SECTORS
World sectors 2

SECTOR 0
FLAGS 0x0
AMBIENT LIGHT 0.4
COLORMAP 0
BOUNDBOX 0.0 -1.0 0.0 2.0 1.0 2.0
CENTER 1.0 0.0 1.0
RADIUS 1.8
SURFACES 0 2

SECTOR 1
FLAGS 0x0
AMBIENT LIGHT 0.4
COLORMAP 0
BOUNDBOX 2.0 -1.0 0.0 4.0 1.0 2.0
CENTER 3.0 0.0 1.0
RADIUS 1.8
SURFACES 2 3

Section: Things
World things 1
0: walkplayer walkplayer 1.0 0.0 0.5 0.0 0.0 0.0 0
)";

} // namespace

TEST_CASE("GobArchive parses GOB 2.0 directories and reads entries on demand", "[jkl]")
{
	const std::vector<std::byte> bytes = makeGob({
		{ "jkl\\01test.jkl", "hello jkl" },
		{ "mat\\Wall01.mat", "matbytes" },
	});
	GobArchive gob;
	REQUIRE(gob.parse(bytes));
	CHECK(gob.isValid());
	REQUIRE(gob.entries().size() == 2u);

	const auto* jkl = gob.find("JKL/01TEST.JKL");
	REQUIRE(jkl != nullptr);
	const auto* matByBase = gob.find("wall01.mat");
	REQUIRE(matByBase != nullptr);

	Euph::Io::ConstBufferDevice dev(bytes);
	const std::vector<std::byte> payload = GobArchive::readEntry(dev, *jkl);
	CHECK(std::string(reinterpret_cast<const char*>(payload.data()), payload.size()) == "hello jkl");

	// Bad magic is refused.
	std::vector<std::byte> bad = bytes;
	bad[0] = std::byte('X');
	GobArchive badGob;
	CHECK_FALSE(badGob.parse(bad));
	CHECK_FALSE(badGob.error().empty());
}

TEST_CASE("JklColormap and JklMaterialImage decode 8-bit indexed and 16-bit RGB565 MATs", "[jkl]")
{
	// Synthetic CMP: 64-byte header + 768-byte RGB palette (index 1 = pure red, index 2 = green).
	Euph::Io::MemoryDevice cmpDev(Elv::Io::Mode::READ_WRITE);
	LeMemoryStream cmpStream(cmpDev);
	cmpStream << std::array<char, 4>{ 'C', 'M', 'P', ' ' }
			  << std::uint32_t{ 30u } // version
			  << std::uint32_t{ 0u }; // transparency
	std::vector<std::byte>& cmpBytes = cmpDev.getBuffer();
	cmpBytes.resize(64u + 256u * 3u, std::byte { 0 });
	cmpBytes[64u + 1u * 3u + 0u] = std::byte { 255u };
	cmpBytes[64u + 2u * 3u + 1u] = std::byte { 200u };

	const JklColormap cmp = JklColormap::parse(cmpBytes);
	REQUIRE(cmp.isValid());

	// Synthetic 2x2 8-bit indexed MAT.
	Euph::Io::MemoryDevice mat8Dev(Elv::Io::Mode::READ_WRITE);
	LeMemoryStream mat8Stream(mat8Dev);
	mat8Stream << std::array<char, 4>{ 'M', 'A', 'T', ' ' }
			   << std::uint32_t{ 50u } // version
			   << std::uint32_t{ 2u }  // texture type
			   << std::uint32_t{ 1u }  // numRecords
			   << std::uint32_t{ 1u }  // numTextures
			   << std::uint32_t{ 0u }  // colorMode (indexed)
			   << std::uint32_t{ 8u }; // bpp
	mat8Dev.getBuffer().resize(76u + 40u, std::byte { 0 }); // rest of header + 1 record
	REQUIRE(mat8Dev.seek(0, Elv::Io::SeekOrigin::END) == 0);
	mat8Stream << std::uint32_t{ 2u } // width
			   << std::uint32_t{ 2u } // height
			   << std::uint32_t{ 0u } // transparent
			   << std::uint32_t{ 0u }
			   << std::uint32_t{ 0u }
			   << std::uint32_t{ 1u } // numMipmaps
			   << std::array<std::uint8_t, 4>{ 1u, 2u, 1u, 2u };

	const JklMaterialImage img8 = JklMaterialImage::decode(mat8Dev.getBuffer(), &cmp);
	REQUIRE(img8.isValid());
	CHECK(img8.width == 2u);
	CHECK(img8.height == 2u);
	CHECK(img8.image.getPixels()[0].r == 255u);
	CHECK(img8.image.getPixels()[1].g == 200u);

	// Synthetic 1x1 16-bit RGB565 MAT (pure blue: 0x001F).
	Euph::Io::MemoryDevice mat16Dev(Elv::Io::Mode::READ_WRITE);
	LeMemoryStream mat16Stream(mat16Dev);
	mat16Stream << std::array<char, 4>{ 'M', 'A', 'T', ' ' }
				<< std::uint32_t{ 50u }
				<< std::uint32_t{ 2u }
				<< std::uint32_t{ 1u }
				<< std::uint32_t{ 1u }
				<< std::uint32_t{ 1u }  // colorMode (RGB)
				<< std::uint32_t{ 16u } // bpp
				<< std::uint32_t{ 5u } << std::uint32_t{ 6u } << std::uint32_t{ 5u }
				<< std::uint32_t{ 11u } << std::uint32_t{ 5u } << std::uint32_t{ 0u };
	mat16Dev.getBuffer().resize(76u + 40u, std::byte { 0 });
	REQUIRE(mat16Dev.seek(0, Elv::Io::SeekOrigin::END) == 0);
	mat16Stream << std::uint32_t{ 1u } << std::uint32_t{ 1u }
				<< std::uint32_t{ 0u } << std::uint32_t{ 0u }
				<< std::uint32_t{ 0u } << std::uint32_t{ 1u }
				<< std::uint16_t{ 0x001Fu };

	const JklMaterialImage img16 = JklMaterialImage::decode(mat16Dev.getBuffer());
	REQUIRE(img16.isValid());
	CHECK(img16.image.getPixels()[0].r == 0u);
	CHECK(img16.image.getPixels()[0].g == 0u);
	CHECK(img16.image.getPixels()[0].b == 255u);
}

TEST_CASE("JklMap parses sectors, portals, sky flags and player spawn", "[jkl]")
{
	const JklMap map = JklMap::parse(kTwoSectorJkl, "test_level");
	REQUIRE(map.isValid());
	CHECK(map.materials.size() == 2u);
	CHECK(map.colormaps.size() == 1u);
	CHECK(map.vertices.size() == 12u);
	CHECK(map.adjoins.size() == 2u);
	CHECK(map.surfaces.size() == 5u);
	CHECK(map.sectors.size() == 2u);
	CHECK(map.adjoins[0].sector == 0);
	CHECK(map.adjoins[1].sector == 1);
	CHECK(map.surfaces[4].isSky());
	CHECK(map.hasStart);
	CHECK(map.startPosition == glm::vec3(1.0f, 0.0f, 0.5f));
	CHECK(map.startSector == 0);
}

TEST_CASE("JklCuller traverses visible 3D portals and prunes portals behind the camera", "[jkl]")
{
	const JklMap map = JklMap::parse(kTwoSectorJkl, "test_level");
	REQUIRE(map.isValid());
	JklCuller culler;
	REQUIRE(culler.build(map));
	// Only the two floor quads are drawable (portals have geoMode 0, roof is sky 0x400).
	CHECK(culler.drawableSurfaceCount() == 2u);
	CHECK(culler.portalCount() == 2u);
	CHECK(culler.sectorAt(glm::vec3(1.0f, 0.0f, 1.0f)) == 0);
	CHECK(culler.sectorAt(glm::vec3(3.0f, 0.0f, 1.0f)) == 1);
	CHECK(culler.sectorAt(glm::vec3(50.0f, 0.0f, 0.0f)) == -1);

	const glm::mat4 proj = glm::perspective(glm::radians(60.0f), 1.0f, 0.1f, 50.0f);
	// Looking +X from inside Sector 0 toward the portal at x = 2: sees BOTH sectors.
	const glm::mat4 viewForward = glm::lookAt(glm::vec3(0.5f, 0.0f, 1.0f),
		glm::vec3(2.0f, 0.0f, 1.0f), glm::vec3(0.0f, 0.0f, 1.0f));
	const Elv::Util::Frustum frustumForward = Elv::Util::Frustum::fromViewProjection(
		proj * viewForward, Elv::Util::ClipDepthRange::MinusOneToOne);
	JklDrawList list;
	culler.cull(frustumForward, glm::vec3(0.5f, 0.0f, 1.0f), list);
	CHECK(list.visibleSectors == 2u);
	CHECK(list.traversedPortals >= 1u);
	CHECK(list.visibleSurfaces == 2u);
	CHECK(list.batches.size() == 2u);

	// Looking -X away from the portal at x = 2: portal is behind the camera -> only Sector 0!
	const glm::mat4 viewBack = glm::lookAt(glm::vec3(0.5f, 0.0f, 1.0f),
		glm::vec3(-1.0f, 0.0f, 1.0f), glm::vec3(0.0f, 0.0f, 1.0f));
	const Elv::Util::Frustum frustumBack = Elv::Util::Frustum::fromViewProjection(
		proj * viewBack, Elv::Util::ClipDepthRange::MinusOneToOne);
	culler.cull(frustumBack, glm::vec3(0.5f, 0.0f, 1.0f), list);
	CHECK(list.visibleSectors == 1u);
	CHECK(list.traversedPortals == 0u);
	CHECK(list.visibleSurfaces == 1u);
	REQUIRE(list.batches.size() == 1u);
	CHECK(list.batches[0].material == 0);
}
