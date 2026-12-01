#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Euphemy/Media/Image/EuphClut.hpp>
#include <functional>
#include <string>

using Euph::Media::Image::Clut;
using Euph::Media::Image::DecodeTarget;
using Euph::Media::Image::Format;
using Euph::Media::Image::fromImageToDecodeTarget;
using Euph::Media::Image::Image2D;
using Euph::Media::Image::PixelRGBA_U8;

namespace {

/// The module's colour kernel type: linear `[0, 1]` channels.
using Colour = glm::fvec4;
/// One value step of an 8-bit channel, the tolerance a stored table can promise.
constexpr float kLattice = 1.0f / 255.0f + 1e-6f;

/// @brief Reads a stored pixel as a kernel colour, the way the rest of the module does.
Colour kernelOf(const PixelRGBA_U8& pixel)
{
	Colour colour;
	pixel.toKernel(colour);
	return colour;
}

/**
 * @brief Builds a tile atlas with the image module's own painter.
 *
 * Written from the forward mapping in the format description rather than by calling the
 * loader: if both halves shared a helper, a swapped axis would cancel out.
 */
Image2D<PixelRGBA_U8> buildAtlas(unsigned size, unsigned tilesPerRow, unsigned rows,
								 const std::function<Colour(unsigned, unsigned, unsigned)>& colour)
{
	const unsigned width = size * tilesPerRow;
	const unsigned height = size * rows;
	Image2D<PixelRGBA_U8> atlas(width, height);
	// `setPixel` rather than `clearToColour`: the painter prefers *normalized* coordinates
	// when a callable can take them, and an atlas writer needs integer texel indices. Writing
	// the pixel explicitly keeps the two forms from being confused for each other.
	for (unsigned y = 0; y < height; ++y) {
		const unsigned tileY = y / size;
		for (unsigned x = 0; x < width; ++x) {
			const unsigned tileX = x / size;
			const unsigned blue = tileY * tilesPerRow + tileX;
			const Colour value = colour(x % size, y % size, blue);
			PixelRGBA_U8 pixel;
			pixel.fromKernel(value);
			atlas.setPixel(glm::uvec2(x, y), pixel);
		}
	}
	return atlas;
}

} // namespace

TEST_CASE("An identity table samples as identity", "[clut][image]")
{
	const Clut table = Clut::identity(8);
	REQUIRE(table.valid());
	REQUIRE(table.size() == 8);
	REQUIRE(table.format() == PixelRGBA_U8::FMT_ID);
	REQUIRE(table.voxels().size() == 8u * 8u * 8u);

	// The identity is linear between lattice points, so trilinear interpolation reproduces it
	// up to the stored 8-bit values - there is no interpolation error to forgive.
	for (const glm::fvec3 point : { glm::fvec3(0.0f), glm::fvec3(1.0f),
									glm::fvec3(0.3f, 0.6f, 0.9f), glm::fvec3(0.5f) }) {
		const Colour graded = table.sample(point);
		CHECK(graded.r == Catch::Approx(point.r).margin(kLattice));
		CHECK(graded.g == Catch::Approx(point.g).margin(kLattice));
		CHECK(graded.b == Catch::Approx(point.b).margin(kLattice));
	}
}

TEST_CASE("A tile atlas decodes blue slices in reading order", "[clut][image]")
{
	const unsigned size = 4;
	// Channel values encode the index that produced them, so a transposed axis or a
	// mis-ordered tile cannot pass silently.
	const Image2D<PixelRGBA_U8> atlas = buildAtlas(
		size, 2, 2, [](unsigned r, unsigned g, unsigned b) {
			const Colour scale(1.0f / 3.0f);
			return Colour(static_cast<float>(r), static_cast<float>(g),
						  static_cast<float>(b), 1.0f) *
				   scale;
		});
	REQUIRE(atlas.getDimensions().width == 8);
	REQUIRE(atlas.getDimensions().height == 8);

	std::string error;
	const Clut table = Clut::fromAtlas(atlas, size, &error);
	INFO(error);
	REQUIRE(table.valid());
	CHECK(table.tilesPerRow() == 2);

	for (unsigned b = 0; b < size; ++b) {
		for (unsigned g = 0; g < size; ++g) {
			for (unsigned r = 0; r < size; ++r) {
				const Colour stored = kernelOf(table.voxel(r, g, b));
				const float step = 1.0f / 3.0f;
				CHECK(stored.r == Catch::Approx(static_cast<float>(r) * step).margin(kLattice));
				CHECK(stored.g == Catch::Approx(static_cast<float>(g) * step).margin(kLattice));
				CHECK(stored.b == Catch::Approx(static_cast<float>(b) * step).margin(kLattice));
			}
		}
	}
}

