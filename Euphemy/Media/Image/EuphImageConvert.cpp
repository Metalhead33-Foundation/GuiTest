#include <Euphemy/Media/Image/EuphImageConvert.hpp>
#include <cstdint>
#include <cstring>

namespace Euph {
namespace Media {
namespace Image {

bool isRgba8Convertible(Format format) noexcept
{
	switch (format) {
		case Format::RGBA8U:
		case Format::BGRA8U:
		case Format::RGB8U:
		case Format::BGR8U:
		case Format::RG8U:
		case Format::R8U:
			return true;
		default:
			return false;
	}
}

std::optional<Image2D<PixelRGBA_U8>> toRgba8(const DecodeTarget& source)
{
	if (source.getFrames().empty())
		return std::nullopt;
	const Format format = source.getFormat();
	if (!isRgba8Convertible(format))
		return std::nullopt;
	const Frame& frame = source.getFrame(0);
	if (frame.width == 0 || frame.height == 0)
		return std::nullopt;
	const std::size_t sourceStride = frame.stride != 0
		? std::size_t(frame.stride)
		: std::size_t(frame.width) * pixelByteSize(format);
	if (frame.data.size() < sourceStride * std::size_t(frame.height))
		return std::nullopt;

	Image2D<PixelRGBA_U8> result(frame.width, frame.height);
	std::span<PixelRGBA_U8> destination = result.getPixels();
	const auto* sourceBytes = reinterpret_cast<const std::uint8_t*>(frame.data.data());
	const std::size_t step = pixelByteSize(format);
	for (unsigned y = 0; y < frame.height; ++y) {
		const std::uint8_t* row = sourceBytes + std::size_t(y) * sourceStride;
		for (unsigned x = 0; x < frame.width; ++x) {
			PixelRGBA_U8& pixel = destination[std::size_t(y) * frame.width + x];
			switch (format) {
				case Format::RGBA8U:
					pixel.r = row[0];
					pixel.g = row[1];
					pixel.b = row[2];
					pixel.a = row[3];
					break;
				case Format::BGRA8U:
					pixel.b = row[0];
					pixel.g = row[1];
					pixel.r = row[2];
					pixel.a = row[3];
					break;
				case Format::RGB8U:
					pixel.r = row[0];
					pixel.g = row[1];
					pixel.b = row[2];
					pixel.a = 255;
					break;
				case Format::BGR8U:
					pixel.b = row[0];
					pixel.g = row[1];
					pixel.r = row[2];
					pixel.a = 255;
					break;
				case Format::RG8U:
					pixel.r = row[0];
					pixel.g = row[1];
					pixel.b = 255;
					pixel.a = 255;
					break;
				case Format::R8U:
					pixel.r = row[0];
					pixel.g = row[0];
					pixel.b = row[0];
					pixel.a = 255;
					break;
				default:
					// isRgba8Convertible() already rejected everything else.
					break;
			}
			row += step;
		}
	}
	return result;
}

} // namespace Image
} // namespace Media
} // namespace Euph
