#ifndef LTEIMAGECONVERT_HPP
#define LTEIMAGECONVERT_HPP
/**
 * @file LteImageConvert.hpp
 * @brief The GUI's RGBA8 image name, aliased onto Euphemy's typed image.
 *
 * This header used to own a struct (`Rgba8Image` with a `std::vector<std::uint8_t>`) and a
 * format switch (`toRgba8`) - a second image type and a second decoder in a module that is
 * not supposed to know about container formats (`docs/REUSE.md` §5.2). Both are gone:
 *
 * - the layout is `Euph::Media::Image::Image2D<PixelRGBA_U8>`, so a GUI surface has the same
 *   dimensions, pixel span, painter and kernel conversions as every other image in the tree;
 * - the conversion is `Euph::Media::Image::toRgba8`, which lives in Euphemy because that is
 *   where image formats belong.
 *
 * What remains here is the name the GUI code uses and the throwing boundary Lotte's callers
 * expect: Euphemy reports an impossible conversion with `std::nullopt`, a GUI constructor
 * should fail loudly.
 */
#include <Euphemy/Media/Image/EuphImage.hpp>
#include <Euphemy/Media/Image/EuphImageConvert.hpp>
#include <cstddef>
#include <optional>
#include <stdexcept>
#include <utility>

namespace Lotte {
namespace Gfx {

/** @brief The RGBA8 surface the GUI mutates; Euphemy's typed image, not a Lotte struct. */
using Rgba8Image = Euph::Media::Image::Image2D<Euph::Media::Image::PixelRGBA_U8>;

/** @brief Bytes per pixel of the Kaldi/Euphemy format @p format. */
inline std::size_t bytesPerPixel(Euph::Media::Image::Format format) noexcept
{
	return Euph::Media::Image::pixelByteSize(format);
}

/** @brief True when @ref toRgba8 understands @p format. */
inline bool isRgba8Convertible(Euph::Media::Image::Format format) noexcept
{
	return Euph::Media::Image::isRgba8Convertible(format);
}

/**
 * @brief Converts the first frame of @p source into a tightly packed RGBA8 image.
 * @param source Decoded image; only frame 0 is read.
 * @return The converted image.
 * @throws std::invalid_argument When the format cannot become RGBA8, or the frame is
 *         unusable. A caller that feeds a compressed or floating-point image here has a
 *         bug, not a fallback case.
 */
inline Rgba8Image toRgba8(const Euph::Media::Image::DecodeTarget& source)
{
	std::optional<Rgba8Image> converted = Euph::Media::Image::toRgba8(source);
	if (!converted)
		throw std::invalid_argument("toRgba8: the image cannot be converted to RGBA8");
	return std::move(*converted);
}

} // namespace Gfx
} // namespace Lotte

#endif // LTEIMAGECONVERT_HPP
