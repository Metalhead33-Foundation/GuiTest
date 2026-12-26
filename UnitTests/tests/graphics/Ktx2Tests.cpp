/**
 * @file Ktx2Tests.cpp
 * @brief The KTX 2.0 container reader: header/DFD/KVD validation, level layout, supercompression.
 */
#include <catch2/catch_test_macros.hpp>
#include <Elvavena/Io/ElvDataStream.hpp>
#include <Euphemy/Io/EuphMemoryDevice.hpp>
#include <Euphemy/Io/EuphZstd.hpp>
#include <Euphemy/Media/Image/EuphKTX2.hpp>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <vector>

namespace {

using Euph::Media::Image::Format;
using LeMemoryStream = Elv::Io::DataStream<Elv::Util::Endian::Little, Euph::Io::MemoryDevice>;

void fillDevice(Euph::Io::MemoryDevice& device, const std::vector<std::uint8_t>& bytes)
{
	if (!bytes.empty())
		REQUIRE(device.write(bytes.data(), 1, bytes.size()) == bytes.size());
	REQUIRE(device.seek(0, Elv::Io::SeekOrigin::SET) == 0);
}

std::vector<std::uint8_t> toUint8Vec(const std::vector<std::byte>& bytes)
{
	std::vector<std::uint8_t> out(bytes.size());
	if (!bytes.empty())
		std::memcpy(out.data(), bytes.data(), bytes.size());
	return out;
}

std::vector<std::uint8_t> makeDfd(std::uint8_t colorModel = 1)
{
	Euph::Io::MemoryDevice dev(Elv::Io::Mode::READ_WRITE);
	LeMemoryStream stream(dev);
	stream << std::uint32_t{ 44 } // total DFD size
		   << std::uint32_t{ 0 }  // basic block: vendor 0, type 0
		   << std::uint32_t{ (40u << 16) | 2u }
		   << colorModel
		   << std::uint8_t{ 1 } // colorPrimaries
		   << std::uint8_t{ 0 } // transferFunction
		   << std::uint8_t{ 0 } // flags
		   << std::array<std::uint8_t, 4>{}  // texelBlockDimension
		   << std::array<std::uint8_t, 8>{}  // bytesPlane
		   << std::array<std::uint8_t, 16>{}; // one sample
	REQUIRE(dev.size() == 44);
	return toUint8Vec(dev.getBuffer());
}

std::vector<std::uint8_t> makeKvd(const std::string& orientation, const std::string& swizzle)
{
	Euph::Io::MemoryDevice dev(Elv::Io::Mode::READ_WRITE);
	LeMemoryStream stream(dev);
	auto add = [&dev, &stream](const std::string& key, const std::string& value) {
		const std::size_t length = key.size() + 1 + value.size();
		stream << static_cast<std::uint32_t>(length)
			   << std::as_bytes(std::span<const char>(key.data(), key.size()))
			   << std::uint8_t{ 0 }
			   << std::as_bytes(std::span<const char>(value.data(), value.size()));
		while ((dev.size() - 4) % 4 != 0)
			stream << std::uint8_t{ 0 };
	};
	if (!orientation.empty())
		add("KTXorientation", orientation);
	if (!swizzle.empty())
		add("KTXswizzle", swizzle);
	return toUint8Vec(dev.getBuffer());
}

std::vector<std::uint8_t> zstdCompress(const std::vector<std::uint8_t>& raw)
{
	Euph::Io::MemoryDevice device(Elv::Io::Mode::READ_WRITE);
	{
		Euph::Io::ZstdCompressor compressor(&device);
		if (!raw.empty())
			REQUIRE(compressor.write(raw.data(), 1, raw.size()) == raw.size());
	}
	std::vector<std::uint8_t> bytes(device.size());
	REQUIRE(device.seek(0, Elv::Io::SeekOrigin::SET) == 0);
	REQUIRE(device.read(bytes.data(), 1, bytes.size()) == bytes.size());
	return bytes;
}

struct LevelSpec {
	std::vector<std::uint8_t> bytes;
	std::uint32_t uncompressed = 0;
};

struct KtxSpec {
	std::uint32_t vkFormat = 37; // R8G8B8A8_UNORM
	std::uint32_t typeSize = 1;
	std::uint32_t width = 4;
	std::uint32_t height = 4;
	std::uint32_t depth = 0;
	std::uint32_t layerCount = 0;
	std::uint32_t faceCount = 1;
	std::uint32_t levelCount = 0;
	std::uint32_t scheme = 0;
	std::uint8_t colorModel = 1;
	std::string orientation;
	std::string swizzle;
	std::vector<LevelSpec> levels;
};

std::vector<std::uint8_t> buildKtx2(const KtxSpec& spec)
{
	const std::uint32_t levelCount = spec.levelCount != 0
		? spec.levelCount : static_cast<std::uint32_t>(spec.levels.size());
	const std::vector<std::uint8_t> dfd = makeDfd(spec.colorModel);
	const std::vector<std::uint8_t> kvd = makeKvd(spec.orientation, spec.swizzle);
	const std::uint32_t dfdOffset = 80u + levelCount * 24u;
	const std::uint32_t kvdOffset = dfdOffset + static_cast<std::uint32_t>(dfd.size());
	const std::uint32_t dataOffset = kvdOffset + static_cast<std::uint32_t>(kvd.size());

	Euph::Io::MemoryDevice dev(Elv::Io::Mode::READ_WRITE);
	LeMemoryStream stream(dev);
	stream << std::array<std::uint8_t, 12>{
				0xAB, 0x4B, 0x54, 0x58, 0x20, 0x32, 0x30, 0xBB, 0x0D, 0x0A, 0x1A, 0x0A }
		   << spec.vkFormat
		   << spec.typeSize
		   << spec.width
		   << spec.height
		   << spec.depth
		   << spec.layerCount
		   << spec.faceCount
		   << levelCount
		   << spec.scheme
		   << dfdOffset
		   << static_cast<std::uint32_t>(dfd.size())
		   << (kvd.size() ? kvdOffset : 0u)
		   << static_cast<std::uint32_t>(kvd.size())
		   << std::uint64_t{ 0 }
		   << std::uint64_t{ 0 };

	std::size_t cursor = dataOffset;
	for (std::uint32_t mip = 0; mip < levelCount; ++mip) {
		const LevelSpec& level = mip < spec.levels.size() ? spec.levels[mip] : LevelSpec {};
		stream << static_cast<std::uint64_t>(cursor)
			   << static_cast<std::uint64_t>(level.bytes.size())
			   << static_cast<std::uint64_t>(level.uncompressed);
		cursor += level.bytes.size();
	}
	stream << std::as_bytes(std::span<const std::uint8_t>(dfd.data(), dfd.size()));
	stream << std::as_bytes(std::span<const std::uint8_t>(kvd.data(), kvd.size()));
	for (std::uint32_t mip = 0; mip < levelCount; ++mip) {
		const LevelSpec& level = mip < spec.levels.size() ? spec.levels[mip] : LevelSpec {};
		if (!level.bytes.empty())
			stream << std::as_bytes(std::span<const std::uint8_t>(level.bytes.data(), level.bytes.size()));
	}
	return toUint8Vec(dev.getBuffer());
}

std::vector<std::uint8_t> patternRgba8(unsigned width, unsigned height, unsigned seed = 0)
{
	std::vector<std::uint8_t> bytes;
	bytes.reserve(width * height * 4);
	for (unsigned y = 0; y < height; ++y) {
		for (unsigned x = 0; x < width; ++x) {
			bytes.push_back(static_cast<std::uint8_t>((x * 17 + seed) & 255));
			bytes.push_back(static_cast<std::uint8_t>((y * 23) & 255));
			bytes.push_back(static_cast<std::uint8_t>(((x + y) * 11) & 255));
			bytes.push_back(255);
		}
	}
	return bytes;
}

} // namespace

