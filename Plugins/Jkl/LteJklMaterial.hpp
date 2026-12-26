#ifndef LTEJKLMATERIAL_HPP
#define LTEJKLMATERIAL_HPP
/**
 * @file LteJklMaterial.hpp
 * @brief Clean-room decoders for Sith-engine `.cmp` colourmaps (256-entry RGB palettes) and
 *        `.mat` texture files (8-bit indexed and 16-bit RGB/RGBA), producing `Lotte::Gfx::Rgba8Image`.
 *
 * @section ltejkl_material_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | decoded RGBA8 image | `Lotte::Gfx::Rgba8Image` (`LteImageDecode.hpp`) | a second pixel buffer |
 * | RGBA8 pixel | `Euph::Media::Image::PixelRGBA_U8` | a second pixel struct |
 * | little-endian reads | `Elv::Io::DataStream<Elv::Util::Endian::Little>` | raw pointer casts |
 */
#include <Jkl/JklLib.hpp>
#include <Lotte/GFX/LteImageDecode.hpp>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>

namespace Lotte {
namespace Jkl {

/**
 * @brief One decoded `.cmp` colourmap: 256 RGB8 palette entries.
 */
struct MH_JKL_API JklColormap {
	/// @brief 256 tightly packed RGB triplets (768 bytes).
	std::array<std::uint8_t, 256u * 3u> palette {};
	/// @brief Whether palette index 0 is transparent according to the header.
	bool hasTransparency = false;
	/// @brief Why parsing failed; empty on success.
	std::string error;

	/** @brief True when the colourmap parsed. */
	[[nodiscard]] bool isValid() const noexcept
	{
		return error.empty();
	}

	/**
	 * @brief Decodes one `.cmp` file image.
	 * @param bytes Whole `.cmp` payload.
	 * @return The decoded colourmap; @ref error is non-empty on failure.
	 */
	[[nodiscard]] static JklColormap parse(std::span<const std::byte> bytes);
};

/**
 * @brief One decoded `.mat` material: its mip-0 RGBA8 image and original dimensions.
 */
struct MH_JKL_API JklMaterialImage {
	/// @brief Decoded mip-0 image (or 1x1 solid colour for type-0 colour materials).
	Lotte::Gfx::Rgba8Image image;
	/// @brief Original texture width in texels (used to normalize `.jkl` texel UVs).
	std::uint32_t width = 0;
	/// @brief Original texture height in texels.
	std::uint32_t height = 0;
	/// @brief True when the decoded image contains at least one transparent pixel (alpha < 255).
	bool hasTransparency = false;
	/// @brief Why decoding failed; empty on success.
	std::string error;

	/** @brief True when @ref image is populated. */
	[[nodiscard]] bool isValid() const noexcept
	{
		return error.empty() && width > 0u && height > 0u;
	}

	/**
	 * @brief Decodes one `.mat` file image into an RGBA8 image.
	 * @param bytes Whole `.mat` payload.
	 * @param colormap Palette used for 8-bit indexed materials; may be null for 16-bit materials.
	 * @return Decoded material image; @ref error is non-empty on failure.
	 */
	[[nodiscard]] static JklMaterialImage decode(std::span<const std::byte> bytes,
												 const JklColormap* colormap = nullptr);
};

} // namespace Jkl
} // namespace Lotte

#endif // LTEJKLMATERIAL_HPP
