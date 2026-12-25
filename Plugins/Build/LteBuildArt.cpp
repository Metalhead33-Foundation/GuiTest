/**
 * @file LteBuildArt.cpp
 * @brief Clean-room `PALETTE.DAT` and `.ART` v1 decoders for Build Engine levels.
 */
#include <Build/LteBuildArt.hpp>
#include <Elvavena/Io/ElvDataStream.hpp>
#include <Euphemy/Io/EuphConstBufferDevice.hpp>
#include <vector>

namespace Lotte {
namespace Build {
namespace {

using ArtStream = Elv::Io::DataStream<Elv::Util::Endian::Little>;

constexpr std::size_t kPaletteBytes = 256u * 3u;
constexpr std::uint32_t kArtVersion = 1u;
constexpr std::size_t kArtHeaderBytes = 16u;

/// @brief Expands a 6-bit VGA colour component (`0..63`) to full 8-bit (`0..255`).
std::uint8_t expandVga6(std::byte raw) noexcept
{
	const auto v = static_cast<std::uint8_t>(static_cast<std::uint8_t>(raw) & 0x3Fu);
	return static_cast<std::uint8_t>((v << 2u) | (v >> 4u));
}

} // namespace

BuildPalette BuildPalette::parse(std::span<const std::byte> bytes)
{
	BuildPalette pal;
	if (bytes.size() < kPaletteBytes) {
		pal.error = "PALETTE.DAT is shorter than 768 bytes";
		return pal;
	}
	for (std::size_t i = 0; i < kPaletteBytes; ++i)
		pal.rgb[i] = expandVga6(bytes[i]);
	return pal;
}

bool BuildArtBank::loadArt(std::span<const std::byte> bytes, const BuildPalette& palette,
						   std::string* errorOut)
{
	const auto fail = [&](const std::string& msg) {
		if (errorOut != nullptr)
			*errorOut = msg;
		return false;
	};
	if (!palette.isValid())
		return fail("invalid Build palette");
	if (bytes.size() < kArtHeaderBytes)
		return fail("ART file is shorter than its 16-byte header");

	Euph::Io::ConstBufferDevice device(bytes);
	ArtStream stream(device);

	std::uint32_t version = 0;
	std::uint32_t numTiles = 0;
	std::uint32_t tileStart = 0;
	std::uint32_t tileEnd = 0;
	stream >> version >> numTiles >> tileStart >> tileEnd;
	(void)numTiles;

	if (version != kArtVersion)
		return fail("unsupported ART version " + std::to_string(version));
	if (tileEnd < tileStart)
		return fail("ART tileEnd is less than tileStart");

	const std::uint32_t count = tileEnd - tileStart + 1u;
	const std::size_t tablesBytes = std::size_t(count) * (2u + 2u + 4u);
	if (kArtHeaderBytes + tablesBytes > bytes.size())
		return fail("ART dimension tables run past the end of the file");

	std::vector<std::int16_t> widths(count, 0);
	std::vector<std::int16_t> heights(count, 0);
	for (std::uint32_t i = 0; i < count; ++i)
		stream >> widths[i];
	for (std::uint32_t i = 0; i < count; ++i)
		stream >> heights[i];
	// Skip picanm[count] (4 bytes each).
	std::size_t pixelOffset = kArtHeaderBytes + tablesBytes;

	for (std::uint32_t i = 0; i < count; ++i) {
		const std::int16_t w = widths[i];
		const std::int16_t h = heights[i];
		if (w <= 0 || h <= 0)
			continue;
		const std::size_t pixelCount = std::size_t(w) * std::size_t(h);
		if (pixelOffset + pixelCount > bytes.size())
			return fail("ART tile " + std::to_string(tileStart + i) + " runs past end of file");

		BuildTile tile;
		tile.width = static_cast<std::uint16_t>(w);
		tile.height = static_cast<std::uint16_t>(h);
		tile.image = Lotte::Gfx::Rgba8Image(tile.width, tile.height);
		auto dst = tile.image.getPixels();
		const std::byte* src = bytes.data() + pixelOffset;

		// Build .ART tiles are stored column-major (`x * h + y`); transpose to row-major (`y * w + x`).
		for (std::uint16_t x = 0; x < tile.width; ++x) {
			const std::size_t colBase = std::size_t(x) * tile.height;
			for (std::uint16_t y = 0; y < tile.height; ++y) {
				const std::uint8_t idx = static_cast<std::uint8_t>(src[colBase + y]);
				const std::size_t p = std::size_t(idx) * 3u;
				const std::uint8_t alpha = (idx == 255u) ? 0u : 255u;
				dst[std::size_t(y) * tile.width + x] = Euph::Media::Image::PixelRGBA_U8 {
					palette.rgb[p + 0u], palette.rgb[p + 1u], palette.rgb[p + 2u], alpha
				};
			}
		}
		tiles_[tileStart + i] = std::move(tile);
		pixelOffset += pixelCount;
	}
	return true;
}

const BuildTile* BuildArtBank::find(std::uint32_t picnum) const noexcept
{
	const auto it = tiles_.find(picnum);
	return it != tiles_.end() ? &it->second : nullptr;
}

} // namespace Build
} // namespace Lotte
