#include <Euphemy/Media/Image/EuphClut.hpp>
#include <Elvavena/Util/Math/ElvInterpolation.hpp>
#include <algorithm>
#include <cstddef>

namespace Euph {
namespace Media {
namespace Image {

namespace {

/// @brief Blue-major voxel index, the layout a 3D texture upload expects.
std::size_t voxelIndex(unsigned size, unsigned r, unsigned g, unsigned b) noexcept
{
	return (static_cast<std::size_t>(b) * size + g) * size + r;
}

/// @brief Reports a failure through the optional error channel and returns an empty table.
Clut fail(std::string* error, const char* message)
{
	if (error)
		*error = message;
	return Clut();
}

} // namespace

Clut::Clut()
	: voxels_(std::pmr::get_default_resource())
{
}

Clut::Clut(std::pmr::memory_resource* memResource)
	: voxels_(memResource ? memResource : std::pmr::get_default_resource())
{
}

Clut Clut::identity(unsigned size)
{
	if (size < 2)
		return Clut();
	Clut result;
	result.size_ = size;
	result.voxels_.resize(static_cast<std::size_t>(size) * size * size);
	const float scale = 1.0f / static_cast<float>(size - 1);
	for (unsigned b = 0; b < size; ++b) {
		for (unsigned g = 0; g < size; ++g) {
			for (unsigned r = 0; r < size; ++r) {
				PixelRGBA_U8 pixel;
				pixel.fromKernel(glm::fvec4(static_cast<float>(r) * scale,
											static_cast<float>(g) * scale,
											static_cast<float>(b) * scale, 1.0f));
				result.voxels_[voxelIndex(size, r, g, b)] = pixel;
			}
		}
	}
	return result;
}

Clut Clut::fromAtlas(const Image2D<PixelRGBA_U8>& atlas, unsigned size, std::string* error)
{
	const ImageDimensions& dimensions = atlas.getDimensions();
	if (size < 2)
		return fail(error, "CLUT cube edge must be at least 2");
	if (dimensions.width == 0 || dimensions.height == 0)
		return fail(error, "CLUT atlas has no dimensions");
	if (dimensions.width % size != 0 || dimensions.height % size != 0)
		return fail(error, "CLUT atlas is not a whole number of tiles");
	const unsigned tilesPerRow = dimensions.width / size;
	const unsigned rows = dimensions.height / size;
	if (tilesPerRow == 0 || rows == 0)
		return fail(error, "CLUT atlas holds no tiles");
	if (static_cast<std::uint64_t>(tilesPerRow) * rows < size)
		return fail(error, "CLUT atlas holds fewer tiles than the cube has blue slices");

	const std::span<const PixelRGBA_U8> pixels = atlas.getPixels();
	Clut result;
	result.size_ = size;
	result.tilesPerRow_ = tilesPerRow;
	result.voxels_.resize(static_cast<std::size_t>(size) * size * size);
	for (unsigned b = 0; b < size; ++b) {
		const unsigned tileX = b % tilesPerRow;
		const unsigned tileY = b / tilesPerRow;
		for (unsigned g = 0; g < size; ++g) {
			const std::size_t atlasRow =
				(static_cast<std::size_t>(tileY) * size + g) * dimensions.width;
			for (unsigned r = 0; r < size; ++r) {
				result.voxels_[voxelIndex(size, r, g, b)] =
					pixels[atlasRow + static_cast<std::size_t>(tileX) * size + r];
			}
		}
	}
	return result;
}

Clut Clut::fromAtlas(const DecodeTarget& source, unsigned size, std::string* error)
{
	// The module's own converter decides whether the decoded format can become RGBA8U; a
	// private switch over `Format` here would be a second answer to the same question.
	const std::optional<AnyImage2D> converted = fromDecodeTargetToImage(source);
	if (!converted)
		return fail(error, "CLUT atlas holds no convertible frame");
	const auto* atlas = std::get_if<Image2D<PixelRGBA_U8>>(&*converted);
	if (!atlas)
		return fail(error, "CLUT atlas must be decoded as RGBA8U");
	std::string discarded;
	return fromAtlas(*atlas, size, error ? error : &discarded);
}

std::span<const PixelRGBA_U8> Clut::voxels() const noexcept
{
	return std::span<const PixelRGBA_U8>(voxels_.data(), voxels_.size());
}

PixelRGBA_U8 Clut::voxel(unsigned r, unsigned g, unsigned b) const
{
	if (!valid() || r >= size_ || g >= size_ || b >= size_)
		return PixelRGBA_U8 {};
	return voxels_[voxelIndex(size_, r, g, b)];
}

glm::fvec4 Clut::sample(const glm::fvec3& coordinate) const noexcept
{
	if (!valid())
		return glm::fvec4(0.0f);
	const float edge = static_cast<float>(size_ - 1);
	const glm::fvec3 clamped =
		glm::clamp(coordinate, glm::fvec3(0.0f), glm::fvec3(1.0f)) * edge;
	const unsigned x0 = static_cast<unsigned>(clamped.x);
	const unsigned y0 = static_cast<unsigned>(clamped.y);
	const unsigned z0 = static_cast<unsigned>(clamped.z);
	const unsigned limit = size_ - 1;
	const unsigned x1 = std::min(x0 + 1, limit);
	const unsigned y1 = std::min(y0 + 1, limit);
	const unsigned z1 = std::min(z0 + 1, limit);

	// Elvavena owns the eight-corner weights; this loop only gathers and accumulates them, so
	// the volume path cannot disagree with the image path's interpolation about edges or order.
	const Elv::Util::TrilinearWeights<float> weights = Elv::Util::TrilinearWeights<float>::fromWeights(
		clamped.x - static_cast<float>(x0), clamped.y - static_cast<float>(y0),
		clamped.z - static_cast<float>(z0));
	glm::fvec4 result(0.0f);
	glm::fvec4 corner;
	const auto accumulate = [this, &result, &corner](unsigned r, unsigned g, unsigned b,
													float weight) {
		voxels_[voxelIndex(size_, r, g, b)].toKernel(corner);
		result += corner * weight;
	};
	accumulate(x0, y0, z0, weights.c000);
	accumulate(x1, y0, z0, weights.c100);
	accumulate(x0, y1, z0, weights.c010);
	accumulate(x1, y1, z0, weights.c110);
	accumulate(x0, y0, z1, weights.c001);
	accumulate(x1, y0, z1, weights.c101);
	accumulate(x0, y1, z1, weights.c011);
	accumulate(x1, y1, z1, weights.c111);
	return result;
}

Image2D<PixelRGBA_U8> Clut::toAtlas(unsigned& width, unsigned& height) const
{
	width = 0;
	height = 0;
	if (!valid())
		return Image2D<PixelRGBA_U8>();
	unsigned tiles = tilesPerRow_;
	if (tiles == 0) {
		// A generated table has no tiling of its own; pick the squarest grid that holds the
		// slices, which is what the atlas tools emit.
		tiles = 1;
		while (static_cast<std::uint64_t>(tiles) * tiles < size_)
			++tiles;
	}
	const unsigned rows = (size_ + tiles - 1) / tiles;
	width = tiles * size_;
	height = rows * size_;
	Image2D<PixelRGBA_U8> atlas(width, height);
	atlas.clearToColour(glm::fvec4(0.0f), false);
	std::span<PixelRGBA_U8> pixels = atlas.getPixels();
	for (unsigned b = 0; b < size_; ++b) {
		const unsigned tileX = b % tiles;
		const unsigned tileY = b / tiles;
		for (unsigned g = 0; g < size_; ++g) {
			const std::size_t atlasRow =
				(static_cast<std::size_t>(tileY) * size_ + g) * width;
			for (unsigned r = 0; r < size_; ++r) {
				pixels[atlasRow + static_cast<std::size_t>(tileX) * size_ + r] =
					voxels_[voxelIndex(size_, r, g, b)];
			}
		}
	}
	return atlas;
}

} // namespace Image
} // namespace Media
} // namespace Euph
