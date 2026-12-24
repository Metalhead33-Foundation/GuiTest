#ifndef LTEIMAGEDECODE_HPP
#define LTEIMAGEDECODE_HPP
/**
 * @file LteImageDecode.hpp
 * @brief Decodes one encoded image payload from memory, dispatching on its format tag.
 *
 * Both FontPacker containers keep their payloads as *encoded images* rather than as raw
 * bytes: a `.wodf` glyph (`StoredCharacter::sdf`) and a `.wodi` level (`Mipmap::data`) are
 * the same kind of thing, and the tag that names the codec is the same fixed-width
 * `ImageFormatTag`. The font atlas decoded them with a private function inside
 * `LteFontAtlas.cpp`; the icon pipeline needs the identical decode for a stored vector
 * image, so the function moved here - one decoder, two callers, and Euphemy still owns every
 * codec.
 *
 * The format is chosen by `parseImagePayloadFormat`, which is the one place the tag strings
 * live (the "enums over strings" rule): a caller holds an `ImagePayloadFormat`, not a
 * `std::string` it has to compare itself.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/GFX/LteImageConvert.hpp>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace Lotte {
namespace Gfx {

/** @brief The codecs a FontPacker payload tag can name. */
enum class ImagePayloadFormat : std::uint8_t {
	Unknown, /**< Tag not recognised; @ref decodeImagePayload refuses it. */
	PNG,     /**< PNG, decoded by Euphemy's PNG decoder. */
	TGA,     /**< TGA, decoded by Euphemy's TGA reader. */
	JPEG,    /**< JPEG (tag `JPEG` or `JPG`). */
	WEBP     /**< WebP. */
};

/**
 * @brief Stable name of a payload format.
 * @param format Format to name.
 * @return `"PNG"`, `"TGA"`, `"JPEG"`, `"WEBP"`, or an empty string for
 *         @ref ImagePayloadFormat::Unknown.
 */
MH_LOTTE_API const char* imagePayloadFormatName(ImagePayloadFormat format) noexcept;

/**
 * @brief Resolves a FontPacker image-format tag.
 * @param format Tag as `PreprocessedFontFace::imageFormatName` reports it; case-insensitive.
 * @return The format, or @ref ImagePayloadFormat::Unknown.
 */
MH_LOTTE_API ImagePayloadFormat parseImagePayloadFormat(std::string_view format) noexcept;

/**
 * @brief True when @ref decodeImagePayload understands @p format.
 * @param format Tag to test.
 * @return True for a recognised codec.
 */
MH_LOTTE_API bool isImagePayloadFormat(std::string_view format) noexcept;

/**
 * @brief Decodes an encoded image payload into tightly packed RGBA8.
 * @param bytes Encoded file bytes, exactly as the container stores them.
 * @param format Format tag naming the codec; case-insensitive.
 * @return The decoded image.
 * @throws std::runtime_error When the bytes are empty, the tag names no codec, or the
 *         decoder refuses the payload. A glyph or icon whose payload cannot be read is a
 *         broken asset, not a case to paper over.
 */
MH_LOTTE_API Rgba8Image decodeImagePayload(std::span<const std::byte> bytes,
										   std::string_view format);

} // namespace Gfx
} // namespace Lotte

#endif // LTEIMAGEDECODE_HPP
