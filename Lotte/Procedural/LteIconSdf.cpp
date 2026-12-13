/**
 * @file LteIconSdf.cpp
 * @brief The icon payload's rasteriser, its metrics bridges and its `WODI` export.
 *
 * The polygon machinery is the `EncodeGrey`/`EncodeMsdfa` pair of
 * `forceicons2/claude/demo_main.cpp`, which was the only one of the five references that
 * generated the payload instead of assuming one; the rest of that demo (PNG writer, atlas
 * sheets, asset library) is not here. Noise, interpolation, pixels and the container types
 * all come from the tree.
 */
#include "LteIconSdf.hpp"
#include <Lotte/GFX/LteImageDecode.hpp>
#include <Euphemy/Media/Image/EuphImageDecodeTarget.hpp>
#include <Euphemy/Media/Image/EuphPNG.hpp>
#include <Euphemy/Io/EuphMemoryDevice.hpp>
#include <Elvavena/Io/ElvIoDevice.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>

namespace Lotte {
namespace Procedural {

namespace {

/// @brief One polygon edge plus the MSDF channel mask it belongs to.
struct Edge {
	glm::dvec2 origin { 0.0, 0.0 };
	glm::dvec2 direction { 1.0, 0.0 };
	double length = 0.0;
	unsigned mask = 7u;
};

/// @brief Signed area of a contour; the sign is the winding.
double contourArea(const IconContour& contour)
{
	double sum = 0.0;
	for (std::size_t index = 0; index < contour.size(); ++index) {
		const glm::fvec2& from = contour[index];
		const glm::fvec2& to = contour[(index + 1) % contour.size()];
		sum += double(from.x) * double(to.y) - double(to.x) * double(from.y);
	}
	return sum * 0.5;
}

/// @brief Even-odd inside test against one contour.
bool pointInContour(const IconContour& contour, glm::dvec2 point)
{
	bool inside = false;
	for (std::size_t index = 0, previous = contour.size() - 1; index < contour.size();
		 previous = index++) {
		const glm::fvec2& from = contour[index];
		const glm::fvec2& to = contour[previous];
		if ((from.y > point.y) == (to.y > point.y)) continue;
		const double x = double(to.x - from.x) * (point.y - double(from.y)) /
							 double(to.y - from.y) +
						 double(from.x);
		if (point.x < x) inside = !inside;
	}
	return inside;
}

/// @brief Even-odd inside test against every contour of a shape.
bool pointInShape(const IconShape& shape, glm::dvec2 point)
{
	bool inside = false;
	for (const IconContour& contour : shape) {
		if (contour.size() >= 3 && pointInContour(contour, point)) inside = !inside;
	}
	return inside;
}

/// @brief Detects a sharp corner between two unit directions.
bool isCorner(glm::dvec2 before, glm::dvec2 after)
{
	const double dot = before.x * after.x + before.y * after.y;
	const double cross = before.x * after.y - before.y * after.x;
	// A reversal, or a turn sharper than about three degrees, starts a new colour segment.
	return dot <= 0.0 || std::fabs(cross) > std::sin(3.0);
}

/// @brief Squared distance from @p point to one edge, plus the edge's signed pseudo distance.
double edgeDistance(const Edge& edge, glm::dvec2 point, double& pseudoDistance)
{
	const glm::dvec2 toPoint = point - edge.origin;
	const double along = std::clamp(toPoint.x * edge.direction.x + toPoint.y * edge.direction.y,
									0.0, edge.length);
	const glm::dvec2 offset = toPoint - edge.direction * along;
	pseudoDistance = edge.direction.x * toPoint.y - edge.direction.y * toPoint.x;
	return std::hypot(offset.x, offset.y);
}

/// @brief Flips a contour's winding so outer contours and holes disagree.
void orientShape(IconShape& shape)
{
	for (std::size_t index = 0; index < shape.size(); ++index) {
		if (shape[index].size() < 3) continue;
		int depth = 0;
		const glm::dvec2 probe(shape[index][0]);
		for (std::size_t other = 0; other < shape.size(); ++other) {
			if (other != index && shape[other].size() >= 3 && pointInContour(shape[other], probe))
				++depth;
		}
		const bool outer = depth % 2 == 0;
		if ((contourArea(shape[index]) > 0.0) != outer)
			std::reverse(shape[index].begin(), shape[index].end());
	}
}

/// @brief Encodes a distance in level-0 texels into `[0, 1]`, 0.5 being the contour.
float encodeDistance(float texels, float range)
{
	return Elv::Util::clamp01(0.5f + texels / std::max(range, 1.0e-6f));
}

} // namespace


namespace {

/**
 * @brief Builds the edge list of a shape and assigns the MSDF channel masks.
 *
 * Channels are the three RGB bits. A contour is cut at its sharp corners, the segments take
 * `cyan, magenta, yellow` in rotation, and the last segment receives the channel its two
 * neighbours left unused - which is the colouring that makes the median of RGB reconstruct
 * a contour instead of a blur.
 */
std::vector<Edge> buildEdges(const IconShape& shape)
{
	static const unsigned palette[3] = { 6u, 5u, 3u };
	std::vector<Edge> all;
	for (const IconContour& contour : shape) {
		if (contour.size() < 3) continue;
		std::vector<Edge> edges;
		for (std::size_t index = 0; index < contour.size(); ++index) {
			const glm::fvec2& from = contour[index];
			const glm::fvec2& to = contour[(index + 1) % contour.size()];
			const double dx = double(to.x) - double(from.x);
			const double dy = double(to.y) - double(from.y);
			const double length = std::hypot(dx, dy);
			if (length < 1.0e-9) continue;
			Edge edge;
			edge.origin = glm::dvec2(from);
			edge.direction = glm::dvec2(dx / length, dy / length);
			edge.length = length;
			edges.push_back(edge);
		}
		const int count = static_cast<int>(edges.size());
		if (count == 0) continue;

		std::vector<int> corners;
		for (int index = 0; index < count; ++index) {
			const Edge& before = edges[std::size_t((index + count - 1) % count)];
			const Edge& after = edges[std::size_t(index)];
			if (isCorner(before.direction, after.direction)) corners.push_back(index);
		}
		if (corners.size() >= 2) {
			const int segments = static_cast<int>(corners.size());
			unsigned first = palette[0];
			unsigned previous = 0;
			for (int segment = 0; segment < segments; ++segment) {
				unsigned colour = palette[segment % 3];
				if (segment == segments - 1 && segment > 0) {
					for (const unsigned candidate : palette) {
						if (candidate != previous && candidate != first) {
							colour = candidate;
							break;
						}
					}
				}
				if (segment == 0) first = colour;
				previous = colour;
				int index = corners[std::size_t(segment)];
				const int end = corners[std::size_t((segment + 1) % segments)];
				do {
					edges[std::size_t(index)].mask = colour;
					index = (index + 1) % count;
				} while (index != end);
			}
		}
		all.insert(all.end(), edges.begin(), edges.end());
	}
	return all;
}

} // namespace

SdfFunction shapeSdf(const IconShape& shape)
{
	// The exact even-odd rule, expressed with the per-contour distance `polygon()` already
	// computes: the boundary is the nearest contour, and the sign is the parity of the
	// containing contours. Composing with `unite`/`subtract` would instead assume that the
	// contours nest in index order, which a burst of spikes or a stack of chevrons does not.
	std::vector<SdfFunction> pieces;
	pieces.reserve(shape.size());
	for (const IconContour& contour : shape) {
		if (contour.size() < 3) continue;
		pieces.push_back(polygon(std::span<const glm::fvec2>(contour)));
	}
	if (pieces.empty()) return [](glm::fvec2) { return 1.0e9f; };
	return [pieces](glm::fvec2 point) {
		float boundary = std::numeric_limits<float>::max();
		int containing = 0;
		for (const SdfFunction& piece : pieces) {
			const float distance = piece(point);
			boundary = std::min(boundary, std::fabs(distance));
			if (distance < 0.0f) ++containing;
		}
		return containing % 2 == 1 ? -boundary : boundary;
	};
}

IconSdfMetrics iconSdfMetricsOf(const VectorGraphic::StoredVectorImage& image)
{
	IconSdfMetrics metrics;
	metrics.processingSize = image.processingSize;
	metrics.actualSize = image.actualSize;
	metrics.padding = image.padding;
	metrics.distanceRangeX = image.distanceRangeX;
	metrics.distanceRangeY = image.distanceRangeY;
	return metrics;
}

IconSdfMetrics iconSdfMetricsOf(const Text::StoredCharacter& character,
								const Text::PreprocessedFontFace& face)
{
	// `L`, `P` and the encoded radius are face-level in FontPacker, so the glyph only has to
	// exist for the call to make sense; it contributes the payload, not the padding block.
	(void)character;
	IconSdfMetrics metrics;
	metrics.processingSize = face.bitmapLogicalSize;
	metrics.actualSize = face.storedBitmapSize();
	metrics.padding = face.bitmapPadding;
	metrics.distanceRangeX = face.distanceRangeX;
	metrics.distanceRangeY = face.distanceRangeY;
	return metrics;
}

namespace {

/**
 * @brief Turns the supersampled accumulation buffer into the typed payload.
 * @param size Stored square size `S`.
 * @param factor Supersampling factor, the divisor of the accumulation.
 * @param metrics Padding block to attach.
 * @param multiChannel Whether to write the MSDFA layout.
 * @param accumulated Per-texel channel sums, `channels` values each.
 * @return The payload image.
 */
IconSdfImage finishPayload(std::uint32_t size, std::uint32_t factor, IconSdfMetrics metrics,
						   bool multiChannel, const std::vector<float>& accumulated)
{
	IconSdfImage image;
	image.metrics = metrics;
	const float inverse = 1.0f / float(factor * factor);
	if (multiChannel) {
		image.rgba = Euph::Media::Image::Image2D<Euph::Media::Image::PixelRGBA_U8>(size, size);
		const std::span<Euph::Media::Image::PixelRGBA_U8> pixels = image.rgba.getPixels();
		for (std::size_t index = 0; index < pixels.size(); ++index) {
			const std::size_t base = index * 4;
			pixels[index].r = Elv::Util::toUnorm8(accumulated[base] * inverse);
			pixels[index].g = Elv::Util::toUnorm8(accumulated[base + 1] * inverse);
			pixels[index].b = Elv::Util::toUnorm8(accumulated[base + 2] * inverse);
			pixels[index].a = Elv::Util::toUnorm8(accumulated[base + 3] * inverse);
		}
	} else {
		image.grey = Euph::Media::Image::Image2D<Euph::Media::Image::PixelGreyscale_U8>(size, size);
		const std::span<Euph::Media::Image::PixelGreyscale_U8> pixels = image.grey.getPixels();
		for (std::size_t index = 0; index < pixels.size(); ++index)
			pixels[index].pixel = Elv::Util::toUnorm8(accumulated[index] * inverse);
	}
	return image;
}

/// @brief The shared geometry of one rasterisation pass: `L`, `P`, the content box and the range.
struct RasterGrid {
	std::uint32_t size = 0;        ///< Stored square `S`.
	std::uint32_t factor = 1;      ///< Supersampling factor.
	std::uint32_t processing = 0;  ///< Generation square `L`.
	std::uint32_t padding = 0;     ///< Padding `P`, in `L` pixels.
	double contentProcessing = 0;  ///< Content box in `L` pixels.
	double contentStored = 0;      ///< Content box in `S` pixels.
	float range = 1.0f;            ///< Encoded span in level-0 texels.

