#ifndef LTEBUILDART_HPP
#define LTEBUILDART_HPP
/**
 * @file LteBuildArt.hpp
 * @brief Clean-room decoders for Build Engine `PALETTE.DAT` (256-entry 6-bit VGA palette) and
 *        `.ART` v1 tile packs (column-major 8-bit indexed textures), producing
 *        `Lotte::Gfx::Rgba8Image`.
 *
 * @section ltebuild_art_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | decoded RGBA8 image | `Lotte::Gfx::Rgba8Image` (`LteImageDecode.hpp`) | a second pixel buffer |
 * | RGBA8 pixel | `Euph::Media::Image::PixelRGBA_U8` | a second pixel struct |
 * | little-endian reads | `Elv::Io::DataStream<Elv::Util::Endian::Little>` | raw pointer casts |
 */
#include <Build/BuildLib.hpp>
#include <Lotte/GFX/LteImageDecode.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace Lotte {
namespace Build {

/** @brief 256-entry RGB8 palette decoded from a Build Engine `PALETTE.DAT`. */
struct MH_BUILD_API BuildPalette {
	/// @brief 256 tightly packed RGB8 triplets (768 bytes, expanded from 6-bit VGA values).
	std::array<std::uint8_t, 256u * 3u> rgb {};
	/// @brief Why parsing failed; empty on success.
	std::string error;

	/** @brief True when the palette decoded cleanly. */
	[[nodiscard]] bool isValid() const noexcept
	{
		return error.empty();
	}

	/**
	 * @brief Parses the leading 768-byte 6-bit VGA palette from `PALETTE.DAT`.
	 * @param bytes Whole or prefix bytes of `PALETTE.DAT` (at least 768 bytes).
	 * @return Decoded RGB8 palette.
	 */
	[[nodiscard]] static BuildPalette parse(std::span<const std::byte> bytes);
};

/** @brief One decoded Build `.ART` tile (transposed from column-major to row-major RGBA8). */
struct BuildTile {
	/// @brief Tile width in texels.
	std::uint16_t width = 0;
	/// @brief Tile height in texels.
	std::uint16_t height = 0;
	/// @brief Row-major RGBA8 image (palette index 255 decoded with alpha 0).
	Lotte::Gfx::Rgba8Image image;
};

/**
 * @brief Collection of decoded `.ART` tiles indexed by Build `picnum`.
 *
 * Call @ref loadArt once per `.ART` file (`TILES000.ART`, `TILES001.ART`, ...) to populate the
 * sparse tile table, then query tiles by `picnum` via @ref find.
 */
class MH_BUILD_API BuildArtBank {
public:
	/**
	 * @brief Parses one `.ART` v1 file and decodes its non-empty tiles using @p palette.
	 * @param bytes Whole `.ART` file payload.
	 * @param palette Palette used to expand 8-bit indices to RGBA8.
	 * @param errorOut Optional error string populated on failure.
	 * @return True when the `.ART` header and tile payloads were valid.
	 */
	bool loadArt(std::span<const std::byte> bytes, const BuildPalette& palette,
				 std::string* errorOut = nullptr);

	/** @brief Removes every loaded tile. */
	void clear() noexcept
	{
		tiles_.clear();
	}

	/** @brief Number of non-empty tiles currently loaded. */
	[[nodiscard]] std::size_t tileCount() const noexcept
	{
		return tiles_.size();
	}

	/**
	 * @brief Looks up a decoded tile by its Build `picnum`.
	 * @param picnum Tile number.
	 * @return Pointer to the tile, or null when absent or empty.
	 */
	[[nodiscard]] const BuildTile* find(std::uint32_t picnum) const noexcept;

private:
	std::unordered_map<std::uint32_t, BuildTile> tiles_;
};

} // namespace Build
} // namespace Lotte

#endif // LTEBUILDART_HPP
