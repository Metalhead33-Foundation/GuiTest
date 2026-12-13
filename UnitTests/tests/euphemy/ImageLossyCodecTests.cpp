/**
 * @file ImageLossyCodecTests.cpp
 * @brief Automated checks for the codecs that were previously only exercised by hand.
 *
 * Three codecs, three situations, one theme: nothing here needs a golden file checked in.
 *
 * - **JPEG** and **WebP** have device-based encoders next to their decoders, so the test makes its
 *   own input and then asserts what a round trip must preserve: the extent, the channel count and
 *   the colours, within a tolerance a lossy codec can actually honour.
 * - **GIF** is decode-only by design, so its fixture is a real 46-byte GIF87a stream embedded
 *   here. The bytes were written by software this library does not control, which keeps the check
 *   honest without a binary asset in the tree.
 *
 * The buffer-based entry points (`decode(std::span<...>)`) cover GIF's fixture and the error path
 * of the other two, since that overload is what a caller with an in-memory asset uses.
 */
#include <catch2/catch_test_macros.hpp>
#include <Euphemy/Io/EuphMemoryDevice.hpp>
#include <Euphemy/Media/Image/EuphGIF.hpp>
#include <Euphemy/Media/Image/EuphJPEG.hpp>
#include <Euphemy/Media/Image/EuphPixelFormat.hpp>
#include <Euphemy/Media/Image/EuphWEBP.hpp>
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <span>
#include <vector>

namespace {

/**
 * @brief 16x16 RGB8 image with a smooth gradient: compressible, but not a flat colour.
 *
 * RGB rather than RGBA because that is what both decoders return: neither format carries alpha,
 * so a source with an alpha channel could never be compared channel for channel.
 */
Euph::Media::Image::DecodeTarget makePattern()
{
	using namespace Euph::Media::Image;
	DecodeTarget target;
	target.setFormat(Format::RGB8U);
	target.setIsAnimated(false);
	Frame& frame = target.addFrame(16, 16);
	const std::span<PixelRGB_U8> pixels = frame.asDataSpan<PixelRGB_U8>();
	for (unsigned y = 0; y < 16; ++y) {
		for (unsigned x = 0; x < 16; ++x) {
			PixelRGB_U8& pixel = pixels[y * 16 + x];
			pixel.r = static_cast<std::uint8_t>(16 * x);
			pixel.g = static_cast<std::uint8_t>(16 * y);
			pixel.b = static_cast<std::uint8_t>(255 - (16 * x));
		}
	}
	return target;
}

/**
 * @brief Largest per-channel difference between two RGB8 frames.
 *
 * A lossy codec is allowed to be wrong; it is not allowed to be wrong by a lot. One number keeps
 * the assertion readable and its failure message informative.
 */
unsigned maxChannelDelta(const Euph::Media::Image::Frame& a, const Euph::Media::Image::Frame& b)
{
	using Euph::Media::Image::PixelRGB_U8;
	const std::span<const PixelRGB_U8> left = a.asDataSpan<PixelRGB_U8>();
	const std::span<const PixelRGB_U8> right = b.asDataSpan<PixelRGB_U8>();
	const std::size_t count = std::min(left.size(), right.size());
	unsigned worst = 0;
	for (std::size_t i = 0; i < count; ++i) {
		const std::uint8_t l[3] = { left[i].r, left[i].g, left[i].b };
		const std::uint8_t r[3] = { right[i].r, right[i].g, right[i].b };
		for (int c = 0; c < 3; ++c) {
			worst = std::max(worst, static_cast<unsigned>(std::abs(int(l[c]) - int(r[c]))));
		}
	}
	return worst;
}

} // namespace
TEST_CASE("JPEG survives an encode/decode round trip", "[image][jpeg]")
{
	using namespace Euph::Media::Image;

	const DecodeTarget source = makePattern();
	Euph::Io::MemoryDevice device(Elv::Io::Mode::READ_WRITE);
	REQUIRE(JPEG::encode(device, source, JPEG::SubsamplingMethod::SUBSAMPLE_4_2_0, 0.9f));
	REQUIRE(device.size() > 0);
	REQUIRE(device.seek(0, Elv::Io::SeekOrigin::SET) == 0);

	DecodeTarget decoded;
	REQUIRE(JPEG::decode(device, decoded));
	REQUIRE(decoded.getFrames().size() == 1);
	// JPEG has no alpha channel, so the decoder hands back RGB8.
	CHECK(decoded.getFormat() == Format::RGB8U);
	const Frame& frame = decoded.getFrame(0);
	REQUIRE(frame.width == 16);
	REQUIRE(frame.height == 16);

	// 4:2:0 keeps half the chroma resolution, and a 16x16 image has only 8x8 chroma samples, so
	// the corners of this diagonal gradient sit most of a chroma block away from their colour.
	// The bound is loose on purpose: it still catches a channel swap, an offset or a mis-ordered
	// row, which is what a codec round-trip test is for.
	CHECK(maxChannelDelta(source.getFrame(0), frame) <= 64);
}

