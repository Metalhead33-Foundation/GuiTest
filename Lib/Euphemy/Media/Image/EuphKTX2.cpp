#include "EuphKTX2.hpp"
#include <Elvavena/Io/ElvDataStream.hpp>
#include <Euphemy/Io/EuphBufferDevice.hpp>
#include <Euphemy/Io/EuphZlib.hpp>
#include <Euphemy/Io/EuphZstd.hpp>
#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

namespace Euph {
namespace Media {
namespace Image {
namespace KTX2 {
namespace {

using Stream = Elv::Io::DataStream<Elv::Util::Endian::Little>;

std::mutex& transcoderMutex()
{
	static std::mutex mutex;
	return mutex;
}

BasisTranscoder& transcoderSlot()
{
	static BasisTranscoder transcoder;
	return transcoder;
}

BasisTranscoder currentTranscoder()
{
	std::lock_guard<std::mutex> lock(transcoderMutex());
	return transcoderSlot();
}

constexpr std::array<std::uint8_t, 12> ktxIdentifier {
	0xAB, 0x4B, 0x54, 0x58, 0x20, 0x32, 0x30, 0xBB,
	0x0D, 0x0A, 0x1A, 0x0A
};

struct LevelEntry {
	std::uint64_t byteOffset = 0;
	std::uint64_t byteLength = 0;
	std::uint64_t uncompressedByteLength = 0;
};

struct ParsedFile {
	ImageInfo info;
	std::vector<LevelEntry> levels;
};

std::uint32_t little32(const std::uint8_t* bytes)
{
	return static_cast<std::uint32_t>(bytes[0])
		| (static_cast<std::uint32_t>(bytes[1]) << 8)
		| (static_cast<std::uint32_t>(bytes[2]) << 16)
		| (static_cast<std::uint32_t>(bytes[3]) << 24);
}

std::vector<std::byte> readRange(Elv::Io::Device& iodev, std::size_t offset, std::size_t length)
{
	std::vector<std::byte> bytes(length);
	if (length == 0)
		return bytes;
	iodev.seek(static_cast<long>(offset), Elv::Io::SeekOrigin::SET);
	if (iodev.read(bytes.data(), 1, bytes.size()) != bytes.size())
		throw std::runtime_error("KTX2: short read in container metadata");
	return bytes;
}

void validateRange(std::size_t offset, std::size_t length, std::size_t fileSize,
				   const char* name)
{
	if (offset > fileSize || length > fileSize - offset)
		throw std::runtime_error(std::string("KTX2: ") + name + " lies outside the file");
}

std::vector<std::string> parseKeyValues(const std::vector<std::byte>& bytes)
{
	std::vector<std::string> values;
	const auto* data = reinterpret_cast<const std::uint8_t*>(bytes.data());
	std::size_t at = 0;
	while (at < bytes.size()) {
		if (bytes.size() - at < 4)
			throw std::runtime_error("KTX2: truncated key/value entry length");
		const std::uint32_t entryLength = little32(data + at);
		at += 4;
		if (entryLength > bytes.size() - at)
			throw std::runtime_error("KTX2: key/value entry runs past the KVD table");
		const std::uint8_t* entry = data + at;
		const std::size_t nul = static_cast<std::size_t>(
			std::find(entry, entry + entryLength, std::uint8_t(0)) - entry);
		if (nul >= entryLength)
			throw std::runtime_error("KTX2: key/value key is not NUL-terminated");
		const std::string key(reinterpret_cast<const char*>(entry), nul);
		const std::string value(reinterpret_cast<const char*>(entry + nul + 1),
								entryLength - nul - 1);
		if (key == "KTXorientation" || key == "KTXswizzle")
			values.push_back(key + "=" + value);
		const std::size_t padded = (entryLength + 3u) & ~std::size_t(3u);
		if (padded > bytes.size() - at)
			throw std::runtime_error("KTX2: key/value padding runs past the KVD table");
		at += padded;
	}
	return values;
}

std::string trimTerminator(std::string value)
{
	const std::size_t nul = value.find('\0');
	if (nul != std::string::npos)
		value.resize(nul);
	return value;
}

void validateMetadata(ImageInfo& info, const std::vector<std::byte>& dfd,
					  const std::vector<std::byte>& kvd, bool allowBasisModels)
{
	if (dfd.size() < 4)
		throw std::runtime_error("KTX2: DFD is shorter than its size field");
	const auto* dfdBytes = reinterpret_cast<const std::uint8_t*>(dfd.data());
	const std::uint32_t dfdTotal = little32(dfdBytes);
	if (dfdTotal < 4 || dfdTotal > dfd.size())
		throw std::runtime_error("KTX2: DFD total size is out of range");
	std::size_t at = 4;
	bool sawBasic = false;
	std::uint8_t colorModel = 0;
	while (at < dfdTotal) {
		if (dfdTotal - at < 8)
			throw std::runtime_error("KTX2: truncated DFD block header");
		const std::uint32_t word0 = little32(dfdBytes + at);
		const std::uint32_t word1 = little32(dfdBytes + at + 4);
		const std::uint32_t vendor = word0 & 0x1FFFFu;
		const std::uint32_t type = word0 >> 17;
		const std::uint32_t blockSize = word1 >> 16;
		if (blockSize < 8 || blockSize > dfdTotal - at)
			throw std::runtime_error("KTX2: malformed DFD block size");
		if (vendor == 0 && type == 0) {
			if (blockSize < 24)
				throw std::runtime_error("KTX2: basic DFD block is too short");
			sawBasic = true;
			colorModel = dfdBytes[at + 8];
		}
		at += blockSize;
	}
	if (!sawBasic)
		throw std::runtime_error("KTX2: DFD has no basic descriptor block");
	if (colorModel == 163) {
		info.basisFormat = BasisFormat::Etc1s;
		if (!allowBasisModels)
			throw std::runtime_error("KTX2: ETC1S/BasisLZ textures require a Basis Universal transcoder");
	} else if (colorModel == 166) {
		info.basisFormat = BasisFormat::Uastc;
		if (!allowBasisModels)
			throw std::runtime_error("KTX2: UASTC/Basis textures require a Basis Universal transcoder");
	} else if (info.supercompressionScheme == 1) {
		info.basisFormat = BasisFormat::Etc1s;
		if (!allowBasisModels)
			throw std::runtime_error("KTX2: BasisLZ supercompression requires a Basis Universal transcoder");
	} else if (info.vkFormat == 0) {
		throw std::runtime_error("KTX2: undefined vkFormat with unsupported DFD model " +
								 std::to_string(colorModel));
	}
	for (const std::string& pair : parseKeyValues(kvd)) {
		const std::size_t equals = pair.find('=');
		const std::string key = pair.substr(0, equals);
		const std::string value = trimTerminator(pair.substr(equals + 1));
		if (key == "KTXorientation" && value != "rd")
			throw std::runtime_error("KTX2: unsupported KTXorientation '" + value + "'");
		if (key == "KTXswizzle" && value != "rgba")
			throw std::runtime_error("KTX2: unsupported KTXswizzle '" + value + "'");
	}
}

} // namespace

Format formatFromVkFormat(unsigned vkFormat) noexcept
{
	switch (vkFormat) {
		// Plain 8/16/32-bit layouts.
		case 4: return Format::RGB565;    // R5G6B5_UNORM_PACK16
		case 9: return Format::R8U;       // R8_UNORM
		case 10: return Format::R8S;      // R8_SNORM
		case 16: return Format::RG8U;     // R8G8_UNORM
		case 17: return Format::RG8S;     // R8G8_SNORM
		case 23: return Format::RGB8U;    // R8G8B8_UNORM
		case 24: return Format::RGB8S;    // R8G8B8_SNORM
		case 29: return Format::RGB8U;    // R8G8B8_SRGB
		case 30: return Format::BGR8U;    // B8G8R8_UNORM
		case 37: return Format::RGBA8U;   // R8G8B8A8_UNORM
		case 38: return Format::RGBA8S;   // R8G8B8A8_SNORM
		case 43: return Format::RGBA8U;   // R8G8B8A8_SRGB
		case 44: return Format::BGRA8U;   // B8G8R8A8_UNORM
		case 50: return Format::BGRA8U;   // B8G8R8A8_SRGB
		case 70: return Format::R16U;     // R16_UNORM
		case 71: return Format::R16S;     // R16_SNORM
		case 76: return Format::R16F;     // R16_SFLOAT
		case 77: return Format::RG16U;    // R16G16_UNORM
		case 78: return Format::RG16S;    // R16G16_SNORM
		case 83: return Format::RG16F;    // R16G16_SFLOAT
		case 91: return Format::RGBA16U;  // R16G16B16A16_UNORM
		case 92: return Format::RGBA16S;  // R16G16B16A16_SNORM
		case 97: return Format::RGBA16F;  // R16G16B16A16_SFLOAT
		case 100: return Format::R32F;    // R32_SFLOAT
		case 103: return Format::RG32F;   // R32G32_SFLOAT
		case 106: return Format::RGB32F;  // R32G32B32_SFLOAT
		case 109: return Format::RGBA32F; // R32G32B32A32_SFLOAT
		// BCn / BPTC blocks.
		case 131: return Format::B_BC1;    // BC1_RGB_UNORM_BLOCK
		case 132: return Format::B_BC1;    // BC1_RGB_SRGB_BLOCK
		case 133: return Format::B_BC1;    // BC1_RGBA_UNORM_BLOCK
		case 134: return Format::B_BC1;    // BC1_RGBA_SRGB_BLOCK
		case 135: return Format::B_BC2;    // BC2_UNORM_BLOCK
		case 136: return Format::B_BC2;    // BC2_SRGB_BLOCK
		case 137: return Format::B_BC3;    // BC3_UNORM_BLOCK
		case 138: return Format::B_BC3;    // BC3_SRGB_BLOCK
		case 139: return Format::B_BC4U;   // BC4_UNORM_BLOCK
		case 140: return Format::B_BC4S;   // BC4_SNORM_BLOCK
		case 141: return Format::B_BC5U;   // BC5_UNORM_BLOCK
		case 142: return Format::B_BC5S;   // BC5_SNORM_BLOCK
		case 143: return Format::B_BC6H_U; // BC6H_UFLOAT_BLOCK
		case 144: return Format::B_BC6H_S; // BC6H_SFLOAT_BLOCK
		case 145: return Format::B_BC7U;   // BC7_UNORM_BLOCK
		case 146: return Format::B_BC7S;   // BC7_SRGB_BLOCK
		// ETC2 / EAC.
		case 147: return Format::B_ETC2_RGB8;    // ETC2_R8G8B8_UNORM
		case 148: return Format::B_ETC2_SRGB8;   // ETC2_R8G8B8_SRGB
		case 149: return Format::B_ETC2_RGB8A1;  // ETC2_R8G8B8A1_UNORM
		case 150: return Format::B_ETC2_SRGB8A1; // ETC2_R8G8B8A1_SRGB
		case 151: return Format::B_ETC2_RGBA8;   // ETC2_R8G8B8A8_UNORM
		case 152: return Format::B_ETC2_SRGB8A8; // ETC2_R8G8B8A8_SRGB
		case 153: return Format::B_EAC_R11U;     // EAC_R11_UNORM
		case 154: return Format::B_EAC_R11S;     // EAC_R11_SNORM
		case 155: return Format::B_EAC_RG11U;    // EAC_R11G11_UNORM
		case 156: return Format::B_EAC_RG11S;    // EAC_R11G11_SNORM
		// ASTC 2D LDR.
		case 157: return Format::B_ASTC_4x4;   case 158: return Format::B_ASTC_SRGB_4x4;
		case 159: return Format::B_ASTC_5x4;   case 160: return Format::B_ASTC_SRGB_5x4;
		case 161: return Format::B_ASTC_5x5;   case 162: return Format::B_ASTC_SRGB_5x5;
		case 163: return Format::B_ASTC_6x5;   case 164: return Format::B_ASTC_SRGB_6x5;
		case 165: return Format::B_ASTC_6x6;   case 166: return Format::B_ASTC_SRGB_6x6;
		case 167: return Format::B_ASTC_8x5;   case 168: return Format::B_ASTC_SRGB_8x5;
		case 169: return Format::B_ASTC_8x6;   case 170: return Format::B_ASTC_SRGB_8x6;
		case 171: return Format::B_ASTC_8x8;   case 172: return Format::B_ASTC_SRGB_8x8;
		case 173: return Format::B_ASTC_10x5;  case 174: return Format::B_ASTC_SRGB_10x5;
		case 175: return Format::B_ASTC_10x6;  case 176: return Format::B_ASTC_SRGB_10x6;
		case 177: return Format::B_ASTC_10x8;  case 178: return Format::B_ASTC_SRGB_10x8;
		case 179: return Format::B_ASTC_10x10; case 180: return Format::B_ASTC_SRGB_10x10;
		case 181: return Format::B_ASTC_12x10; case 182: return Format::B_ASTC_SRGB_12x10;
		case 183: return Format::B_ASTC_12x12; case 184: return Format::B_ASTC_SRGB_12x12;
		default: return Format::INVALID;
	}
}

std::size_t ImageInfo::surfaceCount() const noexcept
{
	if (volume) {
		std::size_t total = 0;
		for (unsigned mip = 0; mip < mipCount; ++mip)
			total += std::max(1u, depth >> mip);
		return total;
	}
	return static_cast<std::size_t>(arraySize) * faceCount * mipCount;
}

namespace {

std::size_t checkedMul(std::size_t left, std::size_t right, const char* what)
{
	if (left != 0 && right > std::numeric_limits<std::size_t>::max() / left)
		throw std::runtime_error(std::string("KTX2: ") + what + " overflows");
	return left * right;
}

unsigned mipExtent(unsigned extent, unsigned mip) noexcept
{
	return std::max(1u, extent >> mip);
}

std::size_t expectedLevelBytes(const ImageInfo& info, unsigned width, unsigned height,
							   unsigned depth)
{
	const std::size_t layers = static_cast<std::size_t>(info.arraySize) * info.faceCount;
	if (isBlockCompressed(info.format)) {
		if (depth > 1)
			throw std::runtime_error("KTX2: 3D block-compressed textures are out of scope");
		const std::size_t perSurface = compressedLevelByteSize(info.format, width, height);
		return checkedMul(checkedMul(perSurface, layers, "level byte size"), depth,
						  "level byte size");
	}
	const std::size_t bytesPerPixel = pixelByteSize(info.format);
	if (bytesPerPixel == 0)
		throw std::runtime_error("KTX2: format has no addressable pixel size");
	std::size_t pixels = checkedMul(width, height, "level pixel count");
	pixels = checkedMul(pixels, depth, "level pixel count");
	pixels = checkedMul(pixels, layers, "level pixel count");
	return checkedMul(pixels, bytesPerPixel, "level byte size");
}

ParsedFile parseFile(Elv::Io::Device& iodev, bool allowBasisModels)
{
	const std::size_t fileSize = iodev.size();
	if (fileSize < 80)
		throw std::runtime_error("KTX2: file is shorter than the 80-byte header");
	iodev.seek(0, Elv::Io::SeekOrigin::SET);
	Stream stream(iodev);
	std::array<std::uint8_t, 12> identifier {};
	stream >> identifier;
	if (identifier != ktxIdentifier)
		throw std::runtime_error("KTX2: missing 'KTX 20' identifier");
	std::uint32_t vkFormat = 0, typeSize = 0, pixelWidth = 0, pixelHeight = 0;
	std::uint32_t pixelDepth = 0, layerCount = 0, faceCount = 0, levelCount = 0;
	std::uint32_t scheme = 0, dfdOffset = 0, dfdLength = 0, kvdOffset = 0, kvdLength = 0;
	std::uint64_t sgdOffset = 0, sgdLength = 0;
	stream >> vkFormat >> typeSize >> pixelWidth >> pixelHeight >> pixelDepth
		>> layerCount >> faceCount >> levelCount >> scheme
		>> dfdOffset >> dfdLength >> kvdOffset >> kvdLength >> sgdOffset >> sgdLength;
	if (iodev.tell() != 80)
		throw std::runtime_error("KTX2: truncated header");

	if (scheme == 1 && !allowBasisModels)
		throw std::runtime_error("KTX2: BasisLZ supercompression requires a Basis Universal transcoder");
	if (scheme != 0 && scheme != 1 && scheme != 2 && scheme != 3)
		throw std::runtime_error("KTX2: unsupported supercompression scheme " +
								 std::to_string(scheme));
	validateRange(dfdOffset, dfdLength, fileSize, "DFD");
	validateRange(kvdOffset, kvdLength, fileSize, "KVD");
	if (sgdLength != 0) {
		if (sgdOffset > fileSize || sgdLength > fileSize - sgdOffset)
			throw std::runtime_error("KTX2: SGD lies outside the file");
		if (!allowBasisModels || scheme != 1)
			throw std::runtime_error("KTX2: supercompression global data is only valid for BasisLZ");
	}
	if (dfdLength < 4)
		throw std::runtime_error("KTX2: missing DFD");
	if (pixelWidth == 0)
		throw std::runtime_error("KTX2: zero pixel width");
	const unsigned width = pixelWidth;
	const unsigned height = pixelHeight == 0 ? 1u : pixelHeight;
	const unsigned depth = pixelDepth == 0 ? 1u : pixelDepth;
	if (faceCount != 1 && faceCount != 6)
		throw std::runtime_error("KTX2: faceCount must be 1 or 6");
	if (faceCount == 6 && width != height)
		throw std::runtime_error("KTX2: cubemap faces must be square");
	if (depth > 1 && faceCount != 1)
		throw std::runtime_error("KTX2: a 3D texture cannot be a cubemap");
	const unsigned layers = layerCount == 0 ? 1u : layerCount;
	if (depth > 1 && layers != 1)
		throw std::runtime_error("KTX2: 3D texture arrays are not supported");

	ImageInfo info;
	info.vkFormat = vkFormat;
	info.typeSize = typeSize;
	info.width = width;
	info.height = height;
	info.depth = depth;
	info.arraySize = layers;
	info.faceCount = faceCount;
	info.cubemap = faceCount == 6;
	info.volume = depth > 1;
	info.supercompressionScheme = scheme;
	info.dfdByteOffset = dfdOffset;
	info.dfdByteLength = dfdLength;
	info.kvdByteOffset = kvdOffset;
	info.kvdByteLength = kvdLength;
	info.sgdByteOffset = static_cast<std::size_t>(sgdOffset);
	info.sgdByteLength = static_cast<std::size_t>(sgdLength);

	const std::vector<std::byte> dfd = readRange(iodev, dfdOffset, dfdLength);
	const std::vector<std::byte> kvd = readRange(iodev, kvdOffset, kvdLength);
	validateMetadata(info, dfd, kvd, allowBasisModels);
	const bool isBasis = info.basisFormat != BasisFormat::None;
	if (!isBasis) {
		info.format = formatFromVkFormat(vkFormat);
		if (info.format == Format::INVALID)
			throw std::runtime_error("KTX2: unsupported vkFormat " + std::to_string(vkFormat));
		if (typeSize == 0)
			throw std::runtime_error("KTX2: typeSize is zero");
		if (isBlockCompressed(info.format) && typeSize != 1)
			throw std::runtime_error("KTX2: block-compressed textures require typeSize 1");
	}

	const unsigned declaredLevels = levelCount == 0 ? 1u : levelCount;
	const unsigned largest = std::max(width, std::max(height, depth));
	unsigned maxLevels = 1;
	for (unsigned value = largest; value > 1; value >>= 1)
		++maxLevels;
	if (declaredLevels > maxLevels)
		throw std::runtime_error("KTX2: levelCount exceeds the maximum mip chain");
	info.mipCount = declaredLevels;

	const std::size_t levelIndexBytes = checkedMul(declaredLevels, 24u, "level index");
	validateRange(80, levelIndexBytes, fileSize, "level index");
	iodev.seek(80, Elv::Io::SeekOrigin::SET);
	ParsedFile parsed;
	parsed.info = info;
	parsed.levels.reserve(declaredLevels);
	for (unsigned mip = 0; mip < declaredLevels; ++mip) {
		LevelEntry entry;
		stream >> entry.byteOffset >> entry.byteLength >> entry.uncompressedByteLength;
		if (iodev.tell() != static_cast<long>(80 + (mip + 1) * 24u))
			throw std::runtime_error("KTX2: truncated level index");
		if (entry.byteOffset > fileSize || entry.byteLength > fileSize - entry.byteOffset)
			throw std::runtime_error("KTX2: mip level lies outside the file");
		if (!isBasis) {
			const unsigned levelWidth = mipExtent(width, mip);
			const unsigned levelHeight = mipExtent(height, mip);
			const unsigned levelDepth = mipExtent(depth, mip);
			const std::size_t expected =
				expectedLevelBytes(info, levelWidth, levelHeight, levelDepth);
			if (scheme == 0) {
				if (entry.uncompressedByteLength != entry.byteLength)
					throw std::runtime_error("KTX2: uncompressed level lengths disagree");
				if (entry.byteLength != expected)
					throw std::runtime_error("KTX2: level byte length does not match the format");
			} else if (entry.uncompressedByteLength != expected) {
				throw std::runtime_error("KTX2: uncompressed level length does not match the format");
			}
		} else if (scheme == 0 && entry.uncompressedByteLength != entry.byteLength) {
			throw std::runtime_error("KTX2: uncompressed level lengths disagree");
		}
		parsed.levels.push_back(entry);
	}
	return parsed;
}

} // namespace

void registerBasisTranscoder(BasisTranscoder transcoder)
{
	std::lock_guard<std::mutex> lock(transcoderMutex());
	transcoderSlot() = std::move(transcoder);
}

bool hasBasisTranscoder() noexcept
{
	std::lock_guard<std::mutex> lock(transcoderMutex());
	return static_cast<bool>(transcoderSlot());
}

ImageInfo inspectContainer(Elv::Io::Device& iodev)
{
	return parseFile(iodev, true).info;
}

ImageInfo inspect(Elv::Io::Device& iodev)
{
	return parseFile(iodev, hasBasisTranscoder()).info;
}

namespace {

std::vector<std::byte> decompressZstd(const std::vector<std::byte>& compressed,
									  std::size_t expected)
{
	Euph::Io::ReadOnlyBufferWrapper source(compressed.data(), compressed.size());
	Euph::Io::ZstdDecompressor decompressor(&source);
	std::vector<std::byte> output(expected);
	std::size_t filled = 0;
	while (filled < expected) {
		const std::size_t got = decompressor.read(output.data() + filled, 1, expected - filled);
		if (got == 0)
			break;
		filled += got;
	}
	if (filled != expected)
		throw std::runtime_error("KTX2: Zstandard level decompressed to the wrong length");
	std::byte extra {};
	if (decompressor.read(&extra, 1, 1) != 0)
		throw std::runtime_error("KTX2: Zstandard level decompressed to more than declared");
	return output;
}

std::vector<std::byte> decompressZlib(const std::vector<std::byte>& compressed,
									  std::size_t expected)
{
	Euph::Io::ReadOnlyBufferWrapper source(compressed.data(), compressed.size());
	Euph::Io::ZlibDecompressor decompressor(&source);
	std::vector<std::byte> output(expected);
	std::size_t filled = 0;
	while (filled < expected) {
		const std::size_t got = decompressor.read(output.data() + filled, 1, expected - filled);
		if (got == 0)
			break;
		filled += got;
	}
	if (filled != expected)
		throw std::runtime_error("KTX2: ZLIB level failed to decompress to its declared length");
	std::byte extra {};
	if (decompressor.read(&extra, 1, 1) != 0)
		throw std::runtime_error("KTX2: ZLIB level decompressed to more than declared");
	return output;
}

std::vector<std::byte> readLevelPayload(Elv::Io::Device& iodev, const ParsedFile& parsed,
										std::size_t index)
{
	const LevelEntry& entry = parsed.levels[index];
	const std::size_t compressedLength = static_cast<std::size_t>(entry.byteLength);
	const std::size_t expected = static_cast<std::size_t>(entry.uncompressedByteLength);
	const std::vector<std::byte> compressed =
		readRange(iodev, static_cast<std::size_t>(entry.byteOffset), compressedLength);
	switch (parsed.info.supercompressionScheme) {
		case 0:
		case 1:
			return compressed;
		case 2:
			return decompressZstd(compressed, expected);
		case 3:
			return decompressZlib(compressed, expected);
		default:
			throw std::runtime_error("KTX2: unsupported supercompression scheme");
	}
}

std::size_t surfaceByteSize(const ImageInfo& info, unsigned width, unsigned height)
{
	if (isBlockCompressed(info.format))
		return compressedLevelByteSize(info.format, width, height);
	return static_cast<std::size_t>(width) * height * pixelByteSize(info.format);
}

unsigned frameStride(const ImageInfo& info, unsigned width, unsigned height)
{
	if (isBlockCompressed(info.format)) {
		return static_cast<unsigned>(
			compressedLevelByteSize(info.format, width, 1) / std::max(1u, height));
	}
	return static_cast<unsigned>(
		static_cast<std::size_t>(width) * pixelByteSize(info.format));
}

void copySlice(const std::vector<std::byte>& level, std::size_t offset, unsigned width,
			   unsigned height, const ImageInfo& info, DecodeTarget& destination)
{
	const std::size_t bytes = surfaceByteSize(info, width, height);
	if (offset > level.size() || bytes > level.size() - offset)
		throw std::runtime_error("KTX2: level data is shorter than its surface table");
	Frame& frame = destination.addFrame(width, height);
	frame.data.resize(bytes);
	if (bytes > 0)
		std::memcpy(frame.data.data(), level.data() + offset, bytes);
	frame.stride = frameStride(info, width, height);
}

} // namespace

void decode(Elv::Io::Device& iodev, DecodeTarget& destination)
{
	decode(iodev, destination, Format::RGBA8U);
}

void decode(Elv::Io::Device& iodev, DecodeTarget& destination, Format preferredTargetFormat)
{
	const BasisTranscoder transcoder = currentTranscoder();
	const ParsedFile parsed = parseFile(iodev, static_cast<bool>(transcoder));
	const ImageInfo& info = parsed.info;
	if (info.basisFormat != BasisFormat::None) {
		if (!transcoder) {
			throw std::runtime_error(
				info.basisFormat == BasisFormat::Etc1s
					? "KTX2: ETC1S/BasisLZ textures require a Basis Universal transcoder"
					: "KTX2: UASTC/Basis textures require a Basis Universal transcoder");
		}
		const std::vector<std::byte> sgd =
			readRange(iodev, info.sgdByteOffset, info.sgdByteLength);
		BasisTranscodeRequest request;
		request.info = info;
		request.targetFormat = preferredTargetFormat;
		request.sgdBytes = sgd;
		request.levelData.reserve(parsed.levels.size());
		for (std::size_t index = 0; index < parsed.levels.size(); ++index)
			request.levelData.push_back(readLevelPayload(iodev, parsed, index));
		std::string errorMessage;
		if (!transcoder(request, destination, errorMessage)) {
			throw std::runtime_error("KTX2: Basis transcoder failed: "
				+ (errorMessage.empty() ? std::string("unknown error") : errorMessage));
		}
		return;
	}

	std::vector<std::vector<std::byte>> levels;
	levels.reserve(parsed.levels.size());
	for (std::size_t index = 0; index < parsed.levels.size(); ++index)
		levels.push_back(readLevelPayload(iodev, parsed, index));

	destination.setFormat(info.format);
	destination.setIsAnimated(false);

	if (info.volume) {
		for (unsigned mip = 0; mip < info.mipCount; ++mip) {
			const unsigned width = mipExtent(info.width, mip);
			const unsigned height = mipExtent(info.height, mip);
			const unsigned depth = mipExtent(info.depth, mip);
			const std::size_t sliceBytes = surfaceByteSize(info, width, height);
			for (unsigned z = 0; z < depth; ++z)
				copySlice(levels[mip], std::size_t(z) * sliceBytes, width, height, info,
						  destination);
		}
		return;
	}

	for (unsigned slice = 0; slice < info.arraySize; ++slice) {
		for (unsigned face = 0; face < info.faceCount; ++face) {
			for (unsigned mip = 0; mip < info.mipCount; ++mip) {
				const unsigned width = mipExtent(info.width, mip);
				const unsigned height = mipExtent(info.height, mip);
				const std::size_t perSurface = surfaceByteSize(info, width, height);
				const std::size_t index =
					static_cast<std::size_t>(slice) * info.faceCount + face;
				copySlice(levels[mip], index * perSurface, width, height, info, destination);
			}
		}
	}
}

}
}
}
}
