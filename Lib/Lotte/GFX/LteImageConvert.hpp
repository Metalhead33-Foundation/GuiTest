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
#include <glm/glm.hpp>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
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
 * @brief Alpha-composites one RGBA8 image over another, in kernel space.
 * @param target Destination image; writing outside it is ignored.
 * @param source Source image, tightly packed.
 * @param destination Top-left corner of the stamp in @p target.
 *
 * This is the "stamp an atlas element" primitive: both sides are typed images, so the blend
 * is two `toKernel` calls and one `fromKernel`, and the 8-bit quantisation stays the pixel
 * type's business. It lives here rather than in each atlas builder because the widget atlas
 * and the icon atlas would otherwise carry the same twenty lines each.
 */
inline void blitOver(Rgba8Image& target, const Rgba8Image& source, glm::uvec2 destination)
{
	const Euph::Media::Image::ImageDimensions& sourceDimensions = source.getDimensions();
	const Euph::Media::Image::ImageDimensions& targetDimensions = target.getDimensions();
	if (sourceDimensions.width == 0 || sourceDimensions.height == 0) return;
	const std::span<const Euph::Media::Image::PixelRGBA_U8> from = source.getPixels();
	std::span<Euph::Media::Image::PixelRGBA_U8> into = target.getPixels();
	for (std::uint32_t y = 0; y < sourceDimensions.height; ++y) {
		const std::uint32_t targetY = destination.y + y;
		if (targetY >= targetDimensions.height) break;
		for (std::uint32_t x = 0; x < sourceDimensions.width; ++x) {
			const std::uint32_t targetX = destination.x + x;
			if (targetX >= targetDimensions.width) break;
			glm::fvec4 sourceKernel;
			from[std::size_t(y) * sourceDimensions.width + x].toKernel(sourceKernel);
			Euph::Media::Image::PixelRGBA_U8& pixel =
				into[std::size_t(targetY) * targetDimensions.width + targetX];
			glm::fvec4 targetKernel;
			pixel.toKernel(targetKernel);
			const float alpha = sourceKernel.a;
			const float keep = 1.0f - alpha;
			pixel.fromKernel(glm::fvec4(sourceKernel.r * alpha + targetKernel.r * keep,
										sourceKernel.g * alpha + targetKernel.g * keep,
										sourceKernel.b * alpha + targetKernel.b * keep,
										alpha + targetKernel.a * keep));
		}
	}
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