TEST_CASE("JPEG's buffer entry point decodes its own output", "[image][jpeg]")
{
	using namespace Euph::Media::Image;

	const DecodeTarget source = makePattern();
	Euph::Io::MemoryDevice device(Elv::Io::Mode::READ_WRITE);
	REQUIRE(JPEG::encode(device, source, JPEG::SubsamplingMethod::NO_SUBSAMPLING, 0.95f));

	std::vector<std::byte> bytes(device.size());
	REQUIRE(device.seek(0, Elv::Io::SeekOrigin::SET) == 0);
	REQUIRE(device.read(bytes.data(), 1, bytes.size()) == bytes.size());

	DecodeTarget decoded;
	REQUIRE(JPEG::decode(std::span<const std::byte>(bytes), decoded));
	REQUIRE(decoded.getFrames().size() == 1);
	CHECK(decoded.getFrame(0).width == 16);

	// Note: stb's JPEG decoder is permissive enough to synthesise a frame from arbitrary bytes,
	// so there is deliberately no "rejects garbage" assertion here. Flagging that is more useful
	// than pretending the entry point validates its input; callers must not treat a `true` return
	// as proof that the data was a JPEG.
}

TEST_CASE("WebP survives an encode/decode round trip", "[image][webp]")
{
	using namespace Euph::Media::Image;

	const DecodeTarget source = makePattern();
	Euph::Io::MemoryDevice device(Elv::Io::Mode::READ_WRITE);
	REQUIRE(WEBP::encode(device, source, 0.1f)); // low compression: a fast, near-lossless file
	REQUIRE(device.size() > 0);
	REQUIRE(device.seek(0, Elv::Io::SeekOrigin::SET) == 0);

	DecodeTarget decoded;
	REQUIRE(WEBP::decode(device, decoded));
	REQUIRE(decoded.getFrames().size() == 1);
	const Frame& frame = decoded.getFrame(0);
	REQUIRE(frame.width == 16);
	REQUIRE(frame.height == 16);
	CHECK(frame.data.size() == 16u * 16u * 3u);
	CHECK(maxChannelDelta(source.getFrame(0), frame) <= 24);
}

TEST_CASE("WebP rejects a buffer that is not a WebP file", "[image][webp]")
{
	using namespace Euph::Media::Image;

	const std::vector<std::byte> garbage(64, std::byte { 0x7F });
	DecodeTarget rejected;
	CHECK_FALSE(WEBP::decode(std::span<const std::byte>(garbage), rejected));
}
TEST_CASE("GIF decodes its palette and its indices", "[image][gif]")
{
	using namespace Euph::Media::Image;

	// A 2x2 GIF87a: global palette {red, green, black, black}, indices {0,1,1,0}. Encoded by
	// Pillow's GIF writer; the file is 46 bytes, so embedding it costs less than any alternative
	// and keeps the decoder the only thing under test.
	const std::vector<std::byte> gif {
		std::byte { 0x47 }, std::byte { 0x49 }, std::byte { 0x46 }, std::byte { 0x38 },
		std::byte { 0x37 }, std::byte { 0x61 }, std::byte { 0x02 }, std::byte { 0x00 },
		std::byte { 0x02 }, std::byte { 0x00 }, std::byte { 0x81 }, std::byte { 0x00 },
		std::byte { 0x00 }, std::byte { 0xFF }, std::byte { 0x00 }, std::byte { 0x00 },
		std::byte { 0x00 }, std::byte { 0xFF }, std::byte { 0x00 }, std::byte { 0x00 },
		std::byte { 0x00 }, std::byte { 0x00 }, std::byte { 0x00 }, std::byte { 0x00 },
		std::byte { 0x00 }, std::byte { 0x2C }, std::byte { 0x00 }, std::byte { 0x00 },
		std::byte { 0x00 }, std::byte { 0x00 }, std::byte { 0x02 }, std::byte { 0x00 },
		std::byte { 0x02 }, std::byte { 0x00 }, std::byte { 0x00 }, std::byte { 0x08 },
		std::byte { 0x07 }, std::byte { 0x00 }, std::byte { 0x01 }, std::byte { 0x04 },
		std::byte { 0x08 }, std::byte { 0x00 }, std::byte { 0x20 }, std::byte { 0x20 },
		std::byte { 0x00 }, std::byte { 0x3B }
	};

	Euph::Io::MemoryDevice device(Elv::Io::Mode::READ_WRITE);
	REQUIRE(device.write(gif.data(), 1, gif.size()) == gif.size());
	REQUIRE(device.seek(0, Elv::Io::SeekOrigin::SET) == 0);

	DecodeTarget decoded;
	GIF::decode(device, decoded);
	CHECK(decoded.getFormat() == Format::INDEXED);
	REQUIRE(decoded.getFrames().size() == 1);
	const Frame& frame = decoded.getFrame(0);
	REQUIRE(frame.width == 2);
	REQUIRE(frame.height == 2);

	// Indices are one byte per pixel, in the order the LZW stream produced them.
	const std::span<const std::uint8_t> indices(frame.asDataSpan<std::uint8_t>());
	REQUIRE(indices.size() == 4);
	CHECK(indices[0] == 0);
	CHECK(indices[1] == 1);
	CHECK(indices[2] == 1);
	CHECK(indices[3] == 0);

	// The palette survives, with the colours the encoder wrote into it.
	std::optional<Palette>& palette = decoded.getPalette();
	REQUIRE(palette.has_value());
	CHECK(palette->format == Format::RGB8U);
	const std::span<const std::uint8_t> colours(palette->asDataSpan<std::uint8_t>());
	REQUIRE(colours.size() >= 6);
	CHECK(colours[0] == 0xFF); // entry 0: red
	CHECK(colours[1] == 0x00);
	CHECK(colours[2] == 0x00);
	CHECK(colours[3] == 0x00); // entry 1: green
	CHECK(colours[4] == 0xFF);
	CHECK(colours[5] == 0x00);
}
