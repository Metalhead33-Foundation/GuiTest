/**
 * @file CompressedTextureTests.cpp
 * @brief The block-compression surface: format tables, and the three containers that carry blocks.
 *
 * Nothing here needs a GPU. What it checks is the arithmetic a GPU upload depends on - how big a
 * block is, how many blocks a level has, how many surfaces a header promises - plus the rejection
 * paths, because a DDS reader that trusts its headers is how a texture upload walks off the end of
 * a buffer.
 */
#include <catch2/catch_test_macros.hpp>
#include <Elvavena/Io/ElvDataStream.hpp>
#include <Euphemy/Io/EuphMemoryDevice.hpp>
#include <Euphemy/Media/Image/EuphASTC.hpp>
#include <Euphemy/Media/Image/EuphDDS.hpp>
#include <Euphemy/Media/Image/EuphPKM.hpp>
#include <array>
#include <cstdint>
#include <cstring>
#include <vector>

namespace {

using Euph::Media::Image::Format;
using LeMemoryStream = Elv::Io::DataStream<Elv::Util::Endian::Little, Euph::Io::MemoryDevice>;
using BeMemoryStream = Elv::Io::DataStream<Elv::Util::Endian::Big, Euph::Io::MemoryDevice>;

void fillDevice(Euph::Io::MemoryDevice& device, const std::vector<std::uint8_t>& bytes)
{
	if (!bytes.empty()) {
		REQUIRE(device.write(bytes.data(), 1, bytes.size()) == bytes.size());
	}
	REQUIRE(device.seek(0, Elv::Io::SeekOrigin::SET) == 0);
}

std::vector<std::uint8_t> toUint8Vec(const std::vector<std::byte>& bytes)
{
	std::vector<std::uint8_t> out(bytes.size());
	if (!bytes.empty()) {
		std::memcpy(out.data(), bytes.data(), bytes.size());
	}
	return out;
}

constexpr std::uint32_t fourCC(char a, char b, char c, char d)
{
	return static_cast<std::uint32_t>(static_cast<std::uint8_t>(a)) |
		   (static_cast<std::uint32_t>(static_cast<std::uint8_t>(b)) << 8) |
		   (static_cast<std::uint32_t>(static_cast<std::uint8_t>(c)) << 16) |
		   (static_cast<std::uint32_t>(static_cast<std::uint8_t>(d)) << 24);
}

/**
 * @brief Describes a synthetic DDS file.
 *
 * The reader has to cope with two header dialects, so the builder exposes both: a FourCC or bit
 * masks for the legacy header, and a DXGI id for the DX10 header.
 */
struct DdsSpec {
	std::uint32_t width = 4;
	std::uint32_t height = 4;
	std::uint32_t mipCount = 1;
	std::uint32_t fourCC = 0;
	std::uint32_t dxgiFormat = 0;
	std::uint32_t arraySize = 1;
	std::uint32_t dimension = 3; // D3D10_RESOURCE_DIMENSION_TEXTURE2D
	std::uint32_t miscFlag = 0;
	std::uint32_t caps2 = 0;
	std::uint32_t depth = 0;
	std::uint32_t flags = 0x00081007; // CAPS|HEIGHT|WIDTH|PIXELFORMAT|LINEARSIZE
	std::uint32_t rgbBits = 0;
	std::uint32_t rMask = 0;
	std::uint32_t gMask = 0;
	std::uint32_t bMask = 0;
	std::uint32_t aMask = 0;
};

/** @brief Builds a DDS file from a spec plus a zero-filled payload of the given size. */
std::vector<std::uint8_t> buildDds(const DdsSpec& spec, std::size_t payloadBytes)
{
	Euph::Io::MemoryDevice dev(Elv::Io::Mode::READ_WRITE);
	LeMemoryStream stream(dev);
	stream << std::uint32_t{ 0x20534444 } // 'DDS '
		   << std::uint32_t{ 124 }
		   << spec.flags
		   << spec.height
		   << spec.width
		   << std::uint32_t{ 0 } // pitch / linear size
		   << spec.depth
		   << spec.mipCount;
	for (int i = 0; i < 11; ++i) {
		stream << std::uint32_t{ 0 };
	}
	stream << std::uint32_t{ 32 } // ddspf.dwSize
		   << std::uint32_t{ 4 }  // DDPF_FOURCC
		   << spec.fourCC
		   << spec.rgbBits
		   << spec.rMask
		   << spec.gMask
		   << spec.bMask
		   << spec.aMask
		   << std::uint32_t{ 0x1000 } // caps
		   << spec.caps2
		   << std::uint32_t{ 0 }
		   << std::uint32_t{ 0 }
		   << std::uint32_t{ 0 };
	if (spec.fourCC == fourCC('D', 'X', '1', '0')) {
		stream << spec.dxgiFormat
			   << spec.dimension
			   << spec.miscFlag
			   << spec.arraySize
			   << std::uint32_t{ 0 };
	}
	std::vector<std::uint8_t> bytes = toUint8Vec(dev.getBuffer());
	bytes.resize(bytes.size() + payloadBytes, 0);
	return bytes;
}

/** @brief Builds a PKM file; version 2 additionally needs a per-level extent table. */
std::vector<std::uint8_t> buildPkm(char major, unsigned codec, unsigned width, unsigned height,
								   std::size_t payloadBytes)
{
	Euph::Io::MemoryDevice dev(Elv::Io::Mode::READ_WRITE);
	BeMemoryStream stream(dev);
	stream << std::array<char, 6>{ 'P', 'K', 'M', ' ', major, '0' }
		   << static_cast<std::uint16_t>(codec)
		   << static_cast<std::uint16_t>(width)
		   << static_cast<std::uint16_t>(height);
	std::vector<std::uint8_t> bytes = toUint8Vec(dev.getBuffer());
	bytes.resize(bytes.size() + payloadBytes, 0);
	return bytes;
}

/** @brief Builds a stand-alone `.astc` file. */
std::vector<std::uint8_t> buildAstc(unsigned blockWidth, unsigned blockHeight, unsigned width,
									unsigned height, std::size_t payloadBytes)
{
	std::vector<std::uint8_t> bytes { 0x13, 0xAB, 0xA1, 0x5C };
	bytes.push_back(static_cast<std::uint8_t>(blockWidth));
	bytes.push_back(static_cast<std::uint8_t>(blockHeight));
	bytes.push_back(1);
	for (const unsigned value : { width, height, 1u }) {
		bytes.push_back(static_cast<std::uint8_t>(value & 0xFF));
		bytes.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFF));
		bytes.push_back(static_cast<std::uint8_t>((value >> 16) & 0xFF));
	}
	bytes.resize(bytes.size() + payloadBytes, 0);
	return bytes;
}

} // namespace
TEST_CASE("Block layouts are one table for every consumer", "[formats][block]")
{
	using namespace Euph::Media::Image;

	// The historical S3TC ids and the BCn names are the same formats, not neighbours.
	CHECK(Format::B_BC1 == Format::B_DXT1);
	CHECK(Format::B_BC2 == Format::B_DXT3);
	CHECK(Format::B_BC3 == Format::B_DXT5);

	CHECK(blockCompressionLayout(Format::B_BC1).byteSize == 8);
	CHECK(blockCompressionLayout(Format::B_BC2).byteSize == 16);
	CHECK(blockCompressionLayout(Format::B_BC4U).byteSize == 8);
	CHECK(blockCompressionLayout(Format::B_BC5U).byteSize == 16);
	CHECK(blockCompressionLayout(Format::B_BC6H_U).byteSize == 16);
	CHECK(blockCompressionLayout(Format::B_BC7U).byteSize == 16);
	CHECK(blockCompressionLayout(Format::B_ETC2_RGB8).byteSize == 8);
	CHECK(blockCompressionLayout(Format::B_ETC2_RGBA8).byteSize == 16);
	CHECK(blockCompressionLayout(Format::B_EAC_R11U).byteSize == 8);
	CHECK(blockCompressionLayout(Format::B_EAC_RG11U).byteSize == 16);

	// Every ASTC block is 16 bytes; only the footprint changes.
	CHECK(blockCompressionLayout(Format::B_ASTC_4x4).byteSize == 16);
	CHECK(blockCompressionLayout(Format::B_ASTC_12x12).blockWidth == 12);
	CHECK(blockCompressionLayout(Format::B_ASTC_12x12).blockHeight == 12);

	// sRGB is a property of the block format, and only where the encoder had to choose it.
	CHECK(isSrgbFormat(Format::B_BC7S));
	CHECK(isSrgbFormat(Format::B_ETC2_SRGB8));
	CHECK(isSrgbFormat(Format::B_ASTC_SRGB_8x8));
	CHECK_FALSE(isSrgbFormat(Format::B_BC7U));
	CHECK_FALSE(isSrgbFormat(Format::RGBA8U));

	CHECK(isBlockCompressed(Format::B_BC1));
	CHECK(isBlockCompressed(Format::B_ASTC_12x12));
	CHECK_FALSE(isBlockCompressed(Format::RGBA8U));
	CHECK_FALSE(isBlockCompressed(Format::DEPTH24_STENCIL8));
}