TEST_CASE("A cube with more slices than one row of tiles loads", "[clut][image]")
{
	const unsigned size = 8;
	// Eight slices, four tiles per row: two rows, and slice 7 lives in the second row.
	// This is the 32-cube-shipped-as-128x256 case, shrunk to keep the test readable.
	const Image2D<PixelRGBA_U8> atlas =
		buildAtlas(size, 4, 2, [size](unsigned r, unsigned g, unsigned b) {
			const float span = static_cast<float>(size - 1);
			return Colour(static_cast<float>(b) / span, static_cast<float>(g) / span,
						  static_cast<float>(r) / span, 1.0f);
		});
	const Clut table = Clut::fromAtlas(atlas, size);
	REQUIRE(table.valid());
	CHECK(table.tilesPerRow() == 4);
	// Slice 7 sits in tile column 3 of row 1; a loader that only handled one row would put
	// slice 3 there instead.
	CHECK(kernelOf(table.voxel(0, 0, 7)).r == Catch::Approx(1.0f).margin(kLattice));
	CHECK(kernelOf(table.voxel(0, 0, 3)).r == Catch::Approx(3.0f / 7.0f).margin(kLattice));
}

TEST_CASE("Voxels are stored blue-major", "[clut][image]")
{
	const Clut table = Clut::identity(4);
	REQUIRE(table.valid());
	// The blue slice is the outermost index: (b * size + g) * size + r.
	const std::size_t index = (static_cast<std::size_t>(2) * 4 + 0) * 4 + 0;
	CHECK(kernelOf(table.voxels()[index]).b == Catch::Approx(2.0f / 3.0f).margin(kLattice));
	CHECK(kernelOf(table.voxels()[index]).r == Catch::Approx(0.0f).margin(kLattice));
}

TEST_CASE("Malformed atlases are rejected with a reason", "[clut][image]")
{
	std::string error;
	const Image2D<PixelRGBA_U8> pixels(64, 64);

	SECTION("a cube edge below 2") {
		CHECK_FALSE(Clut::fromAtlas(pixels, 1, &error).valid());
		CHECK_FALSE(error.empty());
	}
	SECTION("a width that is not a whole number of tiles") {
		const Image2D<PixelRGBA_U8> odd(63, 64);
		CHECK_FALSE(Clut::fromAtlas(odd, 8, &error).valid());
		CHECK_FALSE(error.empty());
	}
	SECTION("a grid with fewer tiles than slices") {
		// Eight-wide tiles, one row of two tiles: two blue slices for an eight-slice cube.
		const Image2D<PixelRGBA_U8> tooFew(16, 8);
		CHECK_FALSE(Clut::fromAtlas(tooFew, 8, &error).valid());
		CHECK_FALSE(error.empty());
	}
	SECTION("an empty atlas") {
		const Image2D<PixelRGBA_U8> empty;
		CHECK_FALSE(Clut::fromAtlas(empty, 8, &error).valid());
		CHECK_FALSE(error.empty());
	}
}

TEST_CASE("A table round-trips through its own atlas", "[clut][image]")
{
	const Clut source = Clut::identity(4);
	REQUIRE(source.valid());

	unsigned width = 0;
	unsigned height = 0;
	const Image2D<PixelRGBA_U8> atlas = source.toAtlas(width, height);
	CHECK(width == 8);
	CHECK(height == 8);
	REQUIRE(atlas.getDimensions().width == width);

	std::string error;
	const Clut restored = Clut::fromAtlas(atlas, 4, &error);
	INFO(error);
	REQUIRE(restored.valid());
	CHECK(restored.size() == source.size());
	// Every lattice point must come back bit-identically: the atlas stores the same pixels.
	for (unsigned b = 0; b < 4; ++b) {
		for (unsigned g = 0; g < 4; ++g) {
			for (unsigned r = 0; r < 4; ++r) {
				const Colour expected = kernelOf(source.voxel(r, g, b));
				const Colour actual = kernelOf(restored.voxel(r, g, b));
				CHECK(actual.r == Catch::Approx(expected.r).margin(1e-6f));
				CHECK(actual.g == Catch::Approx(expected.g).margin(1e-6f));
				CHECK(actual.b == Catch::Approx(expected.b).margin(1e-6f));
			}
		}
	}
}

TEST_CASE("A decoded atlas goes through the module's own image types", "[clut][image]")
{
	const Image2D<PixelRGBA_U8> atlas = buildAtlas(
		4, 2, 2, [](unsigned r, unsigned g, unsigned b) {
			return Colour(static_cast<float>(r) / 3.0f, static_cast<float>(g) / 3.0f,
						  static_cast<float>(b) / 3.0f, 1.0f);
		});
	// The decode target is produced by the image module, not by hand, so this exercises the
	// format hand-off rather than a test-only path.
	const DecodeTarget decoded = fromImageToDecodeTarget(atlas);
	const Clut table = Clut::fromAtlas(decoded, 4);
	REQUIRE(table.valid());
	CHECK(kernelOf(table.voxel(3, 3, 3)).r == Catch::Approx(1.0f).margin(kLattice));

	std::string error;
	DecodeTarget wrongFormat;
	wrongFormat.setFormat(Format::RGB8U);
	wrongFormat.addFrame(8, 8);
	CHECK_FALSE(Clut::fromAtlas(wrongFormat, 4, &error).valid());
	CHECK_FALSE(error.empty());

	error.clear();
	DecodeTarget noFrames;
	noFrames.setFormat(Format::RGBA8U);
	CHECK_FALSE(Clut::fromAtlas(noFrames, 4, &error).valid());
	CHECK_FALSE(error.empty());
}