TEST_CASE("Vulkan format ids map onto the Euphemy block table", "[ktx2][block]")
{
	using namespace Euph::Media::Image;
	CHECK(KTX2::formatFromVkFormat(37) == Format::RGBA8U);
	CHECK(KTX2::formatFromVkFormat(43) == Format::RGBA8U);
	CHECK(KTX2::formatFromVkFormat(145) == Format::B_BC7U);
	CHECK(KTX2::formatFromVkFormat(146) == Format::B_BC7S);
	CHECK(KTX2::formatFromVkFormat(147) == Format::B_ETC2_RGB8);
	CHECK(KTX2::formatFromVkFormat(152) == Format::B_ETC2_SRGB8A8);
	CHECK(KTX2::formatFromVkFormat(184) == Format::B_ASTC_SRGB_12x12);
	CHECK(KTX2::formatFromVkFormat(0) == Format::INVALID);
	CHECK(KTX2::formatFromVkFormat(999) == Format::INVALID);
}

TEST_CASE("A KTX2 uncompressed mip chain decodes in level order", "[ktx2][block]")
{
	using namespace Euph::Media::Image;
	KtxSpec spec;
	spec.width = 8;
	spec.height = 8;
	spec.levels = {
		{ patternRgba8(8, 8, 1), 256 },
		{ patternRgba8(4, 4, 2), 64 },
	};
	Euph::Io::MemoryDevice device(Elv::Io::Mode::READ_WRITE);
	fillDevice(device, buildKtx2(spec));

	const KTX2::ImageInfo info = KTX2::inspect(device);
	CHECK(info.format == Format::RGBA8U);
	CHECK(info.width == 8);
	CHECK(info.height == 8);
	CHECK(info.mipCount == 2);
	CHECK(info.arraySize == 1);
	CHECK(info.faceCount == 1);
	CHECK(info.surfaceCount() == 2);

	DecodeTarget target;
	REQUIRE(device.seek(0, Elv::Io::SeekOrigin::SET) == 0);
	KTX2::decode(device, target);
	REQUIRE(target.getFrames().size() == 2);
	CHECK(target.getFormat() == Format::RGBA8U);
	CHECK(target.getFrame(0).width == 8);
	CHECK(target.getFrame(0).data.size() == 256);
	CHECK(target.getFrame(1).width == 4);
	CHECK(target.getFrame(1).data.size() == 64);
	const std::vector<std::uint8_t> level0 = patternRgba8(8, 8, 1);
	CHECK(std::equal(target.getFrame(0).data.begin(), target.getFrame(0).data.end(),
					 reinterpret_cast<const std::byte*>(level0.data()),
					 reinterpret_cast<const std::byte*>(level0.data() + level0.size())));
}