TEST_CASE("Compressed level sizes round partial blocks up", "[formats][block]")
{
	using namespace Euph::Media::Image;

	// A full 4x4 BC1 image is exactly one block.
	CHECK(compressedLevelByteSize(Format::B_BC1, 4, 4) == 8);
	// 8x8 is 2x2 blocks.
	CHECK(compressedLevelByteSize(Format::B_BC1, 8, 8) == 32);
	// A 1x1 image still costs a whole block - the rounding that shifts a mip chain if missed.
	CHECK(compressedLevelByteSize(Format::B_BC1, 1, 1) == 8);
	CHECK(compressedLevelByteSize(Format::B_BC7U, 5, 3) == 2 * 1 * 16);
	// ASTC 6x6 over 12x12 is 2x2 blocks.
	CHECK(compressedLevelByteSize(Format::B_ASTC_6x6, 12, 12) == 4 * 16);
	// Non-block formats have no block size at all.
	CHECK(compressedLevelByteSize(Format::RGBA8U, 8, 8) == 0);
}

TEST_CASE("A legacy DXT1 DDS decodes to BC1", "[dds][block]")
{
	using namespace Euph::Media::Image;

	DdsSpec spec;
	spec.width = 8;
	spec.height = 8;
	spec.fourCC = fourCC('D', 'X', 'T', '1');
	Euph::Io::MemoryDevice device(Elv::Io::Mode::READ_WRITE);
	fillDevice(device, buildDds(spec, 32));

	const DDS::ImageInfo info = DDS::inspect(device);
	CHECK(info.format == Format::B_BC1);
	CHECK(info.width == 8);
	CHECK_FALSE(info.hasDx10Header);
	CHECK(info.surfaceCount() == 1);

	DecodeTarget target;
	REQUIRE(device.seek(0, Elv::Io::SeekOrigin::SET) == 0);
	DDS::decode(device, target);
	REQUIRE(target.getFrames().size() == 1);
	CHECK(target.getFormat() == Format::B_BC1);
	CHECK(target.getFrame(0).data.size() == 32);
	CHECK(target.getFrame(0).width == 8);
}
TEST_CASE("A DX10 header names formats the legacy header cannot", "[dds][block]")
{
	using namespace Euph::Media::Image;

	DdsSpec spec;
	spec.width = 4;
	spec.height = 4;
	spec.fourCC = fourCC('D', 'X', '1', '0');
	spec.dxgiFormat = 98; // BC7_UNORM
	spec.mipCount = 3;
	Euph::Io::MemoryDevice device(Elv::Io::Mode::READ_WRITE);
	// 4x4 (one block) + 2x2 (one) + 1x1 (one), 16 bytes each.
	fillDevice(device, buildDds(spec, 48));

	const DDS::ImageInfo info = DDS::inspect(device);
	CHECK(info.format == Format::B_BC7U);
	CHECK(info.hasDx10Header);
	CHECK(info.dxgiFormat == 98);
	CHECK(info.mipCount == 3);
	CHECK(info.surfaceCount() == 3);

	DecodeTarget target;
	REQUIRE(device.seek(0, Elv::Io::SeekOrigin::SET) == 0);
	DDS::decode(device, target);
	REQUIRE(target.getFrames().size() == 3);
	CHECK(target.getFrame(0).width == 4);
	CHECK(target.getFrame(1).width == 2);
	CHECK(target.getFrame(2).width == 1);
	// Every level of a partial-block chain is still a full block.
	CHECK(target.getFrame(2).data.size() == 16);
}

