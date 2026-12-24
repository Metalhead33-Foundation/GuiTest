#include "EuphASTC.hpp"
#include <Elvavena/Io/ElvDataStream.hpp>
#include <algorithm>
#include <array>
#include <stdexcept>
#include <string>

namespace Euph {
namespace Media {
namespace Image {
namespace ASTC {
namespace {

constexpr std::array<char, 4> astcMagic = { '\x13', '\xAB', '\xA1', '\\' };

/**
 * @brief Stream over the container.
 *
 * Every numeric field in a `.astc` header is little-endian and at most 24 bits wide, so the
 * stream's endianness parameter covers the block dimensions and the extents are assembled from
 * the three bytes the stream hands over (there is no portable 24-bit integer to read into).
 */
using Stream = Elv::Io::DataStream<Elv::Util::Endian::Little>;

/** @brief Combines three little-endian bytes into the 24-bit extent they encode. */
constexpr unsigned fromLittleEndian24(const std::array<std::uint8_t, 3>& bytes) {
	return static_cast<unsigned>(bytes[0]) | (static_cast<unsigned>(bytes[1]) << 8) |
		   (static_cast<unsigned>(bytes[2]) << 16);
}

/** @brief The sixteen header bytes, already converted to host values. */
struct RawHeader {
	unsigned blockWidth = 0;
	unsigned blockHeight = 0;
	unsigned blockDepth = 0;
	unsigned width = 0;
	unsigned height = 0;
	unsigned depth = 0;
};

RawHeader readHeader(Elv::Io::Device& iodev) {
	iodev.seek(0, Elv::Io::SeekOrigin::SET);
	Stream stream(iodev);
	RawHeader header;
	std::array<char, 4> magic {};
	stream >> magic;
	if (magic != astcMagic) {
		throw std::runtime_error("ASTC: missing 0x5CA1AB13 magic word");
	}
	std::uint8_t blockWidth = 0;
	std::uint8_t blockHeight = 0;
	std::uint8_t blockDepth = 0;
	stream >> blockWidth >> blockHeight >> blockDepth;
	std::array<std::uint8_t, 3> width {};
	std::array<std::uint8_t, 3> height {};
	std::array<std::uint8_t, 3> depth {};
	stream >> width >> height >> depth;
	header.blockWidth = blockWidth;
	header.blockHeight = blockHeight;
	header.blockDepth = blockDepth;
	header.width = fromLittleEndian24(width);
	header.height = fromLittleEndian24(height);
	header.depth = fromLittleEndian24(depth);
	if (header.blockDepth != 1 || header.depth > 1) {
		throw std::runtime_error("ASTC: 3D block streams are not supported by this reader");
	}
	if (header.width == 0 || header.height == 0) {
		throw std::runtime_error("ASTC: zero extent");
	}
	return header;
}

} // namespace

Format formatFromFootprint(unsigned width, unsigned height, bool srgb) noexcept {
	switch (width) {
		case 4:
			if (height == 4) {
				return srgb ? Format::B_ASTC_SRGB_4x4 : Format::B_ASTC_4x4;
			}
			return Format::INVALID;
		case 5:
			if (height == 4) {
				return srgb ? Format::B_ASTC_SRGB_5x4 : Format::B_ASTC_5x4;
			}
			if (height == 5) {
				return srgb ? Format::B_ASTC_SRGB_5x5 : Format::B_ASTC_5x5;
			}
			return Format::INVALID;
		case 6:
			if (height == 5) {
				return srgb ? Format::B_ASTC_SRGB_6x5 : Format::B_ASTC_6x5;
			}
			if (height == 6) {
				return srgb ? Format::B_ASTC_SRGB_6x6 : Format::B_ASTC_6x6;
			}
			return Format::INVALID;
		case 8:
			if (height == 5) {
				return srgb ? Format::B_ASTC_SRGB_8x5 : Format::B_ASTC_8x5;
			}
			if (height == 6) {
				return srgb ? Format::B_ASTC_SRGB_8x6 : Format::B_ASTC_8x6;
			}
			if (height == 8) {
				return srgb ? Format::B_ASTC_SRGB_8x8 : Format::B_ASTC_8x8;
			}
			return Format::INVALID;
		case 10:
			if (height == 5) {
				return srgb ? Format::B_ASTC_SRGB_10x5 : Format::B_ASTC_10x5;
			}
			if (height == 6) {
				return srgb ? Format::B_ASTC_SRGB_10x6 : Format::B_ASTC_10x6;
			}
			if (height == 8) {
				return srgb ? Format::B_ASTC_SRGB_10x8 : Format::B_ASTC_10x8;
			}
			if (height == 10) {
				return srgb ? Format::B_ASTC_SRGB_10x10 : Format::B_ASTC_10x10;
			}
			return Format::INVALID;
		case 12:
			if (height == 10) {
				return srgb ? Format::B_ASTC_SRGB_12x10 : Format::B_ASTC_12x10;
			}
			if (height == 12) {
				return srgb ? Format::B_ASTC_SRGB_12x12 : Format::B_ASTC_12x12;
			}
			return Format::INVALID;
		default: return Format::INVALID;
	}
}

ImageInfo inspect(Elv::Io::Device& iodev) {
	const RawHeader header = readHeader(iodev);
	ImageInfo info;
	info.blockWidth = header.blockWidth;
	info.blockHeight = header.blockHeight;
	info.width = header.width;
	info.height = header.height;
	info.format = formatFromFootprint(header.blockWidth, header.blockHeight, false);
	if (info.format == Format::INVALID) {
		throw std::runtime_error("ASTC: illegal block footprint " +
								 std::to_string(header.blockWidth) + "x" +
								 std::to_string(header.blockHeight));
	}
	const std::size_t blocks = compressedLevelByteSize(info.format, info.width, info.height);
	if (iodev.size() < info.dataOffset + blocks) {
		throw std::runtime_error("ASTC: " + std::to_string(iodev.size()) +
								 " bytes is less than the headers and blocks need (" +
								 std::to_string(info.dataOffset + blocks) + ")");
	}
	return info;
}

void decode(Elv::Io::Device& iodev, DecodeTarget& destination, bool srgb) {
	const ImageInfo info = inspect(iodev);
	destination.setFormat(srgb ? formatFromFootprint(info.blockWidth, info.blockHeight, true)
							   : info.format);
	destination.setIsAnimated(false);
	const std::size_t blocks = compressedLevelByteSize(info.format, info.width, info.height);
	Frame& frame = destination.addFrame(info.width, info.height);
	frame.data.resize(blocks);
	iodev.seek(static_cast<long>(info.dataOffset), Elv::Io::SeekOrigin::SET);
	Stream stream(iodev);
	std::span<std::byte> data(frame.data);
	stream >> data;
	if (iodev.tell() != static_cast<long>(info.dataOffset + blocks)) {
		throw std::runtime_error("ASTC: short read while loading block data");
	}
	frame.stride = static_cast<unsigned>(
		compressedLevelByteSize(info.format, info.width, 1) / std::max(1u, info.height));
}

}
}
}
}
