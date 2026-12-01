#include <Lotte/GFX/LtePingPong.hpp>

namespace Lotte {
namespace Gfx {

PingPong<Texture> createPingPongTexture(ResourceFactory& factory, Kld::TextureFormat format,
										std::uint16_t width, std::uint16_t height,
										TextureCreateOptions options)
{
	// Identical descriptions on purpose: the two sides are swapped into the same binding slot,
	// so a difference in size, format or mip count would show up as a pass that renders into a
	// differently shaped target every other frame.
	Texture first = factory.createTexture2D(format, width, height, nullptr, options);
	Texture second = factory.createTexture2D(format, width, height, nullptr, options);
	return PingPong<Texture>(std::move(first), std::move(second));
}

bool isValid(const PingPong<Texture>& textures) noexcept
{
	return textures.read().id() != 0 && textures.write().id() != 0;
}

bool isValid(
	const PingPong<Euph::Media::Image::Image2D<Euph::Media::Image::PixelRGBA_U8> >& images) noexcept
{
	using Euph::Media::Image::ImageDimensions;
	const ImageDimensions& first = images.read().getDimensions();
	const ImageDimensions& second = images.write().getDimensions();
	return first.width != 0 && first.height != 0 && first.width == second.width &&
		   first.height == second.height;
}

} // namespace Gfx
} // namespace Lotte