TEST_CASE("DX10 arrays and cubemaps multiply the surface count", "[dds][block]")
{
	using namespace Euph::Media::Image;

	DdsSpec array;
	array.width = 4;
	array.height = 4;
	array.fourCC = fourCC('D', 'X', '1', '0');
	array.dxgiFormat = 99; // BC7_UNORM_SRGB
	array.arraySize = 3;
	Euph::Io::MemoryDevice device(Elv::Io::Mode::READ_WRITE);
	fillDevice(device, buildDds(array, 3 * 16));
	const DDS::ImageInfo arrayInfo = DDS::inspect(device);
	CHECK(arrayInfo.arraySize == 3);
	CHECK(arrayInfo.surfaceCount() == 3);
	CHECK(arrayInfo.format == Format::B_BC7S);

	DecodeTarget target;
	REQUIRE(device.seek(0, Elv::Io::SeekOrigin::SET) == 0);
	DDS::decode(device, target);
	CHECK(target.getFrames().size() == 3);

	DdsSpec cube;
	cube.width = 8;
	cube.height = 8;
	cube.fourCC = fourCC('D', 'X', '1', '0');
	cube.dxgiFormat = 71; // BC1_UNORM
	cube.dimension = 4;	  // D3D10_RESOURCE_DIMENSION_TEXTURECUBE
	Euph::Io::MemoryDevice cubeDevice(Elv::Io::Mode::READ_WRITE);
	fillDevice(cubeDevice, buildDds(cube, 6 * 32));
	const DDS::ImageInfo cubeInfo = DDS::inspect(cubeDevice);
	CHECK(cubeInfo.cubemap);
	CHECK(cubeInfo.faceCount == 6);
	CHECK(cubeInfo.surfaceCount() == 6);
}

