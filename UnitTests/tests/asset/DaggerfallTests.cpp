/**
 * @file DaggerfallTests.cpp
 * @brief Clean-room unit tests for `Plugins/Daggerfall`: synthetic `PAL.PAL`, `TEXTURE.XXX`,
 *        `WOODS.WLD` streaming reader, cell streaming/eviction, and per-cell frustum culling.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Daggerfall/LteDaggerfallGrid.hpp>
#include <Daggerfall/LteDaggerfallTex.hpp>
#include <Daggerfall/LteDaggerfallWoods.hpp>
#include <Euphemy/Io/EuphConstBufferDevice.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <cstring>
#include <vector>

namespace {

using Lotte::Daggerfall::DaggerfallCellCoord;
using Lotte::Daggerfall::DaggerfallGrid;
using Lotte::Daggerfall::DaggerfallGridConfig;
using Lotte::Daggerfall::DaggerfallPalette;
using Lotte::Daggerfall::DaggerfallStreamDelta;
using Lotte::Daggerfall::DaggerfallTextureImage;
using Lotte::Daggerfall::WoodsCellData;
using Lotte::Daggerfall::WoodsReader;

template <typename T>
void appendPod(std::vector<std::byte>& out, T value)
{
	const std::size_t at = out.size();
	out.resize(at + sizeof(T));
	std::memcpy(out.data() + at, &value, sizeof(T));
}

/// @brief Builds a tiny synthetic WxH `WOODS.WLD` image with distinct macro & 5x5 detail heights.
std::vector<std::byte> makeWoods(std::uint32_t w, std::uint32_t h)
{
	const std::uint32_t cellCount = w * h;
	const std::uint32_t offsetSize = cellCount * 4u;
	const std::uint32_t dataSection1 = 144u + offsetSize;
	const std::uint32_t blockStride = 22u + 25u;
	const std::uint32_t heightMapOffset = dataSection1 + cellCount * blockStride;

	std::vector<std::byte> out;
	appendPod<std::uint32_t>(out, offsetSize);
	appendPod<std::uint32_t>(out, w);
	appendPod<std::uint32_t>(out, h);
	appendPod<std::uint32_t>(out, 0u);
	appendPod<std::uint32_t>(out, dataSection1);
	appendPod<std::uint32_t>(out, 1u);
	appendPod<std::uint32_t>(out, 22u);
	appendPod<std::uint32_t>(out, heightMapOffset);
	out.resize(144u, std::byte { 0 });

	for (std::uint32_t i = 0; i < cellCount; ++i)
		appendPod<std::uint32_t>(out, dataSection1 + i * blockStride);

	for (std::uint32_t y = 0; y < h; ++y) {
		for (std::uint32_t x = 0; x < w; ++x) {
			out.resize(out.size() + 22u, std::byte { 0 });
			const std::uint8_t val = static_cast<std::uint8_t>((x * 10u + y * 5u) & 0xFFu);
			out.insert(out.end(), 25u, std::byte { val });
		}
	}
	for (std::uint32_t y = 0; y < h; ++y) {
		for (std::uint32_t x = 0; x < w; ++x) {
			out.push_back(std::byte { static_cast<std::uint8_t>((x + y * 2u) & 0xFFu) });
		}
	}
	return out;
}

} // namespace

TEST_CASE("DaggerfallPalette and DaggerfallTextureImage decode 256-stride TEXTURE records", "[daggerfall]")
{
	std::vector<std::byte> palBytes(776u, std::byte { 0 });
	palBytes[8u + 5u * 3u + 1u] = std::byte { 220u }; // index 5 = green
	const DaggerfallPalette pal = DaggerfallPalette::parse(palBytes);
	REQUIRE(pal.isValid());
	CHECK(pal.rgb[5u * 3u + 1u] == 220u);

	// 1-record 4x2 uncompressed TEXTURE file (256-byte row stride).
	std::vector<std::byte> texBytes;
	appendPod<std::uint16_t>(texBytes, 1u); // recordCount
	texBytes.resize(26u, std::byte { 0 });  // header name padding
	appendPod<std::int16_t>(texBytes, 0);
	appendPod<std::int32_t>(texBytes, 46);  // recordPos = 26 + 20
	texBytes.resize(46u, std::byte { 0 });

	// Image header at offset 46 (28 bytes), pixel data at recordPos + 28.
	appendPod<std::int16_t>(texBytes, 0);   // ox
	appendPod<std::int16_t>(texBytes, 0);   // oy
	appendPod<std::int16_t>(texBytes, 4);   // width
	appendPod<std::int16_t>(texBytes, 2);   // height
	appendPod<std::uint16_t>(texBytes, 0u); // uncompressed
	appendPod<std::uint32_t>(texBytes, 0u); // recordSize
	appendPod<std::uint32_t>(texBytes, 28u); // dataOffset
	appendPod<std::uint16_t>(texBytes, 1u);
	appendPod<std::uint16_t>(texBytes, 1u); // frameCount
	texBytes.resize(46u + 28u + 256u + 4u, std::byte { 0 });
	texBytes[46u + 28u + 0u] = std::byte { 5u };          // (0, 0)
	texBytes[46u + 28u + 256u + 3u] = std::byte { 5u };   // (3, 1)

	const DaggerfallTextureImage img = DaggerfallTextureImage::decodeRecord(texBytes, 0u, pal);
	REQUIRE(img.isValid());
	CHECK(img.width == 4u);
	CHECK(img.height == 2u);
	CHECK(img.image.getPixels()[0].g == 220u);
	CHECK(img.image.getPixels()[1 * 4 + 3].g == 220u);
}

TEST_CASE("WoodsReader streams per-cell 5x5 detail blocks on demand", "[daggerfall]")
{
	const std::vector<std::byte> woodsBytes = makeWoods(8u, 6u);
	Euph::Io::ConstBufferDevice dev(woodsBytes);
	WoodsReader woods;
	REQUIRE(woods.open(dev, woodsBytes.size()));
	CHECK(woods.width() == 8u);
	CHECK(woods.height() == 6u);
	CHECK(woods.macroHeightAt(3, 2) == 7u);

	const WoodsCellData cell = woods.readCell(dev, 3, 2);
	CHECK(cell.macroHeight == 7u);
	CHECK(cell.detail[0] == 40u);
	CHECK(cell.detail[24] == 40u);
}

TEST_CASE("DaggerfallGrid streams cells in around the camera, evicts distant cells and frustum-culls", "[daggerfall]")
{
	const std::vector<std::byte> woodsBytes = makeWoods(16u, 16u);
	Euph::Io::ConstBufferDevice dev(woodsBytes);
	WoodsReader woods;
	REQUIRE(woods.open(dev, woodsBytes.size()));

	DaggerfallGridConfig cfg;
	cfg.cellSize = 64.0f;
	cfg.subdivisions = 4u;
	cfg.loadRadius = 1;
	cfg.evictRadius = 2;

	DaggerfallGrid grid;
	grid.configure(woods, cfg);
	CHECK(grid.sharedIndices().size() == 4u * 4u * 6u);

	// Initial stream around cell (4, 4): loads 3x3 = 9 cells.
	const glm::vec3 eyeA(4.5f * 64.0f, 30.0f, 4.5f * 64.0f);
	const DaggerfallStreamDelta d1 = grid.update(dev, eyeA);
	CHECK(d1.loaded.size() == 9u);
	CHECK(d1.evicted.empty());
	CHECK(grid.loadedCellCount() == 9u);

	// Seamless edge check: cell (4,4) east border matches cell (5,4) west border exactly.
	const auto* c44 = grid.findCell(DaggerfallCellCoord { 4, 4 });
	const auto* c54 = grid.findCell(DaggerfallCellCoord { 5, 4 });
	REQUIRE(c44 != nullptr);
	REQUIRE(c54 != nullptr);
	for (std::uint32_t iz = 0; iz <= 4u; ++iz) {
		const glm::vec3& east = c44->vertices[iz * 5u + 4u].position;
		const glm::vec3& west = c54->vertices[iz * 5u + 0u].position;
		CHECK(east.x == Catch::Approx(west.x));
		CHECK(east.y == Catch::Approx(west.y));
		CHECK(east.z == Catch::Approx(west.z));
	}

	// Frustum cull looking +X from eyeA: drops cells entirely behind eyeA (x == 3).
	const glm::mat4 proj = glm::perspective(glm::radians(60.0f), 1.0f, 1.0f, 500.0f);
	const glm::mat4 view = glm::lookAt(eyeA, eyeA + glm::vec3(10.0f, 0.0f, 0.0f),
		glm::vec3(0.0f, 1.0f, 0.0f));
	const Elv::Util::Frustum frustum = Elv::Util::Frustum::fromViewProjection(
		proj * view, Elv::Util::ClipDepthRange::MinusOneToOne);
	std::vector<DaggerfallCellCoord> visible;
	grid.cull(frustum, visible);
	CHECK(visible.size() < grid.loadedCellCount());
	CHECK_FALSE(visible.empty());

	// Move far away to cell (12, 12): evicts all 9 old cells and streams 9 new cells.
	const glm::vec3 eyeB(12.5f * 64.0f, 30.0f, 12.5f * 64.0f);
	const DaggerfallStreamDelta d2 = grid.update(dev, eyeB);
	CHECK(d2.evicted.size() == 9u);
	CHECK(d2.loaded.size() == 9u);
	CHECK(grid.loadedCellCount() == 9u);
	CHECK(grid.findCell(DaggerfallCellCoord { 4, 4 }) == nullptr);
	CHECK(grid.findCell(DaggerfallCellCoord { 12, 12 }) != nullptr);
}