TEST_CASE("A KTX2 block-compressed mip chain keeps block payloads", "[ktx2][block]")
{
	using namespace Euph::Media::Image;
	KtxSpec spec;
	spec.vkFormat = 145; // BC7_UNORM
	spec.width = 8;
	spec.height = 8;
	spec.levels = {
		{ std::vector<std::uint8_t>(64, 0x11), 64 },
		{ std::vector<std::uint8_t>(16, 0x22), 16 },
	};
	Euph::Io::MemoryDevice device(Elv::Io::Mode::READ_WRITE);
	fillDevice(device, buildKtx2(spec));
	const KTX2::ImageInfo info = KTX2::inspect(device);
	CHECK(info.format == Format::B_BC7U);
	CHECK(info.mipCount == 2);

	DecodeTarget target;
	REQUIRE(device.seek(0, Elv::Io::SeekOrigin::SET) == 0);
	KTX2::decode(device, target);
	REQUIRE(target.getFrames().size() == 2);
	CHECK(target.getFormat() == Format::B_BC7U);
	CHECK(target.getFrame(0).data.size() == 64);
	CHECK(target.getFrame(0).data[0] == std::byte(0x11));
	CHECK(target.getFrame(1).width == 4);
	CHECK(target.getFrame(1).data.size() == 16);
	CHECK(target.getFrame(1).data[0] == std::byte(0x22));
}