TEST_CASE("A legacy header can describe a direct-colour surface", "[dds]")
{
	using namespace Euph::Media::Image;

	DdsSpec spec;
	spec.width = 4;
	spec.height = 4;
	spec.fourCC = 0;
	spec.rgbBits = 32;
	spec.rMask = 0x00FF0000;
	spec.gMask = 0x0000FF00;
	spec.bMask = 0x000000FF;
	spec.aMask = 0xFF000000;
	Euph::Io::MemoryDevice device(Elv::Io::Mode::READ_WRITE);
	fillDevice(device, buildDds(spec, 4 * 4 * 4));

	const DDS::ImageInfo info = DDS::inspect(device);
	CHECK(info.format == Format::BGRA8U);
	CHECK(info.surfaceCount() == 1);

	DecodeTarget target;
	REQUIRE(device.seek(0, Elv::Io::SeekOrigin::SET) == 0);
	DDS::decode(device, target);
	REQUIRE(target.getFrames().size() == 1);
	CHECK(target.getFrame(0).data.size() == 64);
}

TEST_CASE("Broken DDS files are refused before they allocate", "[dds][block]")
{
	using namespace Euph::Media::Image;

	// Unknown DXGI id.
	{
		DdsSpec spec;
		spec.fourCC = fourCC('D', 'X', '1', '0');
		spec.dxgiFormat = 1; // R32G32B32A32_TYPELESS: not something this reader stores
		Euph::Io::MemoryDevice device(Elv::Io::Mode::READ_WRITE);
		fillDevice(device, buildDds(spec, 16));
		CHECK_THROWS(DDS::inspect(device));
	}
	// Declared surfaces longer than the file.
	{
		DdsSpec spec;
		spec.width = 16;
		spec.height = 16;
		spec.fourCC = fourCC('D', 'X', 'T', '5');
		Euph::Io::MemoryDevice device(Elv::Io::Mode::READ_WRITE);
		fillDevice(device, buildDds(spec, 16)); // needs 16 blocks, has one
		CHECK_THROWS(DDS::inspect(device));
	}
	// Wrong magic.
	{
		Euph::Io::MemoryDevice device(Elv::Io::Mode::READ_WRITE);
		fillDevice(device, std::vector<std::uint8_t>(200, 0));
		CHECK_THROWS(DDS::inspect(device));
	}
	// A cubemap whose faces are not square.
	{
		DdsSpec spec;
		spec.width = 8;
		spec.height = 4;
		spec.fourCC = fourCC('D', 'X', '1', '0');
		spec.dxgiFormat = 71;
		spec.dimension = 4;
		Euph::Io::MemoryDevice device(Elv::Io::Mode::READ_WRITE);
		fillDevice(device, buildDds(spec, 6 * 16));
		CHECK_THROWS(DDS::inspect(device));
	}
}
TEST_CASE("PKM version 1 carries a single ETC1 level", "[pkm][block]")
{
	using namespace Euph::Media::Image;

	// 8x8 ETC1 is 2x2 blocks of 8 bytes.
	Euph::Io::MemoryDevice device(Elv::Io::Mode::READ_WRITE);
	fillDevice(device, buildPkm('1', 0, 8, 8, 32));

	const PKM::ImageInfo info = PKM::inspect(device);
	CHECK(info.format == Format::B_ETC1_RGB8);
	CHECK(info.width == 8);
	CHECK(info.mipCount == 1);
	CHECK_FALSE(info.version2);

	DecodeTarget target;
	REQUIRE(device.seek(0, Elv::Io::SeekOrigin::SET) == 0);
	PKM::decode(device, target);
	REQUIRE(target.getFrames().size() == 1);
	CHECK(target.getFormat() == Format::B_ETC1_RGB8);
	CHECK(target.getFrame(0).data.size() == 32);
}

