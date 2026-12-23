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
	const Frame& frame = source.getFrame(0);
	if (frame.width == 0 || frame.height == 0)
		return std::nullopt;
	const Format format = source.getFormat();
	if (format == Format::INDEXED) {
		// An indexed image is one byte per pixel plus a palette. Expand it here so a PNG/GIF
		// palette becomes the same RGBA8 surface every other decoder path produces.
		const std::optional<Palette>& palette = source.getPalette();
		if (!palette || palette->data.empty())
			return std::nullopt;
		const std::size_t palettePixelBytes = pixelByteSize(palette->format);
		if (palettePixelBytes < 3 || palettePixelBytes > 4)
			return std::nullopt;
		const std::size_t paletteEntries = palette->data.size() / palettePixelBytes;
		if (paletteEntries == 0)
			return std::nullopt;
		const std::size_t sourceStride = frame.stride != 0
			? std::size_t(frame.stride) : std::size_t(frame.width);
		if (frame.data.size() < sourceStride * std::size_t(frame.height))
			return std::nullopt;
		Image2D<PixelRGBA_U8> result(frame.width, frame.height);
		std::span<PixelRGBA_U8> destination = result.getPixels();
		const auto* indices = reinterpret_cast<const std::uint8_t*>(frame.data.data());
		const auto* colours = reinterpret_cast<const std::uint8_t*>(palette->data.data());
		const bool bgr = palette->format == Format::BGR8U || palette->format == Format::BGRA8U;
		for (unsigned y = 0; y < frame.height; ++y) {
			const std::uint8_t* row = indices + std::size_t(y) * sourceStride;
			for (unsigned x = 0; x < frame.width; ++x) {
				PixelRGBA_U8& pixel = destination[std::size_t(y) * frame.width + x];
				const std::uint8_t index = row[x];
				if (index >= paletteEntries) {
					pixel = PixelRGBA_U8 { 0, 0, 0, 0 };
					continue;
				}
				const std::uint8_t* entry = colours + std::size_t(index) * palettePixelBytes;
				pixel.r = entry[bgr ? 2 : 0];
				pixel.g = entry[1];
				pixel.b = entry[bgr ? 0 : 2];
				pixel.a = palettePixelBytes == 4 ? entry[3] : 255;
			}
		}
		return result;
	}
	if (!isRgba8Convertible(format))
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
