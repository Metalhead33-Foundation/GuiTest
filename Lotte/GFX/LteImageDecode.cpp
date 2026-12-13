/**
 * @file LteImageDecode.cpp
 * @brief The payload decoder behind `Gfx::decodeImagePayload`.
 *
 * Every codec here is Euphemy's; this file only picks one from a format tag and normalises
 * the result through `Gfx::toRgba8`. It is the body of what used to be `decodePayload()` in
 * `LteFontAtlas.cpp`, moved so the font atlas and the icon payload reader share it.
 */
#include "LteImageDecode.hpp"
#include <Euphemy/Io/EuphMemoryDevice.hpp>
#include <Euphemy/Media/Image/EuphImageDecodeTarget.hpp>
#include <Euphemy/Media/Image/EuphJPEG.hpp>
#include <Euphemy/Media/Image/EuphPNG.hpp>
#include <Euphemy/Media/Image/EuphTGA.hpp>
#include <Euphemy/Media/Image/EuphWEBP.hpp>
#include <algorithm>
#include <cctype>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace Lotte {
namespace Gfx {

namespace {

/// @brief Upper-cases a tag so `png`, `Png` and `PNG` all resolve to the same codec.
std::string upperTag(std::string_view format)
{
	std::string tag(format);
	std::transform(tag.begin(), tag.end(), tag.begin(), [](unsigned char character) {
		return static_cast<char>(std::toupper(character));
	});
	return tag;
}

} // namespace

const char* imagePayloadFormatName(ImagePayloadFormat format) noexcept
{
	switch (format) {
	case ImagePayloadFormat::PNG: return "PNG";
	case ImagePayloadFormat::TGA: return "TGA";
	case ImagePayloadFormat::JPEG: return "JPEG";
	case ImagePayloadFormat::WEBP: return "WEBP";
	case ImagePayloadFormat::Unknown: break;
	}
	return "";
}

ImagePayloadFormat parseImagePayloadFormat(std::string_view format) noexcept
{
	const std::string tag = upperTag(format);
	if (tag == "PNG") return ImagePayloadFormat::PNG;
	if (tag == "TGA") return ImagePayloadFormat::TGA;
	if (tag == "JPEG" || tag == "JPG") return ImagePayloadFormat::JPEG;
	if (tag == "WEBP") return ImagePayloadFormat::WEBP;
	return ImagePayloadFormat::Unknown;
}

bool isImagePayloadFormat(std::string_view format) noexcept
{
	return parseImagePayloadFormat(format) != ImagePayloadFormat::Unknown;
}

Rgba8Image decodeImagePayload(std::span<const std::byte> bytes, std::string_view format)
{
	if (bytes.empty()) throw std::runtime_error("the payload has no bytes");
	const ImagePayloadFormat codec = parseImagePayloadFormat(format);
	if (codec == ImagePayloadFormat::Unknown)
		throw std::runtime_error("unsupported payload image format '" + upperTag(format) + "'");

	using namespace Euph::Media::Image;
	DecodeTarget target;
	switch (codec) {
	case ImagePayloadFormat::PNG: {
		Euph::Io::MemoryDevice device(Elv::Io::Mode::READ, std::vector<std::byte>(bytes.begin(), bytes.end()));
		PNG::decode(device, target);
		break;
	}
	case ImagePayloadFormat::TGA: {
		Euph::Io::MemoryDevice device(Elv::Io::Mode::READ, std::vector<std::byte>(bytes.begin(), bytes.end()));
		TGA::decode(device, target);
		break;
	}
	case ImagePayloadFormat::JPEG:
		if (!JPEG::decode(bytes, target)) throw std::runtime_error("JPEG payload decoding failed");
		break;
	case ImagePayloadFormat::WEBP:
		if (!WEBP::decode(bytes, target)) throw std::runtime_error("WebP payload decoding failed");
		break;
	case ImagePayloadFormat::Unknown:
		break;
	}
	return Lotte::Gfx::toRgba8(target);
}

} // namespace Gfx
} // namespace Lotte