TEST_CASE("KTX2 arrays and cubemaps emit one frame per slice and face", "[ktx2][block]")
{
	using namespace Euph::Media::Image;
	KtxSpec array;
	array.vkFormat = 131; // BC1_RGB_UNORM
	array.width = 4;
	array.height = 4;
	array.layerCount = 2;
	std::vector<std::uint8_t> arrayBytes(16);
	for (std::size_t i = 0; i < 8; ++i)
		arrayBytes[i] = 0xAA;
	for (std::size_t i = 8; i < 16; ++i)
		arrayBytes[i] = 0xBB;
	array.levels = { { arrayBytes, 16 } };
	Euph::Io::MemoryDevice arrayDevice(Elv::Io::Mode::READ_WRITE);
	fillDevice(arrayDevice, buildKtx2(array));
	const KTX2::ImageInfo arrayInfo = KTX2::inspect(arrayDevice);
	CHECK(arrayInfo.arraySize == 2);
	CHECK(arrayInfo.surfaceCount() == 2);
	DecodeTarget arrayTarget;
	REQUIRE(arrayDevice.seek(0, Elv::Io::SeekOrigin::SET) == 0);
	KTX2::decode(arrayDevice, arrayTarget);
	REQUIRE(arrayTarget.getFrames().size() == 2);
	CHECK(arrayTarget.getFrame(0).data[0] == std::byte(0xAA));
	CHECK(arrayTarget.getFrame(1).data[0] == std::byte(0xBB));

	KtxSpec cube;
	cube.vkFormat = 131;
	cube.width = 4;
	cube.height = 4;
	cube.faceCount = 6;
	std::vector<std::uint8_t> cubeBytes;
	for (std::uint8_t face = 1; face <= 6; ++face)
		cubeBytes.insert(cubeBytes.end(), 8, face);
	cube.levels = { { cubeBytes, 48 } };
	Euph::Io::MemoryDevice cubeDevice(Elv::Io::Mode::READ_WRITE);
	fillDevice(cubeDevice, buildKtx2(cube));
	const KTX2::ImageInfo cubeInfo = KTX2::inspect(cubeDevice);
	CHECK(cubeInfo.cubemap);
	CHECK(cubeInfo.faceCount == 6);
	CHECK(cubeInfo.surfaceCount() == 6);
	DecodeTarget cubeTarget;
	REQUIRE(cubeDevice.seek(0, Elv::Io::SeekOrigin::SET) == 0);
	KTX2::decode(cubeDevice, cubeTarget);
	REQUIRE(cubeTarget.getFrames().size() == 6);
	for (std::uint8_t face = 0; face < 6; ++face)
		CHECK(cubeTarget.getFrame(face).data[0] == std::byte(face + 1));
}

TEST_CASE("An uncompressed KTX2 volume emits its depth slices", "[ktx2][block]")
{
	using namespace Euph::Media::Image;
	KtxSpec spec;
	spec.width = 4;
	spec.height = 4;
	spec.depth = 2;
	std::vector<std::uint8_t> raw = patternRgba8(4, 4, 0);
	const std::vector<std::uint8_t> second = patternRgba8(4, 4, 7);
	raw.insert(raw.end(), second.begin(), second.end());
	spec.levels = { { raw, static_cast<std::uint32_t>(raw.size()) } };
	Euph::Io::MemoryDevice device(Elv::Io::Mode::READ_WRITE);
	fillDevice(device, buildKtx2(spec));
	const KTX2::ImageInfo info = KTX2::inspect(device);
	CHECK(info.volume);
	CHECK(info.depth == 2);
	CHECK(info.surfaceCount() == 2);
	DecodeTarget target;
	REQUIRE(device.seek(0, Elv::Io::SeekOrigin::SET) == 0);
	KTX2::decode(device, target);
	REQUIRE(target.getFrames().size() == 2);
	CHECK(target.getFrame(0).data.size() == 64);
	CHECK(target.getFrame(0).data[0] == std::byte(raw[0]));
	CHECK(target.getFrame(1).data[0] == std::byte(second[0]));
}

