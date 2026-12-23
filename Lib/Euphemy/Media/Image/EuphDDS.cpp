#include "EuphDDS.hpp"
#include <Elvavena/Io/ElvDataStream.hpp>
#include <algorithm>
#include <array>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

namespace Euph {
namespace Media {
namespace Image {
namespace DDS {
namespace {

/** @brief Builds a FourCC value the way DirectDraw's `MAKEFOURCC` does. */
constexpr uint32_t fourCC(char a, char b, char c, char d) {
	return static_cast<uint32_t>(static_cast<uint8_t>(a)) |
		   (static_cast<uint32_t>(static_cast<uint8_t>(b)) << 8) |
		   (static_cast<uint32_t>(static_cast<uint8_t>(c)) << 16) |
		   (static_cast<uint32_t>(static_cast<uint8_t>(d)) << 24);
}

constexpr uint32_t ddsMagic = fourCC('D', 'D', 'S', ' ');
constexpr uint32_t fourCCDxt1 = fourCC('D', 'X', 'T', '1');
constexpr uint32_t fourCCDxt2 = fourCC('D', 'X', 'T', '2');
constexpr uint32_t fourCCDxt3 = fourCC('D', 'X', 'T', '3');
constexpr uint32_t fourCCDxt4 = fourCC('D', 'X', 'T', '4');
constexpr uint32_t fourCCDxt5 = fourCC('D', 'X', 'T', '5');
constexpr uint32_t fourCCDx10 = fourCC('D', 'X', '1', '0');
constexpr uint32_t fourCCAti1 = fourCC('A', 'T', 'I', '1');
constexpr uint32_t fourCCAti2 = fourCC('A', 'T', 'I', '2');
constexpr uint32_t fourCCBc4u = fourCC('B', 'C', '4', 'U');
constexpr uint32_t fourCCBc4s = fourCC('B', 'C', '4', 'S');
constexpr uint32_t fourCCBc5u = fourCC('B', 'C', '5', 'U');
constexpr uint32_t fourCCBc5s = fourCC('B', 'C', '5', 'S');

// Legacy header flags that change how the header is read.
constexpr uint32_t ddsdMipMapCount = 0x00020000;
constexpr uint32_t ddsdDepth = 0x00800000;
// Legacy cap bits.
constexpr uint32_t ddscaps2Cubemap = 0x00000200;
constexpr uint32_t ddscaps2Volume = 0x00200000;

// DX10 resource dimensions and misc flags.
constexpr uint32_t d3d10ResourceDimensionTexture3D = 3;
constexpr uint32_t d3d10ResourceDimensionTextureCube = 4;
constexpr uint32_t d3d10ResourceMiscTextureCube = 0x4;

/**
 * @brief The 128 bytes every DDS file starts with, after the magic.
 *
 * Field names follow Microsoft's, because a reader that renames them is a reader whose bugs
 * cannot be looked up.
 */
struct LegacyHeader {
	uint32_t dwSize = 0;
	uint32_t dwFlags = 0;
	uint32_t dwHeight = 0;
	uint32_t dwWidth = 0;
	uint32_t dwPitchOrLinearSize = 0;
	uint32_t dwDepth = 0;
	uint32_t dwMipMapCount = 0;
	std::array<uint32_t, 11> dwReserved1 {};
	struct {
		uint32_t dwSize = 0;
		uint32_t dwFlags = 0;
		uint32_t dwFourCC = 0;
		uint32_t dwRGBBitCount = 0;
		uint32_t dwRBitMask = 0;
		uint32_t dwGBitMask = 0;
		uint32_t dwBBitMask = 0;
		uint32_t dwABitMask = 0;
	} ddspf;
	uint32_t dwCaps = 0;
	uint32_t dwCaps2 = 0;
	uint32_t dwCaps3 = 0;
	uint32_t dwCaps4 = 0;
	uint32_t dwReserved2 = 0;
};

/** @brief The 20-byte Direct3D 10 header that follows when `ddspf.dwFourCC` is `DX10`. */
struct Dx10Header {
	uint32_t dxgiFormat = 0;
	uint32_t resourceDimension = 0;
	uint32_t miscFlag = 0;
	uint32_t arraySize = 1;
	uint32_t miscFlags2 = 0;
};

/**
 * @brief Reads and validates the legacy header.
 * @param stream Little-endian stream positioned at the magic word.
 * @return The populated header.
 * @throws std::runtime_error When the magic or a structural size is wrong.
 */
LegacyHeader readLegacyHeader(Elv::Io::DataStream<Elv::Util::Endian::Little>& stream) {
	uint32_t magic = 0;
	stream >> magic;
	if (magic != ddsMagic) {
		throw std::runtime_error("DDS: missing 'DDS ' magic word");
	}
	LegacyHeader header;
	stream >> header.dwSize;
	if (header.dwSize != 124) {
		throw std::runtime_error("DDS: header size " + std::to_string(header.dwSize) +
								 " is not 124");
	}
	stream >> header.dwFlags;
	stream >> header.dwHeight;
	stream >> header.dwWidth;
	stream >> header.dwPitchOrLinearSize;
	stream >> header.dwDepth;
	stream >> header.dwMipMapCount;
	stream >> header.dwReserved1;
	stream >> header.ddspf.dwSize;
	stream >> header.ddspf.dwFlags;
	stream >> header.ddspf.dwFourCC;
	stream >> header.ddspf.dwRGBBitCount;
	stream >> header.ddspf.dwRBitMask;
	stream >> header.ddspf.dwGBitMask;
	stream >> header.ddspf.dwBBitMask;
	stream >> header.ddspf.dwABitMask;
	stream >> header.dwCaps;
	stream >> header.dwCaps2;
	stream >> header.dwCaps3;
	stream >> header.dwCaps4;
	stream >> header.dwReserved2;
	if (header.ddspf.dwSize != 32) {
		throw std::runtime_error("DDS: pixel format size " +
								 std::to_string(header.ddspf.dwSize) + " is not 32");
	}
	if (header.dwWidth == 0 || header.dwHeight == 0) {
		throw std::runtime_error("DDS: zero extent (" + std::to_string(header.dwWidth) + "x" +
								 std::to_string(header.dwHeight) + ")");
	}
	return header;
}
/**
 * @brief Resolves a format from the legacy masks of an uncompressed surface.
 * @return The format, or `Format::INVALID` when the masks describe nothing we store.
 *
 * Only layouts whose rows can be addressed through `pixelByteSize` are accepted: a 5-6-5
 * surface is reported as `RGB565`, and anything stranger is refused rather than guessed at.
 * Mask-based formats are *direct* (D3D9-era) surfaces; a DDS written by a modern tool puts the
 * same layouts in the DX10 header as DXGI ids.
 */
Format formatFromMasks(const LegacyHeader& header) {
	const uint32_t bits = header.ddspf.dwRGBBitCount;
	const uint32_t r = header.ddspf.dwRBitMask;
	const uint32_t g = header.ddspf.dwGBitMask;
	const uint32_t b = header.ddspf.dwBBitMask;
	const uint32_t a = header.ddspf.dwABitMask;
	if (bits == 32 && r == 0x000000FF && g == 0x0000FF00 && b == 0x00FF0000) {
		return a == 0xFF000000 ? Format::RGBA8U : Format::RGB8U;
	}
	if (bits == 32 && r == 0x00FF0000 && g == 0x0000FF00 && b == 0x000000FF) {
		return a == 0xFF000000 ? Format::BGRA8U : Format::BGR8U;
	}
	if (bits == 24 && r == 0x000000FF && g == 0x0000FF00 && b == 0x00FF0000) {
		return Format::RGB8U;
	}
	if (bits == 24 && r == 0x00FF0000 && g == 0x0000FF00 && b == 0x000000FF) {
		return Format::BGR8U;
	}
	if (bits == 16 && r == 0xF800 && g == 0x07E0 && b == 0x001F) {
		return Format::RGB565;
	}
	if (bits == 8 && r == 0x000000FF) {
		return Format::R8U;
	}
	return Format::INVALID;
}

/**
 * @brief Resolves a format from a legacy FourCC.
 * @return The format, or `Format::INVALID` for an unknown code.
 *
 * DXT2/DXT4 are the premultiplied-alpha spellings of DXT3/DXT5. Premultiplication is a property
 * of the *pixels*, not of the block layout, so they decode to the same format; a renderer that
 * needs premultiplied blending asks for it through the blend state.
 */
Format formatFromFourCC(uint32_t code) {
	switch (code) {
		case fourCCDxt1: return Format::B_BC1;
		case fourCCDxt2:
		case fourCCDxt3: return Format::B_BC2;
		case fourCCDxt4:
		case fourCCDxt5: return Format::B_BC3;
		case fourCCAti1:
		case fourCCBc4u: return Format::B_BC4U;
		case fourCCBc4s: return Format::B_BC4S;
		case fourCCAti2:
		case fourCCBc5u: return Format::B_BC5U;
		case fourCCBc5s: return Format::B_BC5S;
		default: return Format::INVALID;
	}
}
/** @brief Depth slice count of a volume mip level; 1 for anything else. */
unsigned depthAtMip(const ImageInfo& info, unsigned mip) {
	if (!info.volume) {
		return 1;
	}
	const unsigned depth = info.depth >> mip;
	return depth == 0 ? 1 : depth;
}

/** @brief Byte size of one mip level of one surface, including volume depth slices. */
std::size_t levelByteSize(const ImageInfo& info, unsigned mip, unsigned depth) {
	const unsigned width = std::max(1u, info.width >> mip);
	const unsigned height = std::max(1u, info.height >> mip);
	if (isBlockCompressed(info.format)) {
		return compressedLevelByteSize(info.format, width, height) * depth;
	}
	const std::size_t bytesPerPixel = pixelByteSize(info.format);
	return static_cast<std::size_t>(width) * height * depth * bytesPerPixel;
}

/** @brief Total payload size of every surface the headers declare. */
std::size_t payloadByteSize(const ImageInfo& info) {
	if (info.volume) {
		std::size_t total = 0;
		for (unsigned mip = 0; mip < info.mipCount; ++mip) {
			total += levelByteSize(info, mip, depthAtMip(info, mip));
		}
		return total;
	}
	std::size_t surface = 0;
	for (unsigned mip = 0; mip < info.mipCount; ++mip) {
		surface += levelByteSize(info, mip, 1);
	}
	return surface * info.arraySize * info.faceCount;
}

/**
 * @brief Length of a full mip chain for an extent.
 *
 * `DDSD_MIPMAPCOUNT` is advisory and a surprising number of tools leave `dwMipMapCount` at zero
 * for a file that does carry a chain, so a missing count is read as "full chain": a file with
 * fewer levels then fails the length check instead of silently decoding one level.
 */
unsigned inferredMipCount(unsigned width, unsigned height) {
	unsigned largest = std::max(width, height);
	unsigned count = 1;
	while (largest > 1) {
		largest >>= 1;
		++count;
	}
	return count;
}
/**
 * @brief Turns parsed headers into the public layout description.
 * @param legacy The legacy header.
 * @param dx10 The DX10 header, or `nullptr` when the file had none.
 * @return The resolved layout.
 * @throws std::runtime_error On contradictory or unsupported combinations.
 */
ImageInfo buildInfo(const LegacyHeader& legacy, const Dx10Header* dx10) {
	ImageInfo info;
	info.width = legacy.dwWidth;
	info.height = legacy.dwHeight;
	info.hasDx10Header = dx10 != nullptr;
	// 4 magic bytes + 124 header bytes, plus 20 more when the DX10 header is present.
	info.dataOffset = dx10 != nullptr ? 148u : 128u;

	if (dx10 != nullptr) {
		info.dxgiFormat = dx10->dxgiFormat;
		info.format = formatFromDxgi(dx10->dxgiFormat);
		if (info.format == Format::INVALID) {
			throw std::runtime_error("DDS: unsupported DXGI format " +
									 std::to_string(dx10->dxgiFormat));
		}
		info.arraySize = dx10->arraySize == 0 ? 1u : dx10->arraySize;
		info.cubemap = dx10->resourceDimension == d3d10ResourceDimensionTextureCube ||
					   (dx10->miscFlag & d3d10ResourceMiscTextureCube) != 0;
		info.volume = dx10->resourceDimension == d3d10ResourceDimensionTexture3D;
		info.faceCount = info.cubemap ? 6u : 1u;
		info.depth = info.volume ? std::max(1u, legacy.dwDepth) : 1u;
	} else {
		if (legacy.ddspf.dwFourCC != 0) {
			info.format = formatFromFourCC(legacy.ddspf.dwFourCC);
			if (info.format == Format::INVALID) {
				throw std::runtime_error("DDS: unsupported FourCC 0x" +
										 std::to_string(legacy.ddspf.dwFourCC));
			}
		} else {
			info.format = formatFromMasks(legacy);
			if (info.format == Format::INVALID) {
				throw std::runtime_error("DDS: unrecognised pixel format (" +
										 std::to_string(legacy.ddspf.dwRGBBitCount) +
										 "-bit, masks 0x" + std::to_string(legacy.ddspf.dwRBitMask) +
										 "/0x" + std::to_string(legacy.ddspf.dwGBitMask) + "/0x" +
										 std::to_string(legacy.ddspf.dwBBitMask) + ")");
			}
		}
		// A legacy header describes a cubemap with the cube cap, and a volume with the volume
		// cap plus a depth greater than one.
		info.cubemap = (legacy.dwCaps2 & ddscaps2Cubemap) != 0;
		info.faceCount = info.cubemap ? 6u : 1u;
		info.volume = (legacy.dwCaps2 & ddscaps2Volume) != 0 &&
					  (legacy.dwFlags & ddsdDepth) != 0 && legacy.dwDepth > 1;
		info.depth = info.volume ? legacy.dwDepth : 1u;
	}
	if (info.cubemap && info.width != info.height) {
		throw std::runtime_error("DDS: cubemap faces must be square (" +
								 std::to_string(info.width) + "x" +
								 std::to_string(info.height) + ")");
	}
	if (info.cubemap && info.volume) {
		throw std::runtime_error("DDS: a resource cannot be a volume and a cubemap");
	}

	const bool mipFlag = (legacy.dwFlags & ddsdMipMapCount) != 0;
	const unsigned maxMips = inferredMipCount(info.width, info.height);
	unsigned declared = (mipFlag && legacy.dwMipMapCount > 0) ? legacy.dwMipMapCount : 1;
	// A chain longer than log2 + 1 cannot exist; clamping keeps a corrupt count from driving the
	// payload arithmetic past the end of the file in one step.
	info.mipCount = std::max(1u, std::min(declared, maxMips));
	return info;
}

} // namespace

std::size_t ImageInfo::surfaceCount() const noexcept {
	if (volume) {
		std::size_t total = 0;
		for (unsigned mip = 0; mip < mipCount; ++mip) {
			total += depthAtMip(*this, mip);
		}
		return total;
	}
	return static_cast<std::size_t>(arraySize) * faceCount * mipCount;
}
Format formatFromDxgi(unsigned dxgiFormat) noexcept {
	switch (dxgiFormat) {
		// BC1-BC3 (S3TC). The sRGB DXGI ids describe the same block layout; only the transfer
		// function differs, and that is a sampling decision, not a container one.
		case 71: return Format::B_BC1;	// BC1_UNORM
		case 72: return Format::B_BC1;	// BC1_UNORM_SRGB
		case 74: return Format::B_BC2;	// BC2_UNORM
		case 75: return Format::B_BC2;	// BC2_UNORM_SRGB
		case 77: return Format::B_BC3;	// BC3_UNORM
		case 78: return Format::B_BC3;	// BC3_UNORM_SRGB
		// BPTC.
		case 80: return Format::B_BC4U; // BC4_UNORM
		case 81: return Format::B_BC4S; // BC4_SNORM
		case 83: return Format::B_BC5U; // BC5_UNORM
		case 84: return Format::B_BC5S; // BC5_SNORM
		case 95: return Format::B_BC6H_U; // BC6H_UF16
		case 96: return Format::B_BC6H_S; // BC6H_SF16
		case 98: return Format::B_BC7U;	  // BC7_UNORM
		case 99: return Format::B_BC7S;	  // BC7_UNORM_SRGB
		// Plain layouts a tool may have written into a DX10 header.
		case 28: return Format::RGBA8U;	  // R8G8B8A8_UNORM
		case 29: return Format::RGBA8U;	  // R8G8B8A8_UNORM_SRGB
		case 31: return Format::RGBA8S;	  // R8G8B8A8_SNORM
		case 49: return Format::RG8U;	  // R8G8_UNORM
		case 61: return Format::R8U;	  // R8_UNORM
		case 87: return Format::BGRA8U;	  // B8G8R8A8_UNORM
		case 88: return Format::BGR8U;	  // B8G8R8X8_UNORM (alpha is undefined)
		case 91: return Format::BGRA8U;	  // B8G8R8A8_UNORM_SRGB
		case 10: return Format::RGBA16F;  // R16G16B16A16_FLOAT
		case 2: return Format::RGBA32F;	  // R32G32B32A32_FLOAT
		case 6: return Format::RGB32F;	  // R32G32B32_FLOAT
		case 16: return Format::RG32F;	  // R32G32_FLOAT
		case 41: return Format::R32F;	  // R32_FLOAT
		default: return Format::INVALID;
	}
}

ImageInfo inspect(Elv::Io::Device& iodev) {
	Elv::Io::DataStream<Elv::Util::Endian::Little> stream(iodev);
	const LegacyHeader legacy = readLegacyHeader(stream);
	Dx10Header dx10;
	Dx10Header* dx10Ptr = nullptr;
	if (legacy.ddspf.dwFourCC == fourCCDx10) {
		stream >> dx10.dxgiFormat;
		stream >> dx10.resourceDimension;
		stream >> dx10.miscFlag;
		stream >> dx10.arraySize;
		stream >> dx10.miscFlags2;
		dx10Ptr = &dx10;
	}
	ImageInfo info = buildInfo(legacy, dx10Ptr);

	// `DDSD_MIPMAPCOUNT` is advisory and some writers leave it clear on a file that still carries
	// a chain. Rather than assuming a full chain - which would reject a legitimate single-level
	// file - grow the count only as far as the remaining bytes actually pay for.
	if ((legacy.dwFlags & ddsdMipMapCount) == 0) {
		const std::size_t available =
			iodev.size() > info.dataOffset ? iodev.size() - info.dataOffset : 0;
		const unsigned maxMips = inferredMipCount(info.width, info.height);
		unsigned best = 1;
		for (unsigned candidate = 2; candidate <= maxMips; ++candidate) {
			ImageInfo probe = info;
			probe.mipCount = candidate;
			if (payloadByteSize(probe) <= available) {
				best = candidate;
			} else {
				break;
			}
		}
		info.mipCount = best;
	}

	// The headers promise more surfaces than the file holds: reject here, while nothing has been
	// allocated, rather than half-way through decode.
	const std::size_t total = payloadByteSize(info);
	const std::size_t fileSize = iodev.size();
	if (total > fileSize || info.dataOffset > fileSize - total) {
		throw std::runtime_error("DDS: declared surfaces need " + std::to_string(total) +
								 " bytes but the file holds " +
								 std::to_string(fileSize > info.dataOffset
													? fileSize - info.dataOffset
													: 0) +
								 " after the headers");
	}
	return info;
}

void decode(Elv::Io::Device& iodev, DecodeTarget& destination) {
	const ImageInfo info = inspect(iodev);

	std::pmr::vector<std::byte> payload(destination.getMemResource());
	payload.resize(payloadByteSize(info));
	iodev.seek(static_cast<long>(info.dataOffset), Elv::Io::SeekOrigin::SET);
	if (iodev.read(payload.data(), 1, payload.size()) != payload.size()) {
		throw std::runtime_error("DDS: short read while loading surface data");
	}

	destination.setFormat(info.format);
	// A mip chain or an array is not an animation; the frames are levels of one image.
	destination.setIsAnimated(false);

	std::size_t offset = 0;
	auto emit = [&](unsigned width, unsigned height, std::size_t byteSize) {
		Frame& frame = destination.addFrame(width, height);
		frame.data.resize(byteSize);
		if (byteSize > 0) {
			std::memcpy(frame.data.data(), payload.data() + offset, byteSize);
			offset += byteSize;
		}
		frame.stride = static_cast<unsigned>(byteSize / std::max(1u, height));
	};

	if (info.volume) {
		for (unsigned mip = 0; mip < info.mipCount; ++mip) {
			const unsigned width = std::max(1u, info.width >> mip);
			const unsigned height = std::max(1u, info.height >> mip);
			const unsigned depth = depthAtMip(info, mip);
			const std::size_t slice = levelByteSize(info, mip, 1);
			for (unsigned z = 0; z < depth; ++z) {
				emit(width, height, slice);
			}
		}
		return;
	}

	for (unsigned slice = 0; slice < info.arraySize; ++slice) {
		for (unsigned face = 0; face < info.faceCount; ++face) {
			for (unsigned mip = 0; mip < info.mipCount; ++mip) {
				emit(std::max(1u, info.width >> mip), std::max(1u, info.height >> mip),
					 levelByteSize(info, mip, 1));
			}
		}
	}
}

}
}
}
}
