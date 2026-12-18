#ifndef EUPHIMAGECONVERT_HPP
#define EUPHIMAGECONVERT_HPP
/**
 * @file EuphImageConvert.hpp
 * @brief Converting a decoded image into the wide RGBA8 layout that most consumers want.
 *
 * A `DecodeTarget` carries whatever the container stored - a PNG is usually `RGBA8U`, a TGA
 * is often `BGRA8U`, a font glyph may be `R8U`. Everything that *mutates* or *composites*
 * pixels (GUI atlases, canvases, cursors) wants one predictable layout to write into, and
 * that layout is `Image2D<PixelRGBA_U8>`: four 8-bit channels, R,G,B,A in memory, alpha not
 * premultiplied.
 *
 * @section euph_image_convert_reuse Where this lives, and why
 *
 * The conversion is an image-format concern, so it belongs here rather than in the renderer
 * that first needed it: `Lotte` used to carry its own `Rgba8Image` struct and its own
 * `toRgba8`, which was a second image type plus a second format switch in a module that is
 * not supposed to know about container formats (`docs/REUSE.md` §5.2). This header is the
 * one owner.
 *
 * The sibling `fromDecodeTargetToImage()` (in `EuphImage.hpp`) maps a `DecodeTarget` to a
 * typed `Image2D` **without changing the format**; this file is the one that changes it, and
 * it is deliberately separate for that reason.
 *
 * Channels the source does not have are filled as follows: greyscale and two-channel images
 * get the same value in R, G and B (greyscale) or 255 in B (two-channel), and every format
 * without alpha gets 255 in the alpha channel.
 */
#include <Euphemy/Config/EuphLib.hpp>
#include <Euphemy/Media/Image/EuphImage.hpp>
#include <cstddef>
#include <optional>

namespace Euph {
namespace Media {
namespace Image {

/**
 * @brief True when @ref toRgba8 understands @p format.
 * @param format Format to test.
 * @return False for block-compressed, floating-point, depth and indexed formats.
 *
 * A caller can use this to choose a different path instead of receiving a failed
 * conversion: a compressed texture should be uploaded as it is, not expanded on the CPU.
 */
[[nodiscard]] MH_EUPH_API bool isRgba8Convertible(Format format) noexcept;

/**
 * @brief Converts the first frame of @p source into a tightly packed RGBA8 image.
 * @param source Decoded image; only frame 0 is read.
 * @return The converted image, or `std::nullopt` when the format is not convertible, the
 *         target has no frames, the frame has zero extents, or the frame storage is shorter
 *         than its declared stride and height.
 *
 * An indexed target is expanded through its palette when one is present, so PNG/GIF/TGA
 * palette images take the same path as direct-colour ones.
 *
 * The result is a real `Image2D`, so a caller gets the dimensions, the pixel span and the
 * kernel conversions from the same type every other image path uses.
 */
[[nodiscard]] MH_EUPH_API std::optional<Image2D<PixelRGBA_U8>> toRgba8(
	const DecodeTarget& source);

} // namespace Image
} // namespace Media
} // namespace Euph

#endif // EUPHIMAGECONVERT_HPP