TEST_CASE("A Zstandard-supercompressed KTX2 level is decompressed", "[ktx2][block]")
{
	using namespace Euph::Media::Image;
	const std::vector<std::uint8_t> raw = patternRgba8(8, 8);
	KtxSpec spec;
	spec.width = 8;
	spec.height = 8;
	spec.scheme = 2;
	spec.levels = { { zstdCompress(raw), static_cast<std::uint32_t>(raw.size()) } };
	Euph::Io::MemoryDevice device(Elv::Io::Mode::READ_WRITE);
	fillDevice(device, buildKtx2(spec));
	const KTX2::ImageInfo info = KTX2::inspect(device);
	CHECK(info.supercompressionScheme == 2);
	CHECK(info.surfaceCount() == 1);

	DecodeTarget target;
	REQUIRE(device.seek(0, Elv::Io::SeekOrigin::SET) == 0);
	KTX2::decode(device, target);
	REQUIRE(target.getFrames().size() == 1);
	CHECK(target.getFrame(0).data.size() == raw.size());
	CHECK(std::equal(target.getFrame(0).data.begin(), target.getFrame(0).data.end(),
					 reinterpret_cast<const std::byte*>(raw.data()),
					 reinterpret_cast<const std::byte*>(raw.data() + raw.size())));
}

TEST_CASE("A ZLIB-supercompressed KTX2 level is decompressed", "[ktx2][block]")
{
	using namespace Euph::Media::Image;
	const std::vector<std::uint8_t> raw = patternRgba8(8, 8);
	const std::vector<std::uint8_t> compressed {
		0x78,0xDA,0x05,0xC1,0xA1,0x8E,0xC4,0x20,0x14,0x40,0xD1,0xE7,0x47,0x61,0x8A,0x2E,
		0xBA,0xC1,0x20,0xEA,0x09,0x48,0x24,0x09,0x02,0x47,0x82,0xAC,0x41,0x90,0xFA,0x51,
		0x98,0xF1,0xEB,0xF8,0xD2,0xBB,0xE7,0x88,0x08,0x4A,0x3E,0x18,0x39,0x70,0x72,0x12,
		0xE4,0x22,0xCB,0x4D,0x17,0xCF,0x94,0x84,0xE8,0x0F,0x4A,0x1F,0x18,0x7D,0xE2,0xF4,
		0x45,0xD0,0x37,0x59,0x7B,0xBA,0x4E,0x4C,0x5D,0x10,0x7B,0xA0,0xEC,0x89,0xB1,0x17,
		0xCE,0xDE,0x04,0xEB,0xC9,0x36,0xD1,0x6D,0x61,0xDA,0x86,0xC4,0x13,0x15,0x2F,0x4C,
		0xBC,0x71,0xD1,0x13,0x62,0x22,0xC7,0x42,0x8F,0x8D,0x19,0x1F,0xA4,0x5E,0xA8,0x7A,
		0x63,0xAA,0xC7,0xD5,0x44,0xA8,0x85,0x5C,0x1B,0xBD,0x3E,0xCC,0xFA,0x22,0xE3,0x46,
		0x0D,0x8F,0x19,0x09,0x37,0x0A,0x61,0x34,0xF2,0x78,0xE8,0xE3,0x65,0x8E,0x2F,0xB2,
		0x3C,0x6A,0x25,0xCC,0x2A,0xB8,0xD5,0x08,0xEB,0x21,0xAF,0x97,0xBE,0xBE,0xCC,0xF5,
		0x43,0x76,0x42,0xED,0x82,0xD9,0x0D,0xB7,0x1F,0xC2,0x7E,0xC9,0xFB,0x4B,0xDF,0x3F,
		0xE6,0xFE,0xE3,0x1F,0xCF,0x2C,0x76,0x01
	};
	KtxSpec spec;
	spec.width = 8;
	spec.height = 8;
	spec.scheme = 3;
	spec.levels = { { compressed, static_cast<std::uint32_t>(raw.size()) } };
	Euph::Io::MemoryDevice device(Elv::Io::Mode::READ_WRITE);
	fillDevice(device, buildKtx2(spec));
	const KTX2::ImageInfo info = KTX2::inspect(device);
	CHECK(info.supercompressionScheme == 3);
	DecodeTarget target;
	REQUIRE(device.seek(0, Elv::Io::SeekOrigin::SET) == 0);
	KTX2::decode(device, target);
	REQUIRE(target.getFrames().size() == 1);
	CHECK(target.getFrame(0).data.size() == raw.size());
	CHECK(std::equal(target.getFrame(0).data.begin(), target.getFrame(0).data.end(),
					 reinterpret_cast<const std::byte*>(raw.data()),
					 reinterpret_cast<const std::byte*>(raw.data() + raw.size())));
}

