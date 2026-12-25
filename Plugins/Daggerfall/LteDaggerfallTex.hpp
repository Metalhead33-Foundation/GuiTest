#ifndef LTEDAGGERFALLTEX_HPP
#define LTEDAGGERFALLTEX_HPP
/**
 * @file LteDaggerfallTex.hpp
 * @brief Clean-room decoders for Daggerfall `PAL.PAL` / `OLDPAL.PAL` palettes and `TEXTURE.XXX`
 *        image records, producing `Lotte::Gfx::Rgba8Image`.
 *
 * @section ltedaggerfall_tex_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | decoded RGBA8 image | `Lotte::Gfx::Rgba8Image` (`LteImageDecode.hpp`) | a second pixel buffer |
 * | RGBA8 pixel | `Euph::Media::Image::PixelRGBA_U8` | a second pixel struct |
 * | little-endian reads | `Elv::Io::DataStream<Elv::Util::Endian::Little>` | raw pointer casts |
 */
#include <Daggerfall/DaggerfallLib.hpp>
#include <Lotte/GFX/LteImageDecode.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

namespace Lotte {
namespace Daggerfall {

/** @brief 256-entry RGB8 palette parsed from `PAL.PAL` (776 B) or `OLDPAL.PAL` (768 B). */
struct MH_DAGGERFALL_API DaggerfallPalette {
	/// @brief 256 tightly packed RGB8 triplets (768 bytes).
	std::array<std::uint8_t, 256u * 3u> rgb {};
	/// @brief Why parsing failed; empty on success.
	std::string error;

	/** @brief True when the palette parsed cleanly. */
	[[nodiscard]] bool isValid() const noexcept
	{
		return error.empty();
	}

	/**
	 * @brief Parses `PAL.PAL` (8-byte header + 768-byte RGB8) or raw 768-byte `OLDPAL.PAL`.
	 * @param bytes Palette file bytes.
	 * @return Decoded palette.
	 */
	[[nodiscard]] static DaggerfallPalette parse(std::span<const std::byte> bytes);
};

/** @brief One decoded `TEXTURE.XXX` record image. */
struct MH_DAGGERFALL_API DaggerfallTextureImage {
	/// @brief Decoded RGBA8 image.
	Lotte::Gfx::Rgba8Image image;
	/// @brief Width in texels.
	std::uint16_t width = 0;
	/// @brief Height in texels.
	std::uint16_t height = 0;
	/// @brief Why decoding failed; empty on success.
	std::string error;

	/** @brief True when @ref image is populated. */
	[[nodiscard]] bool isValid() const noexcept
	{
		return error.empty() && width > 0u && height > 0u;
	}

	/**
	 * @brief Decodes one uncompressed single-frame record from a `TEXTURE.XXX` file.
	 * @param bytes Whole `TEXTURE.XXX` file payload.
	 * @param recordIndex Zero-based record index.
	 * @param palette Palette used to expand 8-bit indices to RGB8.
	 * @return Decoded image; @ref error is non-empty on failure.
	 */
	[[nodiscard]] static DaggerfallTextureImage decodeRecord(std::span<const std::byte> bytes,
															 std::uint16_t recordIndex,
															 const DaggerfallPalette& palette);
};

} // namespace Daggerfall
} // namespace Lotte

#endif // LTEDAGGERFALLTEX_HPP