TEST_CASE("PKM version 2 walks its per-level table", "[pkm][block]")
{
	using namespace Euph::Media::Image;

	// Two levels of ETC2 RGB8 (8 bytes per block): 8x8 is 4 blocks, 4x4 is one.
	Euph::Io::MemoryDevice device(Elv::Io::Mode::READ_WRITE);
	BeMemoryStream stream(device);
	stream << std::array<char, 6>{ 'P', 'K', 'M', ' ', '2', '0' }
		   << std::uint16_t{ 2 } // ETC2 RGB
		   << std::uint16_t{ 8 } // base width
		   << std::uint16_t{ 8 } // base height
		   << std::uint16_t{ 8 } // level 0 width
		   << std::uint16_t{ 8 } // level 0 height
		   << std::array<std::uint8_t, 32>{}
		   << std::uint16_t{ 4 }
		   << std::uint16_t{ 4 }
		   << std::array<std::uint8_t, 8>{};
	REQUIRE(device.seek(0, Elv::Io::SeekOrigin::SET) == 0);

	const PKM::ImageInfo info = PKM::inspect(device);
	CHECK(info.format == Format::B_ETC2_RGB8);
	CHECK(info.version2);
	CHECK(info.mipCount == 2);

	DecodeTarget target;
	REQUIRE(device.seek(0, Elv::Io::SeekOrigin::SET) == 0);
	PKM::decode(device, target);
	REQUIRE(target.getFrames().size() == 2);
	CHECK(target.getFrame(0).data.size() == 32);
	CHECK(target.getFrame(1).width == 4);
	CHECK(target.getFrame(1).data.size() == 8);
}