	/// @brief True when the grid describes something rasterisable.
	bool isValid() const noexcept { return size != 0 && contentProcessing > 0.0; }
};

/**
 * @brief Derives the raster grid from the settings.
 * @param settings Raster settings.
 * @return The grid; @ref RasterGrid::isValid is false when the settings describe nothing.
 */
RasterGrid makeGrid(const IconSdfRasterSettings& settings)
{
	RasterGrid grid;
	grid.size = settings.size;
	if (grid.size == 0) return grid;
	grid.factor = std::max(1u, settings.supersample);
	grid.processing = grid.size * grid.factor;
	const std::uint32_t limit = grid.processing / 2 > 1 ? grid.processing / 2 - 1 : 0;
	grid.padding = std::min(settings.padding, limit);
	grid.contentProcessing = double(grid.processing - 2 * grid.padding);
	if (!(grid.contentProcessing > 0.0)) return grid;
	grid.contentStored = double(grid.size) * grid.contentProcessing / double(grid.processing);
	grid.range = settings.distanceRange > 0.0f ? settings.distanceRange : float(grid.size);
	return grid;
}

/// @brief Content-box coordinate of one processing texel centre.
glm::dvec2 texelToContent(const RasterGrid& grid, std::uint32_t x, std::uint32_t y)
{
	return glm::dvec2((double(x) + 0.5 - double(grid.padding)) / grid.contentProcessing,
					  (double(y) + 0.5 - double(grid.padding)) / grid.contentProcessing);
}

/// @brief Padding block of a finished payload.
IconSdfMetrics metricsOf(const RasterGrid& grid)
{
	IconSdfMetrics metrics;
	metrics.processingSize = grid.processing;
	metrics.actualSize = grid.size;
	metrics.padding = grid.padding;
	metrics.distanceRangeX = grid.range;
	metrics.distanceRangeY = grid.range;
	return metrics;
}

} // namespace


IconSdfImage rasteriseIconShape(const IconShape& shape, const IconSdfRasterSettings& settings)
{
	IconSdfImage empty;
	const RasterGrid grid = makeGrid(settings);
	if (!grid.isValid()) return empty;

	IconShape oriented = shape;
	orientShape(oriented);
	const std::vector<Edge> edges = buildEdges(oriented);
	if (edges.empty()) return empty;

	const bool multiChannel = settings.format == IconSdfFormat::MsdfaRgba8;
	const std::uint32_t channels = multiChannel ? 4u : 1u;
	std::vector<float> accumulated(std::size_t(grid.size) * grid.size * channels, 0.0f);

	for (std::uint32_t y = 0; y < grid.processing; ++y) {
		for (std::uint32_t x = 0; x < grid.processing; ++x) {
			const glm::dvec2 point = texelToContent(grid, x, y);
			double nearest[3] = { 1.0e9, 1.0e9, 1.0e9 };
			double pseudo[3] = { 0.0, 0.0, 0.0 };
			double trueDistance = 1.0e9;
			for (const Edge& edge : edges) {
				double pseudoDistance = 0.0;
				const double distance = edgeDistance(edge, point, pseudoDistance);
				trueDistance = std::min(trueDistance, distance);
				for (int channel = 0; channel < 3; ++channel) {
					if ((edge.mask & (1u << channel)) == 0) continue;
					// A tie resolves to the larger pseudo distance: that is the edge the point
					// is on the sharper side of, which is what keeps a corner crisp.
					const bool closer = distance < nearest[channel] - 1.0e-12;
					const bool sharper =
						std::fabs(distance - nearest[channel]) <= 1.0e-12 &&
						std::fabs(pseudoDistance) > std::fabs(pseudo[channel]);
					if (closer || sharper) {
						nearest[channel] = distance;
						pseudo[channel] = pseudoDistance;
					}
				}
			}
			if (!pointInShape(oriented, point)) trueDistance = -trueDistance;

			float values[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
			if (multiChannel) {
				for (int channel = 0; channel < 3; ++channel) {
					const double texels = (nearest[channel] > 1.0e8 ? trueDistance
																   : pseudo[channel]) *
										  grid.contentStored;
					values[channel] = encodeDistance(static_cast<float>(texels), grid.range);
				}
				values[3] = encodeDistance(static_cast<float>(trueDistance * grid.contentStored),
										   grid.range);
			} else {
				values[0] = encodeDistance(static_cast<float>(trueDistance * grid.contentStored),
										   grid.range);
			}

			const std::size_t target =
				(std::size_t(y / grid.factor) * grid.size + x / grid.factor) * channels;
			for (std::uint32_t channel = 0; channel < channels; ++channel)
				accumulated[target + channel] += values[channel];
		}
	}
	return finishPayload(grid.size, grid.factor, metricsOf(grid), multiChannel, accumulated);
}

IconSdfImage rasteriseIconSdf(const SdfFunction& shape, const IconSdfRasterSettings& settings)
{
	IconSdfImage empty;
	if (!shape) return empty;
	const RasterGrid grid = makeGrid(settings);
	if (!grid.isValid()) return empty;

	std::vector<float> accumulated(std::size_t(grid.size) * grid.size, 0.0f);
	for (std::uint32_t y = 0; y < grid.processing; ++y) {
		for (std::uint32_t x = 0; x < grid.processing; ++x) {
			const glm::dvec2 point = texelToContent(grid, x, y);
			const float distance = shape(glm::fvec2(point));
			// Two sign conventions meet here: an `SdfFunction` is negative inside, while the
			// encoded payload (and `encodeDistance`) is positive inside. Feeding the field in
			// unflipped turns every analytic shape into its own outline - which is exactly how
			// the bust icon came out as two rings instead of a silhouette.
			const float positiveInside = -distance;
			const float texels = positiveInside * static_cast<float>(grid.contentStored);
			accumulated[std::size_t(y / grid.factor) * grid.size + x / grid.factor] +=
				encodeDistance(texels, grid.range);
		}
	}
	return finishPayload(grid.size, grid.factor, metricsOf(grid), false, accumulated);
}
namespace {

/// @brief Turns a decoded RGBA8 payload into the typed layout the container asks for.
/// @param decoded Decoded payload.
/// @param type FontPacker channel layout of the container.
/// @param metrics Padding block to attach.
/// @return The payload; empty when the decoded image is.
IconSdfImage payloadFromDecoded(const Gfx::Rgba8Image& decoded, Text::SDFType type,
								IconSdfMetrics metrics)
{
	IconSdfImage result;
	if (decoded.getDimensions().width == 0 || decoded.getDimensions().height == 0) return result;
	const std::span<const Euph::Media::Image::PixelRGBA_U8> source = decoded.getPixels();
	const unsigned width = decoded.getDimensions().width;
	const unsigned height = decoded.getDimensions().height;
	if (type == Text::SDFType::SDF) {
		// A single-channel payload decodes to an RGBA image whose channels are equal, so the
		// red one is the payload byte for byte.
		result.grey = Euph::Media::Image::Image2D<Euph::Media::Image::PixelGreyscale_U8>(width, height);
		const std::span<Euph::Media::Image::PixelGreyscale_U8> target = result.grey.getPixels();
		for (std::size_t index = 0; index < target.size(); ++index)
			target[index].pixel = source[index].r;
	} else {
		result.rgba = Euph::Media::Image::Image2D<Euph::Media::Image::PixelRGBA_U8>(width, height);
		const std::span<Euph::Media::Image::PixelRGBA_U8> target = result.rgba.getPixels();
		for (std::size_t index = 0; index < target.size(); ++index) {
			Euph::Media::Image::PixelRGBA_U8& pixel = target[index];
			pixel.r = source[index].r;
			pixel.g = source[index].g;
			pixel.b = source[index].b;
			if (type == Text::SDFType::MSDF) {
				// An MSDF payload has no alpha channel. Its smooth field is the median of the
				// three distances, so synthesise it: otherwise every glow would read "deep
				// inside" everywhere and the bevels would flatten.
				pixel.a = std::max(std::min(pixel.r, pixel.g), std::min(std::max(pixel.r, pixel.g), pixel.b));
			} else {
				pixel.a = source[index].a;
			}
		}
	}
	result.metrics = metrics;
	// A container that never declared its encoded radius cannot be sampled: the sampler divides
	// by it. FontPacker always writes one; a hand-made payload falls back to its own size.
	if (!(result.metrics.distanceRangeX > 0.0f))
		result.metrics.distanceRangeX = float(result.metrics.actualSize ? result.metrics.actualSize : width);
	if (!(result.metrics.distanceRangeY > 0.0f))
		result.metrics.distanceRangeY = result.metrics.distanceRangeX;
	return result;
}

} // namespace

IconSdfImage iconSdfFromStoredVectorImage(const VectorGraphic::StoredVectorImage& image,
										 std::size_t level)
{
	if (level >= image.mipmaps.size())
		throw std::runtime_error("iconSdfFromStoredVectorImage: the requested mip level does not exist");
	const std::vector<std::byte>& bytes = image.mipmaps[level].data;
	const std::span<const std::byte> payload(bytes.data(), bytes.size());
	const Gfx::Rgba8Image decoded = Gfx::decodeImagePayload(payload, image.imageFormatName());
	return payloadFromDecoded(decoded, image.type, iconSdfMetricsOf(image));
}

IconSdfImage iconSdfFromStoredCharacter(const Text::StoredCharacter& character,
									   const Text::PreprocessedFontFace& face)
{
	if (character.sdf.empty()) return IconSdfImage();
	const std::span<const std::byte> payload(character.sdf.data(), character.sdf.size());
	const Gfx::Rgba8Image decoded = Gfx::decodeImagePayload(payload, face.imageFormatName());
	return payloadFromDecoded(decoded, face.type, iconSdfMetricsOf(character, face));
}

SdfFunction iconSdfFunction(const IconSdfView& field, glm::fvec2 origin, glm::fvec2 extent,
							float grow)
{
	if (!field.isValid() || !(extent.x > 0.0f) || !(extent.y > 0.0f))
		return [](glm::fvec2) { return 1.0e9f; };
	// One texel spans `extent / size` pixels and `distanceRange` texels span the 0..1 range,
	// so the conversion is a single multiplication. The sign flips because a payload stores
	// "above 0.5 is inside" while an `SdfFunction` is negative inside - and `grow` is negated
	// with it, so a positive `grow` still fattens the shape.
	const float pixelsPerTexel = extent.x / float(field.width);
	const float scale = field.metrics.distanceRangeX * pixelsPerTexel;
	return [field, origin, extent, scale, grow](glm::fvec2 point) {
		const glm::fvec2 uv = (point - origin) / extent;
		const IconSdfSample sample =
			field.sample(glm::fvec2(uv.x * float(field.width), uv.y * float(field.height)));
		return (0.5f - sample.smooth) * scale - grow;
	};
}



VectorGraphic::StoredVectorImage toStoredVectorImage(const IconSdfImage& image,
													 float compressionLevel)
{
	if (!image.isValid())
		throw std::runtime_error("toStoredVectorImage: the payload is empty");

	const bool multiChannel = image.format() == IconSdfFormat::MsdfaRgba8;
	const Euph::Media::Image::DecodeTarget target =
		multiChannel ? Euph::Media::Image::fromImageToDecodeTarget(image.rgba)
					 : Euph::Media::Image::fromImageToDecodeTarget(image.grey);

	// Euphemy owns PNG; this function only moves the bytes into the FontPacker container.
	Euph::Io::MemoryDevice device(Elv::Io::Mode::READ_WRITE);
	Euph::Media::Image::PNG::encode(device, target, compressionLevel);
	if (device.size() == 0)
		throw std::runtime_error("toStoredVectorImage: the PNG encoder produced no bytes");
	if (device.seek(0, Elv::Io::SeekOrigin::SET) != 0)
		throw std::runtime_error("toStoredVectorImage: the memory device cannot rewind");
	std::vector<std::byte> bytes(device.size());
	if (device.read(bytes.data(), 1, bytes.size()) != bytes.size())
		throw std::runtime_error("toStoredVectorImage: the PNG bytes cannot be read back");

	VectorGraphic::StoredVectorImage stored;
	stored.processingSize = image.metrics.processingSize;
	stored.actualSize = image.metrics.actualSize;
	stored.padding = image.metrics.padding;
	stored.distanceRangeX = image.metrics.distanceRangeX;
	stored.distanceRangeY = image.metrics.distanceRangeY;
	stored.type = multiChannel ? Text::SDFType::MSDFA : Text::SDFType::SDF;
	stored.distType = Text::DistanceType::Euclidean;
	stored.logicalWidth = static_cast<float>(image.metrics.actualSize);
	stored.logicalHeight = static_cast<float>(image.metrics.actualSize);
	stored.aspectRatio = 1.0f;
	stored.minX = 0.0f;
	stored.minY = 0.0f;
	stored.maxX = stored.logicalWidth;
	stored.maxY = stored.logicalHeight;
	stored.setImageFormat("PNG");
	stored.mipmaps.push_back(VectorGraphic::Mipmap{ std::move(bytes) });
	return stored;
}

} // namespace Procedural
} // namespace Lotte