TEST_CASE("Malformed and out-of-scope KTX2 files are refused by inspect", "[ktx2][block]")
{
	using namespace Euph::Media::Image;
	auto expectRefused = [](KtxSpec spec) {
		Euph::Io::MemoryDevice device(Elv::Io::Mode::READ_WRITE);
		fillDevice(device, buildKtx2(spec));
		CHECK_THROWS(KTX2::inspect(device));
	};

	{
		Euph::Io::MemoryDevice device(Elv::Io::Mode::READ_WRITE);
		fillDevice(device, std::vector<std::uint8_t>(200, 0));
		CHECK_THROWS(KTX2::inspect(device));
	}
	{
		Euph::Io::MemoryDevice device(Elv::Io::Mode::READ_WRITE);
		fillDevice(device, std::vector<std::uint8_t>(40, 0));
		CHECK_THROWS(KTX2::inspect(device));
	}
	{	// BasisLZ scheme.
		KtxSpec spec;
		spec.scheme = 1;
		spec.levels = { { std::vector<std::uint8_t>(64, 0), 64 } };
		expectRefused(spec);
	}
	{	// Basis Universal DFD with no vkFormat.
		KtxSpec spec;
		spec.vkFormat = 0;
		spec.colorModel = 163;
		spec.levels = { { std::vector<std::uint8_t>(64, 0), 64 } };
		expectRefused(spec);
	}
	{	// Unknown vkFormat.
		KtxSpec spec;
		spec.vkFormat = 999;
		spec.levels = { { std::vector<std::uint8_t>(64, 0), 64 } };
		expectRefused(spec);
	}
	{	// 3D block-compressed texture.
		KtxSpec spec;
		spec.vkFormat = 145;
		spec.depth = 2;
		spec.levels = { { std::vector<std::uint8_t>(32, 0), 32 } };
		expectRefused(spec);
	}
	{	// Level length disagrees with the format.
		KtxSpec spec;
		spec.width = 8;
		spec.height = 8;
		spec.levels = { { std::vector<std::uint8_t>(64, 0), 64 } };
		expectRefused(spec);
	}
	{	// Non-default orientation and swizzle are refused rather than ignored.
		KtxSpec spec;
		spec.orientation = "ru";
		spec.levels = { { std::vector<std::uint8_t>(64, 0), 64 } };
		expectRefused(spec);
	}
	{
		KtxSpec spec;
		spec.swizzle = "bgra";
		spec.levels = { { std::vector<std::uint8_t>(64, 0), 64 } };
		expectRefused(spec);
	}
	{	// A truncated payload is rejected before anything allocates.
		KtxSpec spec;
		spec.width = 8;
		spec.height = 8;
		spec.levels = { { std::vector<std::uint8_t>(256, 0), 256 } };
		std::vector<std::uint8_t> bytes = buildKtx2(spec);
		bytes.resize(bytes.size() - 100);
		Euph::Io::MemoryDevice device(Elv::Io::Mode::READ_WRITE);
		fillDevice(device, bytes);
		CHECK_THROWS(KTX2::inspect(device));
	}
	{	// typeSize zero.
		KtxSpec spec;
		spec.typeSize = 0;
		spec.levels = { { std::vector<std::uint8_t>(64, 0), 64 } };
		expectRefused(spec);
	}
	{	// Too many mip levels for the base extents.
		KtxSpec spec;
		spec.levelCount = 5;
		spec.levels = { { std::vector<std::uint8_t>(64, 0), 64 } };
		expectRefused(spec);
	}
}