TEST_CASE("Broken PKM files are refused", "[pkm][block]")
{
	using namespace Euph::Media::Image;

	{ // Unknown codec id.
		Euph::Io::MemoryDevice device(Elv::Io::Mode::READ_WRITE);
		fillDevice(device, buildPkm('1', 99, 4, 4, 8));
		CHECK_THROWS(PKM::inspect(device));
	}
	{ // Unknown version.
		Euph::Io::MemoryDevice device(Elv::Io::Mode::READ_WRITE);
		fillDevice(device, buildPkm('3', 0, 4, 4, 8));
		CHECK_THROWS(PKM::inspect(device));
	}
	{ // Truncated single level.
		Euph::Io::MemoryDevice device(Elv::Io::Mode::READ_WRITE);
		fillDevice(device, buildPkm('1', 0, 16, 16, 8));
		CHECK_THROWS(PKM::inspect(device));
	}
}

TEST_CASE("A .astc header names its own block footprint", "[astc][block]")
{
	using namespace Euph::Media::Image;

	// 12x12 image with a 6x6 footprint: 2x2 blocks of 16 bytes.
	Euph::Io::MemoryDevice device(Elv::Io::Mode::READ_WRITE);
	fillDevice(device, buildAstc(6, 6, 12, 12, 64));

	const ASTC::ImageInfo info = ASTC::inspect(device);
	CHECK(info.format == Format::B_ASTC_6x6);
	CHECK(info.blockWidth == 6);
	CHECK(info.blockHeight == 6);
	CHECK(info.width == 12);

	DecodeTarget target;
	REQUIRE(device.seek(0, Elv::Io::SeekOrigin::SET) == 0);
	ASTC::decode(device, target);
	REQUIRE(target.getFrames().size() == 1);
	CHECK(target.getFormat() == Format::B_ASTC_6x6);
	CHECK(target.getFrame(0).data.size() == 64);

	// The block stream does not record sRGB, so the caller decides.
	DecodeTarget srgb;
	REQUIRE(device.seek(0, Elv::Io::SeekOrigin::SET) == 0);
	ASTC::decode(device, srgb, true);
	CHECK(srgb.getFormat() == Format::B_ASTC_SRGB_6x6);
}

TEST_CASE("Only the fourteen ASTC footprints are accepted", "[astc][block]")
{
	using namespace Euph::Media::Image;

	CHECK(ASTC::formatFromFootprint(4, 4, false) == Format::B_ASTC_4x4);
	CHECK(ASTC::formatFromFootprint(12, 12, false) == Format::B_ASTC_12x12);
	CHECK(ASTC::formatFromFootprint(8, 8, true) == Format::B_ASTC_SRGB_8x8);
	CHECK(ASTC::formatFromFootprint(7, 7, false) == Format::INVALID);
	CHECK(ASTC::formatFromFootprint(4, 5, false) == Format::INVALID); // legal only as 5x4

	Euph::Io::MemoryDevice device(Elv::Io::Mode::READ_WRITE);
	fillDevice(device, buildAstc(7, 7, 14, 14, 4 * 16));
	CHECK_THROWS(ASTC::inspect(device));
}

TEST_CASE("A truncated .astc file is refused", "[astc][block]")
{
	using namespace Euph::Media::Image;

	Euph::Io::MemoryDevice device(Elv::Io::Mode::READ_WRITE);
	fillDevice(device, buildAstc(4, 4, 8, 8, 16)); // needs 4 blocks, holds one
	CHECK_THROWS(ASTC::inspect(device));
}
