/**
 * @file LteDaggerfallTex.cpp
 * @brief Clean-room decoders for Daggerfall `PAL.PAL` and `TEXTURE.XXX` image records.
 */
#include <Daggerfall/LteDaggerfallTex.hpp>
#include <Elvavena/Io/ElvDataStream.hpp>
#include <Euphemy/Io/EuphConstBufferDevice.hpp>
#include <cstring>

namespace Lotte {
namespace Daggerfall {
namespace {

using TexStream = Elv::Io::DataStream<Elv::Util::Endian::Little>;

constexpr std::size_t kPaletteBytes = 256u * 3u;
constexpr std::size_t kPalHeaderBytes = 8u;
constexpr std::size_t kTexHeaderBytes = 26u;
constexpr std::size_t kTexRecordHeaderBytes = 20u;
constexpr std::size_t kTexImageHeaderBytes = 28u;
constexpr std::size_t kUncompressedRowStride = 256u;

} // namespace

DaggerfallPalette DaggerfallPalette::parse(std::span<const std::byte> bytes)
{
	DaggerfallPalette pal;
	if (bytes.size() == kPaletteBytes) {
		std::memcpy(pal.rgb.data(), bytes.data(), kPaletteBytes);
		return pal;
	}
	if (bytes.size() >= kPalHeaderBytes + kPaletteBytes) {
		std::memcpy(pal.rgb.data(), bytes.data() + kPalHeaderBytes, kPaletteBytes);
		return pal;
	}
	pal.error = "Daggerfall palette is shorter than 768 bytes";
	return pal;
}

DaggerfallTextureImage DaggerfallTextureImage::decodeRecord(std::span<const std::byte> bytes,
															std::uint16_t recordIndex,
															const DaggerfallPalette& palette)
{
	DaggerfallTextureImage out;
	if (!palette.isValid()) {
		out.error = "invalid Daggerfall palette";
		return out;
	}
	if (bytes.size() < kTexHeaderBytes) {
		out.error = "TEXTURE file is shorter than its 26-byte header";
		return out;
	}

	Euph::Io::ConstBufferDevice device(bytes);
	TexStream stream(device);

	std::uint16_t recordCount = 0;
	stream >> recordCount;
	if (recordIndex >= recordCount) {
		out.error = "TEXTURE record index out of range";
		return out;
	}
	const std::size_t recHdrOffset = kTexHeaderBytes + std::size_t(recordIndex) * kTexRecordHeaderBytes;
	if (recHdrOffset + kTexRecordHeaderBytes > bytes.size()) {
		out.error = "TEXTURE record header runs past end of file";
		return out;
	}

	device.seek(static_cast<long>(recHdrOffset), Elv::Io::SeekOrigin::SET);
	std::int16_t type1 = 0;
	std::int32_t recordPos = 0;
	stream >> type1 >> recordPos;
	(void)type1;

	if (recordPos < 0 || static_cast<std::size_t>(recordPos) + kTexImageHeaderBytes > bytes.size()) {
		out.error = "TEXTURE record offset runs past end of file";
		return out;
	}

	device.seek(static_cast<long>(recordPos), Elv::Io::SeekOrigin::SET);
	std::int16_t ox = 0, oy = 0, w = 0, h = 0;
	std::uint16_t compression = 0;
	std::uint32_t recordSize = 0, dataOffset = 0;
	std::uint16_t isNormal = 0, frameCount = 0;
	stream >> ox >> oy >> w >> h >> compression >> recordSize >> dataOffset >> isNormal >> frameCount;
	(void)ox; (void)oy; (void)compression; (void)recordSize; (void)isNormal; (void)frameCount;

	if (w <= 0 || h <= 0 || w > 256 || h > 256) {
		out.error = "TEXTURE image dimensions out of range";
		return out;
	}

	const std::size_t pixelStart = static_cast<std::size_t>(recordPos) + dataOffset;
	const std::size_t needed = (h > 1 ? std::size_t(h - 1) * kUncompressedRowStride : 0u) + std::size_t(w);
	if (pixelStart + needed > bytes.size()) {
		out.error = "TEXTURE pixel payload runs past end of file";
		return out;
	}

	out.width = static_cast<std::uint16_t>(w);
	out.height = static_cast<std::uint16_t>(h);
	out.image = Lotte::Gfx::Rgba8Image(out.width, out.height);
	auto dst = out.image.getPixels();

	for (std::uint16_t y = 0; y < out.height; ++y) {
		const std::byte* row = bytes.data() + pixelStart + std::size_t(y) * kUncompressedRowStride;
		for (std::uint16_t x = 0; x < out.width; ++x) {
			const std::uint8_t idx = static_cast<std::uint8_t>(row[x]);
			const std::size_t p = std::size_t(idx) * 3u;
			dst[std::size_t(y) * out.width + x] = Euph::Media::Image::PixelRGBA_U8 {
				palette.rgb[p + 0u], palette.rgb[p + 1u], palette.rgb[p + 2u], 255u
			};
		}
	}
	return out;
}

} // namespace Daggerfall
} // namespace Lotte
