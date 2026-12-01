#include "EuphPKM.hpp"
#include <Elvavena/Io/ElvDataStream.hpp>
#include <algorithm>
#include <array>
#include <stdexcept>
#include <string>

namespace Euph {
namespace Media {
namespace Image {
namespace PKM {
namespace {

/** @brief The twelve fixed header bytes, in the order the file stores them. */
struct RawHeader {
	unsigned codec = 0;
	unsigned width = 0;
	unsigned height = 0;
	bool version2 = false;
};

/**
 * @brief Opens a big-endian stream over the device.
 *
 * PKM stores every multi-byte field big-endian, so the stream's endianness parameter is the whole
 * parser: `Elv::Io::DataStream<Elv::Util::Endian::Big> >> uint16_t` reads the field the way the
 * spec means it, without a byte swap at each call site.
 */
using Stream = Elv::Io::DataStream<Elv::Util::Endian::Big>;

/**
 * @brief Reads and validates the fixed part of the header.
 * @param iodev Device positioned anywhere; the function seeks to zero.
 * @return The parsed header.
 * @throws std::runtime_error On any structural problem.
 */
RawHeader readHeader(Elv::Io::Device& iodev) {
	iodev.seek(0, Elv::Io::SeekOrigin::SET);
	Stream stream(iodev);
	RawHeader header;
	std::array<char, 4> magic {};
	stream >> magic;
	if (magic[0] != 'P' || magic[1] != 'K' || magic[2] != 'M' || magic[3] != ' ') {
		throw std::runtime_error("PKM: missing 'PKM ' magic word");
	}
	char major = 0;
	char minor = 0;
	stream >> major >> minor;
	if (minor != '0' || (major != '1' && major != '2')) {
		throw std::runtime_error(std::string("PKM: unsupported version '") + major + minor + "'");
	}
	header.version2 = major == '2';
	uint16_t codec = 0;
	uint16_t width = 0;
	uint16_t height = 0;
	stream >> codec >> width >> height;
	header.codec = codec;
	header.width = width;
	header.height = height;
	if (header.width == 0 || header.height == 0) {
		throw std::runtime_error("PKM: zero extent");
	}
	return header;
}

/**
 * @brief Reads one level-table entry of a `PKM 20` file.
 * @param iodev Device to read from.
 * @param offset Byte offset of the entry.
 * @param width Receives the level width.
 * @param height Receives the level height.
 * @return True when the entry could be read.
 */
bool readLevelExtent(Elv::Io::Device& iodev, std::size_t offset, unsigned& width, unsigned& height) {
	iodev.seek(static_cast<long>(offset), Elv::Io::SeekOrigin::SET);
	Stream stream(iodev);
	uint16_t levelWidth = 0;
	uint16_t levelHeight = 0;
	stream >> levelWidth >> levelHeight;
	if (iodev.tell() != static_cast<long>(offset + 4)) {
		return false;
	}
	width = levelWidth;
	height = levelHeight;
	return true;
}

} // namespace

Format formatFromCodec(unsigned codec) noexcept {
	switch (codec) {
		case 0: return Format::B_ETC1_RGB8;
		case 1: return Format::B_ETC2_RGBA8;
		case 2: return Format::B_ETC2_RGB8;
		case 3: return Format::B_ETC2_RGB8A1;
		case 4: return Format::B_EAC_R11U;
		case 5: return Format::B_EAC_RG11U;
		case 6: return Format::B_ETC2_SRGB8;
		case 7: return Format::B_ETC2_SRGB8A8;
		default: return Format::INVALID;
	}
}

ImageInfo inspect(Elv::Io::Device& iodev) {
	const RawHeader header = readHeader(iodev);
	ImageInfo info;
	info.format = formatFromCodec(header.codec);
	if (info.format == Format::INVALID) {
		throw std::runtime_error("PKM: unsupported codec id " + std::to_string(header.codec));
	}
	info.width = header.width;
	info.height = header.height;
	info.version2 = header.version2;
	info.dataOffset = 12;

	const std::size_t fileSize = iodev.size();
	if (header.version2) {
		// Walk the level table to count the chain. Every entry has to fit, otherwise the file is
		// either truncated or not a PKM at all.
		std::size_t offset = info.dataOffset;
		unsigned level = 0;
		unsigned width = 0;
		unsigned height = 0;
		while (offset + 4 <= fileSize) {
			if (!readLevelExtent(iodev, offset, width, height)) {
				break;
			}
			const std::size_t levelBytes = compressedLevelByteSize(info.format, width, height);
			if (levelBytes == 0) {
				break;
			}
			offset += 4 + levelBytes;
			++level;
			if (width <= 1 && height <= 1) {
				break;
			}
		}
		if (level == 0) {
			throw std::runtime_error("PKM: version 2 header has no level table");
		}
		info.mipCount = level;
	} else {
		const std::size_t expected =
			info.dataOffset + compressedLevelByteSize(info.format, info.width, info.height);
		if (fileSize < expected) {
			throw std::runtime_error("PKM: file is shorter than its single mip level needs");
		}
	}
	return info;
}

void decode(Elv::Io::Device& iodev, DecodeTarget& destination) {
	const ImageInfo info = inspect(iodev);
	destination.setFormat(info.format);
	destination.setIsAnimated(false);
	const std::size_t fileSize = iodev.size();

	std::size_t offset = info.dataOffset;
	unsigned width = info.width;
	unsigned height = info.height;
	for (unsigned mip = 0; mip < info.mipCount; ++mip) {
		if (info.version2) {
			if (!readLevelExtent(iodev, offset, width, height)) {
				throw std::runtime_error("PKM: truncated level table");
			}
			offset += 4;
		}
		const std::size_t levelBytes = compressedLevelByteSize(info.format, width, height);
		if (offset + levelBytes > fileSize) {
			throw std::runtime_error("PKM: truncated level data");
		}
		Frame& frame = destination.addFrame(width, height);
		frame.data.resize(levelBytes);
		iodev.seek(static_cast<long>(offset), Elv::Io::SeekOrigin::SET);
		Stream stream(iodev);
		std::span<std::byte> data(frame.data);
		stream >> data;
		if (iodev.tell() != static_cast<long>(offset + levelBytes)) {
			throw std::runtime_error("PKM: short read while loading level data");
		}
		frame.stride = static_cast<unsigned>(
			compressedLevelByteSize(info.format, width, 1) / std::max(1u, height));
		offset += levelBytes;
		width = std::max(1u, width / 2);
		height = std::max(1u, height / 2);
	}
}

}
}
}
}
