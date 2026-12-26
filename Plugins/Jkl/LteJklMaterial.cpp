/**
 * @file LteJklMaterial.cpp
 * @brief Clean-room `.cmp` colourmap and `.mat` texture decoders.
 */
#include <Jkl/LteJklMaterial.hpp>
#include <Elvavena/Io/ElvDataStream.hpp>
#include <Euphemy/Io/EuphConstBufferDevice.hpp>
#include <algorithm>
#include <cstring>

namespace Lotte {
namespace Jkl {
namespace {

using MatStream = Elv::Io::DataStream<Elv::Util::Endian::Little>;

constexpr std::uint32_t kCmpMagic = 0x20504D43u; // "CMP "
constexpr std::uint32_t kCmpVersion = 30u;
constexpr std::size_t kCmpHeaderBytes = 64u;
constexpr std::size_t kCmpPaletteBytes = 256u * 3u;

constexpr std::uint32_t kMatMagic = 0x2054414Du; // "MAT "
constexpr std::uint32_t kMatVersion = 50u;
constexpr std::size_t kMatHeaderBytes = 76u;
constexpr std::size_t kMatRecordBytes = 40u;
constexpr std::size_t kMatMipHeaderBytes = 24u;

/// @brief Scales a bit-field value of @p bits width to `[0, 255]`.
std::uint8_t expandBits(std::uint32_t value, std::uint32_t bits) noexcept
{
	if (bits == 0u)
		return 0u;
	if (bits >= 8u)
		return static_cast<std::uint8_t>(value >> (bits - 8u));
	const std::uint32_t maxVal = (1u << bits) - 1u;
	return static_cast<std::uint8_t>((value * 255u + (maxVal / 2u)) / maxVal);
}

} // namespace

JklColormap JklColormap::parse(std::span<const std::byte> bytes)
{
	JklColormap cmp;
	if (bytes.size() < kCmpHeaderBytes + kCmpPaletteBytes) {
		cmp.error = "CMP file is shorter than its header and palette";
		return cmp;
	}
	Euph::Io::ConstBufferDevice device(bytes);
	MatStream stream(device);

	std::uint32_t magic = 0;
	std::uint32_t version = 0;
	std::uint32_t transparency = 0;
	stream >> magic >> version >> transparency;
	if (magic != kCmpMagic) {
		cmp.error = "not a CMP colourmap (bad magic)";
		return cmp;
	}
	if (version != kCmpVersion) {
		cmp.error = "unsupported CMP version " + std::to_string(version);
		return cmp;
	}
	cmp.hasTransparency = transparency != 0u;
	std::memcpy(cmp.palette.data(), bytes.data() + kCmpHeaderBytes, kCmpPaletteBytes);
	return cmp;
}

JklMaterialImage JklMaterialImage::decode(std::span<const std::byte> bytes,
										  const JklColormap* colormap)
{
	JklMaterialImage out;
	if (bytes.size() < kMatHeaderBytes) {
		out.error = "MAT file is shorter than its header";
		return out;
	}
	Euph::Io::ConstBufferDevice device(bytes);
	MatStream stream(device);

	std::uint32_t magic = 0;
	std::uint32_t version = 0;
	std::uint32_t type = 0;
	std::uint32_t numRecords = 0;
	std::uint32_t numTextures = 0;
	std::uint32_t colorMode = 0;
	std::uint32_t bpp = 0;
	std::uint32_t redBpp = 0, greenBpp = 0, blueBpp = 0;
	std::uint32_t redShl = 0, greenShl = 0, blueShl = 0;
	std::uint32_t redShr = 0, greenShr = 0, blueShr = 0;
	std::uint32_t pad[3] {};
	stream >> magic >> version >> type >> numRecords >> numTextures >> colorMode >> bpp
		   >> redBpp >> greenBpp >> blueBpp
		   >> redShl >> greenShl >> blueShl
		   >> redShr >> greenShr >> blueShr
		   >> pad[0] >> pad[1] >> pad[2];

	if (magic != kMatMagic) {
		out.error = "not a MAT file (bad magic)";
		return out;
	}
	if (version != kMatVersion) {
		out.error = "unsupported MAT version " + std::to_string(version);
		return out;
	}
	if (numRecords == 0u) {
		out.error = "MAT file has no records";
		return out;
	}

	const std::size_t recordsOffset = kMatHeaderBytes;
	const std::size_t recordsEnd = recordsOffset + std::size_t(numRecords) * kMatRecordBytes;
	if (recordsEnd > bytes.size()) {
		out.error = "MAT records run past the end of the file";
		return out;
	}

	// Type 0: solid colour material (palette index stored in record field 1).
	if (type == 0u || numTextures == 0u) {
		device.seek(static_cast<long>(recordsOffset), Elv::Io::SeekOrigin::SET);
		std::uint32_t recType = 0;
		std::uint32_t colorIndex = 0;
		stream >> recType >> colorIndex;
		out.width = 1u;
		out.height = 1u;
		out.image = Lotte::Gfx::Rgba8Image(1u, 1u);
		auto pixels = out.image.getPixels();
		if (colormap != nullptr && colormap->isValid()) {
			const std::size_t idx = std::size_t(colorIndex & 0xFFu) * 3u;
			pixels[0] = Euph::Media::Image::PixelRGBA_U8 {
				colormap->palette[idx + 0u], colormap->palette[idx + 1u],
				colormap->palette[idx + 2u], 255u
			};
		} else {
			const auto v = static_cast<std::uint8_t>(colorIndex & 0xFFu);
			pixels[0] = Euph::Media::Image::PixelRGBA_U8 { v, v, v, 255u };
		}
		return out;
	}

	if (recordsEnd + kMatMipHeaderBytes > bytes.size()) {
		out.error = "MAT mipmap header runs past the end of the file";
		return out;
	}
	device.seek(static_cast<long>(recordsEnd), Elv::Io::SeekOrigin::SET);
	std::uint32_t width = 0;
	std::uint32_t height = 0;
	std::uint32_t transparent = 0;
	std::uint32_t mipPad[2] {};
	std::uint32_t numMipmaps = 0;
	stream >> width >> height >> transparent >> mipPad[0] >> mipPad[1] >> numMipmaps;

	if (width == 0u || height == 0u || width > 4096u || height > 4096u) {
		out.error = "MAT mipmap dimensions are out of range";
		return out;
	}
	const std::size_t bytesPerPixel = (bpp == 16u) ? 2u : 1u;
	const std::size_t pixelBytes = std::size_t(width) * height * bytesPerPixel;
	const std::size_t pixelOffset = recordsEnd + kMatMipHeaderBytes;
	if (pixelOffset + pixelBytes > bytes.size()) {
		out.error = "MAT pixel payload runs past the end of the file";
		return out;
	}

	out.width = width;
	out.height = height;
	out.image = Lotte::Gfx::Rgba8Image(width, height);
	auto dst = out.image.getPixels();
	const std::byte* src = bytes.data() + pixelOffset;

	if (bpp == 16u) {
		const bool hasValidShifts = (redBpp > 0u && redBpp <= 8u && greenBpp > 0u && greenBpp <= 8u
									 && blueBpp > 0u && blueBpp <= 8u);
		const std::uint32_t rBits = hasValidShifts ? redBpp : 5u;
		const std::uint32_t gBits = hasValidShifts ? greenBpp : 6u;
		const std::uint32_t bBits = hasValidShifts ? blueBpp : 5u;
		const std::uint32_t rShl = hasValidShifts ? redShl : 11u;
		const std::uint32_t gShl = hasValidShifts ? greenShl : 5u;
		const std::uint32_t bShl = hasValidShifts ? blueShl : 0u;
		const std::uint32_t rMask = (1u << rBits) - 1u;
		const std::uint32_t gMask = (1u << gBits) - 1u;
		const std::uint32_t bMask = (1u << bBits) - 1u;
		for (std::size_t i = 0; i < std::size_t(width) * height; ++i) {
			const std::uint16_t packed = static_cast<std::uint16_t>(
				static_cast<std::uint8_t>(src[i * 2u]) |
				(static_cast<std::uint16_t>(static_cast<std::uint8_t>(src[i * 2u + 1u])) << 8u));
			const std::uint8_t r = expandBits((packed >> rShl) & rMask, rBits);
			const std::uint8_t g = expandBits((packed >> gShl) & gMask, gBits);
			const std::uint8_t b = expandBits((packed >> bShl) & bMask, bBits);
			dst[i] = Euph::Media::Image::PixelRGBA_U8 { r, g, b, 255u };
		}
	} else {
		for (std::size_t i = 0; i < std::size_t(width) * height; ++i) {
			const std::uint8_t index = static_cast<std::uint8_t>(src[i]);
			if (colormap != nullptr && colormap->isValid()) {
				const std::size_t p = std::size_t(index) * 3u;
				const std::uint8_t alpha = (transparent != 0u && index == 0u) ? 0u : 255u;
				if (alpha < 255u)
					out.hasTransparency = true;
				dst[i] = Euph::Media::Image::PixelRGBA_U8 {
					colormap->palette[p + 0u], colormap->palette[p + 1u],
					colormap->palette[p + 2u], alpha
				};
			} else {
				dst[i] = Euph::Media::Image::PixelRGBA_U8 { index, index, index, 255u };
			}
		}
	}
	return out;
}

} // namespace Jkl
} // namespace Lotte
