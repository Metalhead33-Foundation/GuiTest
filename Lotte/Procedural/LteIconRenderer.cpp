/**
 * @file LteIconRenderer.cpp
 * @brief The icon compositor: layer fields, per-layer materials, the cube and the atlas.
 *
 * The pipeline is claude's `BuildFields`/`PaintShape`/`RenderGlowCube` structure with gemini's
 * per-layer material model, chatgpt's extrusion and conservative bounds, grok's material
 * parameters and deepseek's compact recipe folded in; the parts each reference duplicated -
 * the blur, the private noise, the colour type, the image writer, the packer - are the tree's.
 */
#include "LteIconRenderer.hpp"
#include <Lotte/Procedural/LteGuiAtlas.hpp>
#include <Lotte/Procedural/LteShelfPack.hpp>
#include <Elvavena/Util/Math/ElvInterpolation.hpp>
#include <Elvavena/Util/Math/ElvLuminance.hpp>
#include <Elvavena/Util/Math/ElvMathUtil.hpp>
#include <Euphemy/Util/EuphNoise.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace Lotte {
namespace Procedural {

namespace {

/// @brief Clamps a float into `[0, 1]`.
using Elv::Util::clamp01;

/// @brief Linear interpolation between two values.
using Elv::Util::lerp;

/// @brief A smooth zero-to-one ramp with a flat start and end.
using Elv::Util::smoothStep;

/// @brief A single-channel float field at render resolution.
struct Plane {
	std::uint32_t width = 0;
	std::uint32_t height = 0;
	std::vector<float> values;

	Plane() = default;
	Plane(std::uint32_t w, std::uint32_t h, float fill = 0.0f)
		: width(w), height(h), values(std::size_t(w) * h, fill)
	{
	}

	/// @brief One sample, unchecked.
	float& at(std::uint32_t x, std::uint32_t y) { return values[std::size_t(y) * width + x]; }

	/// @brief One sample, unchecked.
	float at(std::uint32_t x, std::uint32_t y) const
	{
		return values[std::size_t(y) * width + x];
	}

	/// @brief One sample with the coordinates clamped into the field.
	float clamped(int x, int y) const
	{
		const int cx = std::clamp(x, 0, int(width) - 1);
		const int cy = std::clamp(y, 0, int(height) - 1);
		return values[std::size_t(cy) * width + std::size_t(cx)];
	}

	/// @brief Bilinear sample; texel centres sit at `+0.5`.
	float bilinear(float x, float y) const
	{
		const float localX = x - 0.5f;
		const float localY = y - 0.5f;
		const int x0 = int(std::floor(localX));
		const int y0 = int(std::floor(localY));
		return Elv::Util::blerp(clamped(x0, y0), clamped(x0 + 1, y0), clamped(x0, y0 + 1),
								clamped(x0 + 1, y0 + 1), localX - float(x0), localY - float(y0));
	}
};

/// @brief One separable box blur pass along X, with the edge samples repeated.
void boxBlurX(const Plane& source, Plane& target, int radius)
{
	const float scale = 1.0f / float(2 * radius + 1);
	for (std::uint32_t y = 0; y < source.height; ++y) {
		for (std::uint32_t x = 0; x < source.width; ++x) {
			float sum = 0.0f;
			for (int offset = -radius; offset <= radius; ++offset)
				sum += source.clamped(int(x) + offset, int(y));
			target.at(x, y) = sum * scale;
		}
	}
}

/// @brief One separable box blur pass along Y, with the edge samples repeated.
void boxBlurY(const Plane& source, Plane& target, int radius)
{
	const float scale = 1.0f / float(2 * radius + 1);
	for (std::uint32_t y = 0; y < source.height; ++y) {
		for (std::uint32_t x = 0; x < source.width; ++x) {
			float sum = 0.0f;
			for (int offset = -radius; offset <= radius; ++offset)
				sum += source.clamped(int(x), int(y) + offset);
			target.at(x, y) = sum * scale;
		}
	}
}

/**
 * @brief Gaussian-ish blur: three box passes, the variance-matching approximation.
 * @param plane Field to blur in place.
 * @param sigma Standard deviation in pixels; below `0.35` the plane is left alone.
 */
void blur(Plane& plane, float sigma)
{
	if (!(sigma > 0.35f) || plane.width == 0 || plane.height == 0) return;
	// Three boxes of radius r have variance r(r+1), so pick the r that matches sigma.
	const int radius = std::max(1, int(std::lround(std::sqrt(double(sigma) * sigma + 0.25) - 0.5)));
	Plane temporary(plane.width, plane.height);
	for (int pass = 0; pass < 3; ++pass) {
		boxBlurX(plane, temporary, radius);
		boxBlurY(temporary, plane, radius);
	}
}


/**
 * @brief Translates a plane by a fractional offset.
 * @param plane Source field.
 * @param dx Horizontal offset in pixels; positive moves the content right.
 * @param dy Vertical offset in pixels; positive moves the content down.
 * @return The translated copy.
 */
Plane shifted(const Plane& plane, float dx, float dy)
{
	Plane result(plane.width, plane.height);
	for (std::uint32_t y = 0; y < plane.height; ++y) {
		for (std::uint32_t x = 0; x < plane.width; ++x)
			result.at(x, y) = plane.bilinear(float(x) + 0.5f - dx, float(y) + 0.5f - dy);
	}
	return result;
}

/**
 * @brief Turns a distance plane into coverage.
 * @param distance Distance plane; negative inside.
 * @param grow Pixels the shape grows by before the coverage ramp.
 * @return `clamp01(d + grow + 0.5)` per texel.
 */
Plane coverageOf(const Plane& distance, float grow = 0.0f)
{
	Plane result(distance.width, distance.height);
	for (std::size_t index = 0; index < distance.values.size(); ++index)
		result.values[index] = clamp01(distance.values[index] + grow + 0.5f);
	return result;
}

/**
 * @brief Grows a coverage plane towards the maximum of the two.
 * @param target Plane to grow.
 * @param source Coverage to merge in.
 *
 * A silhouette of several layers is the pointwise maximum of their coverages, which is what
 * makes one drop shadow follow the union of the plate, the accent and the glyph.
 */
void growCoverage(Plane& target, const Plane& source)
{
	for (std::size_t index = 0; index < target.values.size() && index < source.values.size();
		 ++index)
		target.values[index] = std::max(target.values[index], source.values[index]);
}

/// @brief A rasterised layer: the corner-preserving and the smooth distance, in output pixels.
struct DistanceField {
	Plane sharp;
	Plane smooth;
	float saturation = 1.0e9f;

	DistanceField() = default;
	DistanceField(std::uint32_t width, std::uint32_t height)
		: sharp(width, height, -1.0e4f), smooth(width, height, -1.0e4f)
	{
	}

	/// @brief Field width in pixels.
	std::uint32_t width() const noexcept { return sharp.width; }

	/// @brief Field height in pixels.
	std::uint32_t height() const noexcept { return sharp.height; }

	/// @brief True when at least one pixel is inside the shape.
	bool any() const noexcept
	{
		for (const float value : sharp.values)
			if (value > 0.0f) return true;
		return false;
	}
};

/**
 * @brief Maps a payload's `[0, 1]` square into output pixels.
 * @param layer Layer whose placement is wanted.
 * @param centre Canvas centre in pixels.
 * @param half Half extent of the icon space in pixels.
 * @return The affine transform; the last row is `(0, 0, 1)`.
 *
 * The payload's aspect ratio is fitted inside the square before the layer's own scale,
 * rotation and mirror, so a non-square payload is never stretched.
 */
glm::fmat3 layerToPixels(const IconLayerSpec& layer, glm::fvec2 centre, float half)
{
	const float width = float(layer.field.width);
	const float height = float(layer.field.height);
	const float aspectX = width >= height ? 1.0f : width / height;
	const float aspectY = height >= width ? 1.0f : height / width;
	const float scaleX = layer.scale * aspectX * (layer.flipX ? -1.0f : 1.0f);
	const float scaleY = layer.scale * aspectY * (layer.flipY ? -1.0f : 1.0f);
	const float cosRotation = std::cos(layer.rotation);
	const float sinRotation = std::sin(layer.rotation);
	const glm::fvec2 corner(-scaleX, -scaleY);
	const glm::fvec2 rotated(cosRotation * corner.x - sinRotation * corner.y,
							 sinRotation * corner.x + cosRotation * corner.y);
	const glm::fvec3 column0(half * (cosRotation * 2.0f * scaleX),
							 half * (sinRotation * 2.0f * scaleX), 0.0f);
	const glm::fvec3 column1(half * (-sinRotation * 2.0f * scaleY),
							 half * (cosRotation * 2.0f * scaleY), 0.0f);
	const glm::fvec3 column2(centre.x + half * (rotated.x + layer.offset.x),
							 centre.y + half * (rotated.y + layer.offset.y), 1.0f);
	return glm::fmat3(column0, column1, column2);
}

/**
 * @brief Rasterises one layer's payload at the output resolution.
 * @param layer Layer to rasterise.
 * @param width Output width in pixels.
 * @param height Output height in pixels.
 * @param uvToPixels Placement transform from @ref layerToPixels.
 * @param grow Distance offset in pixels.
 * @return The field; all-`far` when the payload is unusable.
 */
DistanceField rasteriseField(const IconLayerSpec& layer, std::uint32_t width, std::uint32_t height,
							 const glm::fmat3& uvToPixels, float grow)
{
	DistanceField field(width, height);
	if (!layer.field.isValid()) return field;
	const glm::fmat3 pixelsToUv = glm::inverse(uvToPixels);
	const float determinant =
		uvToPixels[0][0] * uvToPixels[1][1] - uvToPixels[1][0] * uvToPixels[0][1];
	const float pixelsPerTexel =
		std::sqrt(std::fabs(determinant) / (float(layer.field.width) * float(layer.field.height)));
	const float scale = layer.field.metrics.distanceRangeX * pixelsPerTexel;
	field.saturation = 0.5f * scale + grow;
	const float texelWidth = float(layer.field.width);
	const float texelHeight = float(layer.field.height);
	for (std::uint32_t y = 0; y < height; ++y) {
		for (std::uint32_t x = 0; x < width; ++x) {
			const glm::fvec3 uv = pixelsToUv * glm::fvec3(float(x) + 0.5f, float(y) + 0.5f, 1.0f);
			IconSdfSample sample =
				layer.field.sample(glm::fvec2(uv.x * texelWidth, uv.y * texelHeight));
			if (layer.style.invert) {
				sample.sharp = 1.0f - sample.sharp;
				sample.smooth = 1.0f - sample.smooth;
			}
			field.sharp.at(x, y) = (sample.sharp - 0.5f) * scale + grow;
			field.smooth.at(x, y) = (sample.smooth - 0.5f) * scale + grow;
		}
	}
	return field;
}

/// @brief Pointwise combination of two fields, saturation included.
template <typename Combine>
DistanceField combineFields(const DistanceField& first, const DistanceField& second,
							Combine&& operation)
{
	DistanceField result(first.width(), first.height());
	for (std::size_t index = 0; index < result.sharp.values.size(); ++index) {
		result.sharp.values[index] =
			operation(first.sharp.values[index], second.sharp.values[index]);
		result.smooth.values[index] =
			operation(first.smooth.values[index], second.smooth.values[index]);
	}
	result.saturation = std::min(first.saturation, second.saturation);
	return result;
}

/**
 * @brief Union of two fields.
 * @param first First field.
 * @param second Second field.
 * @return The pointwise maximum, the raster form of `LteSdf::unite`.
 */
DistanceField unionFields(const DistanceField& first, const DistanceField& second)
{
	return combineFields(first, second, [](float a, float b) { return std::max(a, b); });
}

/**
 * @brief Difference of two fields.
 * @param first Shape to keep.
 * @param second Shape to remove.
 * @return The raster form of `LteSdf::subtract`, which is what a `Cut` layer applies.
 */
DistanceField subtractFields(const DistanceField& first, const DistanceField& second)
{
	return combineFields(first, second, [](float a, float b) { return std::min(a, -b); });
}


/**
 * @brief One pass of the exact squared Euclidean distance transform of Felzenszwalb-Huttenlocher.
 * @param input Squared distances along the line.
 * @param output Receives the transformed line.
 * @param hull Scratch hull indices, `n` entries.
 * @param boundaries Scratch boundary positions, `n + 1` entries.
 * @param count Number of samples in the line.
 */
void edt1D(const std::vector<double>& input, std::vector<double>& output,
		   std::vector<int>& hull, std::vector<double>& boundaries, int count)
{
	int level = 0;
	hull[0] = 0;
	boundaries[0] = -1.0e30;
	boundaries[1] = 1.0e30;
	for (int q = 1; q < count; ++q) {
		double crossing = ((input[std::size_t(q)] + double(q) * q) -
						   (input[std::size_t(hull[std::size_t(level)])] +
							double(hull[std::size_t(level)]) * hull[std::size_t(level)])) /
						  (2.0 * q - 2.0 * hull[std::size_t(level)]);
		while (crossing <= boundaries[std::size_t(level)]) {
			--level;
			crossing = ((input[std::size_t(q)] + double(q) * q) -
						(input[std::size_t(hull[std::size_t(level)])] +
						 double(hull[std::size_t(level)]) * hull[std::size_t(level)])) /
					   (2.0 * q - 2.0 * hull[std::size_t(level)]);
		}
		++level;
		hull[std::size_t(level)] = q;
		boundaries[std::size_t(level)] = crossing;
		boundaries[std::size_t(level) + 1] = 1.0e30;
	}
	level = 0;
	for (int q = 0; q < count; ++q) {
		while (boundaries[std::size_t(level) + 1] < q) ++level;
		const double delta = double(q - hull[std::size_t(level)]);
		output[std::size_t(q)] = delta * delta + input[std::size_t(hull[std::size_t(level)])];
	}
}

/**
 * @brief Recovers the interior depth the encoded payload saturates at.
 * @param field Rasterised field whose smooth plane stops at @ref DistanceField::saturation.
 * @return The smooth plane, continued with an exact Euclidean distance transform where it
 *         saturated.
 *
 * An 8-bit payload can only encode so much distance, so a deep interior reads as a plateau.
 * Contour ornaments, gem cores and the cube's socket all want the real depth, which is why
 * claude reconstructed it with an exact distance transform; the encoder cannot know it.
 */
Plane deepDistance(const DistanceField& field)
{
	Plane result = field.smooth;
	const float limit = field.saturation * 0.8f;
	bool saturated = false;
	for (const float value : field.smooth.values) {
		if (value >= limit) {
			saturated = true;
			break;
		}
	}
	if (!saturated) return result;

	const std::uint32_t width = field.width();
	const std::uint32_t height = field.height();
	const double far = 1.0e20;
	std::vector<double> squared(std::size_t(width) * height);
	for (std::size_t index = 0; index < squared.size(); ++index)
		squared[index] = field.sharp.values[index] > 0.0f ? far : 0.0;

	const int longest = int(std::max(width, height));
	std::vector<double> line(static_cast<std::size_t>(longest), 0.0);
	std::vector<double> transformed(static_cast<std::size_t>(longest), 0.0);
	std::vector<double> boundaries(static_cast<std::size_t>(longest) + 1, 0.0);
	std::vector<int> hull(static_cast<std::size_t>(longest), 0);

	for (std::uint32_t x = 0; x < width; ++x) {
		for (std::uint32_t y = 0; y < height; ++y)
			line[y] = squared[std::size_t(y) * width + x];
		edt1D(line, transformed, hull, boundaries, int(height));
		for (std::uint32_t y = 0; y < height; ++y)
			squared[std::size_t(y) * width + x] = transformed[y];
	}
	for (std::uint32_t y = 0; y < height; ++y) {
		for (std::uint32_t x = 0; x < width; ++x)
			line[x] = squared[std::size_t(y) * width + x];
		edt1D(line, transformed, hull, boundaries, int(width));
		for (std::uint32_t x = 0; x < width; ++x)
			squared[std::size_t(y) * width + x] = transformed[x];
	}

	for (std::size_t index = 0; index < result.values.size(); ++index) {
		if (result.values[index] < limit) continue;
		const float depth = float(std::sqrt(std::min(squared[index], 1.0e8))) - 0.5f;
		result.values[index] = std::max(limit, depth);
	}
	return result;
}

} // namespace


namespace {

/** @brief Names in the same order as the @ref IconPaletteName enumerators. */
constexpr std::array<const char*, IconPaletteCount> PaletteNames = {
	"crimson", "cobalt", "verdant", "slate", "teal", "gold", "amethyst"
};

/** @brief Converts a `0xRRGGBB` literal to RGB, the way the reference themes were written. */
glm::fvec3 hex(std::uint32_t rgb)
{
	return glm::fvec3(Elv::Util::fromUnorm8(static_cast<std::uint8_t>((rgb >> 16) & 0xFFu)),
		Elv::Util::fromUnorm8(static_cast<std::uint8_t>((rgb >> 8) & 0xFFu)),
		Elv::Util::fromUnorm8(static_cast<std::uint8_t>(rgb & 0xFFu)));
}

} // namespace

const char* iconPaletteName(IconPaletteName palette) noexcept
{
	const auto index = static_cast<std::size_t>(palette);
	return index < PaletteNames.size() ? PaletteNames[index] : "";
}

bool parseIconPaletteName(std::string_view name, IconPaletteName& palette) noexcept
{
	for (std::size_t index = 0; index < PaletteNames.size(); ++index) {
		if (name == PaletteNames[index]) {
			palette = static_cast<IconPaletteName>(index);
			return true;
		}
	}
	return false;
}

IconPalette iconPalette(IconPaletteName name)
{
	// Crimson is claude's Red and is the base of the set; every other theme overrides it.
	IconPalette palette;
	palette.glow = hex(0xff2a1c);
	palette.stoneLight = hex(0xf0eaee);
	palette.stoneDark = hex(0x9c909e);
	palette.dish = hex(0x4a3042);
	palette.plateHi = hex(0xdc78f2);
	palette.plateLo = hex(0xb446d6);
	palette.plateEdge = hex(0xe03a9a);
	palette.plateRim = hex(0xf6b4ff);
	palette.platePattern = hex(0x9a2cc0);
	palette.glyphHi = hex(0xff8a78);
	palette.glyphLo = hex(0xd4000e);
	palette.glyphEdge = hex(0x26000a);
	palette.glyphRim = hex(0xffd0c8);
	palette.accentHi = hex(0xffd8c8);
	palette.accentLo = hex(0xff3a2e);
	palette.accentEdge = hex(0x30000c);
	palette.detail = hex(0xfff4f0);
	switch (name) {
	case IconPaletteName::Cobalt:
		palette.glow = hex(0x4f90ff);
		palette.stoneLight = hex(0xe8ecf8);
		palette.stoneDark = hex(0x8e9ab8);
		palette.dish = hex(0x222a58);
		palette.plateHi = hex(0x8484ff);
		palette.plateLo = hex(0x4a4aea);
		palette.plateEdge = hex(0x1414ff);
		palette.plateRim = hex(0xc0c0ff);
		palette.platePattern = hex(0x3030d0);
		palette.glyphHi = hex(0xf4ffff);
		palette.glyphLo = hex(0x38c4e2);
		palette.glyphEdge = hex(0x1616c8);
		palette.glyphRim = hex(0xffffff);
		palette.accentHi = hex(0xc8ffff);
		palette.accentLo = hex(0x20b4ea);
		palette.accentEdge = hex(0x1010b8);
		palette.detail = hex(0xffffff);
		break;
	case IconPaletteName::Verdant:
		palette.glow = hex(0x5cf05a);
		palette.stoneLight = hex(0xeaf2ec);
		palette.stoneDark = hex(0x90a296);
		palette.dish = hex(0x1e3c2e);
		palette.plateHi = hex(0x70dc96);
		palette.plateLo = hex(0x34aa62);
		palette.plateEdge = hex(0x147a3a);
		palette.plateRim = hex(0xc0ffd0);
		palette.platePattern = hex(0x228a48);
		palette.glyphHi = hex(0xf0ffe6);
		palette.glyphLo = hex(0x36c840);
		palette.glyphEdge = hex(0x0c4a18);
		palette.glyphRim = hex(0xffffff);
		palette.accentHi = hex(0xd8ffd0);
		palette.accentLo = hex(0x26b060);
		palette.accentEdge = hex(0x0a3c1a);
		palette.detail = hex(0xffffff);
		break;
	case IconPaletteName::Slate:
		palette.glow = hex(0xc4cad8);
		palette.stoneLight = hex(0xf4f6fa);
		palette.stoneDark = hex(0xa4aaba);
		palette.dish = hex(0x4e5468);
		palette.plateHi = hex(0xccd3d6);
		palette.plateLo = hex(0xa2acb0);
		palette.plateEdge = hex(0x5a6c74);
		palette.plateRim = hex(0xf2f6f7);
		palette.platePattern = hex(0x7a8a92);
		palette.glyphHi = hex(0xf8fbfc);
		palette.glyphLo = hex(0x8a9aa2);
		palette.glyphEdge = hex(0x45565d);
		palette.glyphRim = hex(0xffffff);
		palette.accentHi = hex(0xe8eef0);
		palette.accentLo = hex(0x7e8e96);
		palette.accentEdge = hex(0x3e4e55);
		palette.detail = hex(0xffffff);
		break;
	case IconPaletteName::Teal:
		palette.glow = hex(0x30e0b0);
		palette.stoneLight = hex(0xeaf2ec);
		palette.stoneDark = hex(0x90a296);
		palette.dish = hex(0x06352d);
		palette.plateHi = hex(0x1a7a66);
		palette.plateLo = hex(0x06352d);
		palette.plateEdge = hex(0x021410);
		palette.plateRim = hex(0x7af0d0);
		palette.platePattern = hex(0x1a7a66);
		palette.glyphHi = hex(0x7cf2d2);
		palette.glyphLo = hex(0x108e6c);
		palette.glyphEdge = hex(0x021a15);
		palette.glyphRim = hex(0xe0fff4);
		palette.accentHi = hex(0xffa080);
		palette.accentLo = hex(0xe0401c);
		palette.accentEdge = hex(0x2a0600);
		palette.detail = hex(0xeafff8);
		break;
	case IconPaletteName::Gold:
		palette.glow = glm::fvec3(1.0f, 0.68f, 0.12f);
		palette.stoneLight = hex(0xf5f1e6);
		palette.stoneDark = hex(0xb0a184);
		palette.dish = hex(0x4a3a16);
		palette.plateHi = glm::fvec3(1.0f, 0.86f, 0.40f);
		palette.plateLo = glm::fvec3(0.70f, 0.40f, 0.08f);
		palette.plateEdge = glm::fvec3(0.32f, 0.18f, 0.03f);
		palette.plateRim = glm::fvec3(1.0f, 0.98f, 0.86f);
		palette.platePattern = glm::fvec3(0.55f, 0.29f, 0.06f);
		palette.glyphHi = glm::fvec3(1.0f, 0.98f, 0.86f);
		palette.glyphLo = glm::fvec3(1.0f, 0.72f, 0.15f);
		palette.glyphEdge = glm::fvec3(0.26f, 0.12f, 0.01f);
		palette.glyphRim = glm::fvec3(1.0f, 1.0f, 0.95f);
		palette.accentHi = glm::fvec3(1.0f, 0.92f, 0.62f);
		palette.accentLo = glm::fvec3(0.85f, 0.45f, 0.06f);
		palette.accentEdge = glm::fvec3(0.20f, 0.09f, 0.01f);
		palette.detail = glm::fvec3(1.0f, 0.98f, 0.90f);
		break;
	case IconPaletteName::Amethyst:
		palette.glow = glm::fvec3(0.68f, 0.22f, 0.98f);
		palette.stoneLight = hex(0xe8e4f0);
		palette.stoneDark = hex(0x9a90b0);
		palette.dish = hex(0x2a1a40);
		palette.plateHi = glm::fvec3(0.86f, 0.48f, 1.0f);
		palette.plateLo = glm::fvec3(0.48f, 0.14f, 0.78f);
		palette.plateEdge = glm::fvec3(0.22f, 0.03f, 0.30f);
		palette.plateRim = glm::fvec3(0.94f, 0.75f, 1.0f);
		palette.platePattern = glm::fvec3(0.55f, 0.18f, 0.70f);
		palette.glyphHi = glm::fvec3(0.98f, 0.92f, 1.0f);
		palette.glyphLo = glm::fvec3(0.72f, 0.25f, 1.0f);
		palette.glyphEdge = glm::fvec3(0.16f, 0.02f, 0.26f);
		palette.glyphRim = glm::fvec3(1.0f);
		palette.accentHi = glm::fvec3(0.94f, 0.80f, 1.0f);
		palette.accentLo = glm::fvec3(0.66f, 0.22f, 0.90f);
		palette.accentEdge = glm::fvec3(0.18f, 0.03f, 0.28f);
		palette.detail = glm::fvec3(0.98f, 0.96f, 1.0f);
		break;
	default:
		break;
	}
	return palette;
}


IconPalette dimIconPalette(IconPalette palette, float factor)
{
	palette.glow *= factor;
	palette.stoneLight *= factor;
	palette.stoneDark *= factor;
	palette.dish *= factor;
	palette.plateHi *= factor;
	palette.plateLo *= factor;
	palette.plateEdge *= factor;
	palette.plateRim *= factor;
	palette.platePattern *= factor;
	palette.glyphHi *= factor;
	palette.glyphLo *= factor;
	palette.glyphEdge *= factor;
	palette.glyphRim *= factor;
	palette.accentHi *= factor;
	palette.accentLo *= factor;
	palette.accentEdge *= factor;
	palette.detail *= factor;
	return palette;
}

namespace {

/// @brief Luminance statistics of one atlas part, as means over its visible pixels.
struct PartTones {
	/// @brief Mean of the darkest band of the covered pixels.
	glm::fvec3 dark { 0.0f };
	/// @brief Mean of the middle band.
	glm::fvec3 mid { 0.0f };
	/// @brief Mean of the lightest band.
	glm::fvec3 light { 0.0f };
	/// @brief The most saturated covered pixel - the accent a part is *about*.
	glm::fvec3 vivid { 0.0f };
	/// @brief `saturation * value` of @ref vivid; negative when the part had no pixels.
	float vividWeight = -1.0f;
	/// @brief True when the part carried enough visible pixels to summarise.
	bool valid = false;
};

/// @brief Rec. 709 luminance of a linear-ish colour, used only for ordering.
float luminanceOf(const glm::fvec3& colour)
{
	return Elv::Util::rec709Luminance(colour);
}

/**
 * @brief Summarises one atlas part's visible pixels.
 * @param image Atlas image.
 * @param rect Part to read.
 * @return The part's tones; @ref PartTones::valid is false when it had fewer than 16 pixels.
 */
PartTones partTones(const Lotte::Gfx::Rgba8Image& image, const GuiAtlasRect& rect)
{
	PartTones tones;
	std::vector<glm::fvec3> colours;
	const std::span<const Euph::Media::Image::PixelRGBA_U8> pixels = image.getPixels();
	const std::uint32_t width = image.getDimensions().width;
	const std::uint32_t height = image.getDimensions().height;
	for (std::uint32_t y = rect.y; y < rect.y + rect.height && y < height; ++y) {
		for (std::uint32_t x = rect.x; x < rect.x + rect.width && x < width; ++x) {
			const Euph::Media::Image::PixelRGBA_U8& pixel = pixels[std::size_t(y) * width + x];
			if (pixel.a < 128) continue;
			glm::fvec4 kernel;
			pixel.toKernel(kernel);
			const glm::fvec3 colour(kernel.x, kernel.y, kernel.z);
			colours.push_back(colour);
			const float maximum = std::max({ colour.r, colour.g, colour.b });
			const float minimum = std::min({ colour.r, colour.g, colour.b });
			const float saturation = maximum > 0.0f ? (maximum - minimum) / maximum : 0.0f;
			// Weight by both: a bright grey is not an accent, a dark red barely is.
			const float weight = saturation * maximum;
			if (weight > tones.vividWeight) {
				tones.vividWeight = weight;
				tones.vivid = colour;
			}
		}
	}
	if (colours.size() < 16) return tones;

	std::sort(colours.begin(), colours.end(), [](const glm::fvec3& first, const glm::fvec3& second) {
		return luminanceOf(first) < luminanceOf(second);
	});
	const auto meanOf = [&colours](std::size_t begin, std::size_t end) {
		glm::fvec3 sum(0.0f);
		for (std::size_t index = begin; index < end; ++index) sum += colours[index];
		return sum / float(std::max<std::size_t>(end - begin, 1));
	};
	const std::size_t count = colours.size();
	const auto at = [count](double fraction) {
		const std::size_t index = std::size_t(fraction * double(count));
		return std::min(index, count - 1);
	};
	// The bands stop short of the extremes on purpose: the darkest 5 % of a panel is its drop
	// shadow and the brightest 5 % is a specular pinpoint, neither of which is the stone.
	tones.dark = meanOf(at(0.05), std::max(at(0.25), at(0.05) + 1));
	tones.mid = meanOf(at(0.35), std::max(at(0.65), at(0.35) + 1));
	tones.light = meanOf(at(0.75), std::max(at(0.95), at(0.75) + 1));
	tones.valid = true;
	return tones;
}

/// @brief Mixes a colour towards white, for a rim.
glm::fvec3 brighten(glm::fvec3 colour)
{
	return glm::clamp(glm::mix(colour, glm::fvec3(1.0f), 0.55f), glm::fvec3(0.0f), glm::fvec3(1.0f));
}

/// @brief Scales a colour down, for an outline or a recess.
glm::fvec3 dim(glm::fvec3 colour, float factor)
{
	return glm::clamp(colour * factor, glm::fvec3(0.0f), glm::fvec3(1.0f));
}

} // namespace

IconPalette iconPaletteFromGuiAtlas(const GuiAtlas& atlas)
{
	// The slate palette is the neutral fallback: a part the atlas lacks leaves its fields
	// there instead of at a reference theme's crimson.
	IconPalette palette = iconPalette(IconPaletteName::Slate);
	if (atlas.image.getDimensions().width == 0) return palette;

	const auto tonesOf = [&atlas](GuiAtlasPart part) {
		const GuiAtlasRect* rect = atlas.find(part);
		return rect == nullptr ? PartTones {} : partTones(atlas.image, *rect);
	};

	// Plate: the panel's stone again, because that is the colour an interface is *made of* -
	// the buttons are a small part of it. The idle button then supplies the metal lip, the
	// outline and the ornament tone, which is what separates a badge from a wall.
	if (const PartTones panel = tonesOf(GuiAtlasPart::Panel); panel.valid) {
		const glm::fvec3 stone = panel.light;
		palette.stoneLight = stone;
		palette.stoneDark = dim(stone, 0.62f);
		palette.dish = dim(stone, 0.22f);
		palette.plateHi = stone;
		palette.plateLo = dim(stone, 0.62f);
		palette.plateRim = brighten(stone);
		palette.plateEdge = dim(stone, 0.35f);
	}
	if (const PartTones button = tonesOf(GuiAtlasPart::ButtonIdle); button.valid) {
		palette.plateRim = brighten(button.light);
		palette.plateEdge = dim(button.dark, 0.55f);
		palette.platePattern = dim(button.dark, 0.75f);
	}
	// Gold: the checked box is mostly its tick and its glow, which is exactly the metal.
	if (const PartTones gold = tonesOf(GuiAtlasPart::CheckboxChecked); gold.valid) {
		palette.glyphHi = gold.light;
		palette.glyphLo = gold.mid;
		palette.glyphRim = brighten(gold.light);
		palette.glyphEdge = dim(gold.mid, 0.22f);
		palette.accentHi = gold.light;
		palette.accentLo = gold.mid;
		palette.accentEdge = dim(gold.mid, 0.22f);
	}
	// Ruby: the slider thumb's gem. Its most saturated pixel is the gem's body colour, which
	// is the only honest source for the halo - a mean would be a muddy brick red.
	if (const PartTones gem = tonesOf(GuiAtlasPart::SliderThumb); gem.valid && gem.vividWeight > 0.0f)
		palette.glow = gem.vivid;
	else if (const PartTones tile = tonesOf(GuiAtlasPart::GemTile);
			 tile.valid && tile.vividWeight > 0.0f)
		palette.glow = tile.vivid;
	// Parchment: the light tone of the sheet is the detail inlay.
	if (const PartTones parchment = tonesOf(GuiAtlasPart::Parchment); parchment.valid)
		palette.detail = parchment.light;
	return palette;
}


namespace {

/// @brief A stone style built from an icon palette instead of a named palette.
///
/// The three tones are the palette's own stone scale, which the widget atlas yields by sampling
/// a panel's face (`stoneLight`), its shaded side (`stoneDark`) and the wells it is cut into
/// (`dish`). Mapping them onto the recipe's dark/mid/light lets an icon's stone be the panel's
/// stone: `stoneMaterial` centres its tone on the mid tone, so the face lands on the panel's
/// own colour, the recesses fall to the well's, and the frosted edge wear climbs to the
/// highlight.
/// @param steel Cast the same recipe in a desaturated version of the palette, for metal plates.
Lotte::Procedural::GuiStoneStyle stoneStyleOf(const IconPalette& palette, std::uint32_t seed,
											  bool steel = false)
{
	Lotte::Procedural::GuiStoneStyle style =
		Lotte::Procedural::stoneStyle(Lotte::Procedural::StonePalette::Blue, seed);
	style.dark = palette.dish;
	style.mid = glm::mix(palette.stoneDark, palette.stoneLight, 0.55f);
	style.light = palette.stoneLight;
	style.frost = brighten(palette.stoneLight);
	if (steel) {
		// A neutral casting of the palette: the plate still belongs to the interface's colour,
		// but reads as cast metal instead of painted stone.
		const auto desaturate = [](glm::fvec3 colour, float amount) {
			return glm::mix(colour, glm::fvec3(luminanceOf(colour)), amount);
		};
		style.dark = dim(desaturate(style.dark, 0.80f), 0.70f);
		style.mid = desaturate(style.mid, 0.70f);
		style.light = desaturate(style.light, 0.60f);
		style.frost = desaturate(style.frost, 0.50f);
	}
	style.seed = seed;
	return style;
}

/// @brief The material names, in the same order as the @ref IconMaterial enumerators.
constexpr std::array<const char*, IconMaterialCount> MaterialNames = {
	"stone", "steel", "gold", "gem", "parchment"
};

} // namespace

const char* iconMaterialName(IconMaterial material) noexcept
{
	const auto index = static_cast<std::size_t>(material);
	return index < MaterialNames.size() ? MaterialNames[index] : "";
}

bool parseIconMaterialName(std::string_view name, IconMaterial& material) noexcept
{
	for (std::size_t index = 0; index < MaterialNames.size(); ++index) {
		if (name == MaterialNames[index]) {
			material = static_cast<IconMaterial>(index);
			return true;
		}
	}
	return false;
}

IconMaterial iconMaterialForRole(IconLayerRole role) noexcept
{
	switch (role) {
	case IconLayerRole::Plate: return IconMaterial::Stone;
	case IconLayerRole::Detail: return IconMaterial::Parchment;
	case IconLayerRole::Accent:
	case IconLayerRole::Glyph:
	case IconLayerRole::Overlay: return IconMaterial::Gold;
	case IconLayerRole::Cut: break;
	}
	return IconMaterial::Stone;
}

SurfaceMaterial iconSurfaceMaterial(IconMaterial material, const IconPalette& palette,
									std::uint32_t size, std::uint32_t seed)
{
	const std::uint32_t side = std::max<std::uint32_t>(size, 16);
	// The recipes are authored against a GUI panel of roughly this many pixels; an icon samples
	// them over that same span, so a 32 px badge shows the features a 128 px panel would rather
	// than a quarter of them shrunk to speckle.
	constexpr std::uint32_t reference = 128;
	const float span = float(reference) / float(side);
	switch (material) {
	case IconMaterial::Stone:
	case IconMaterial::Steel: {
		// The GUI panels' own recipe: chisel streaks, Voronoi-fed fissures and frosted edge
		// wear. `stoneMaterial` keeps a pointer to the crack field, so the lambda captures the
		// owning shared pointer - the material cannot outlive its mask.
		const Lotte::Procedural::GuiStoneStyle style =
			stoneStyleOf(palette, seed, material == IconMaterial::Steel);
		auto cracks = std::make_shared<Lotte::Procedural::GuiField>(
			Lotte::Procedural::makeVoronoiCrackField(reference, reference,
													std::max<std::uint32_t>(reference / 4, 4), seed));
		const SurfaceMaterial base = Lotte::Procedural::stoneMaterial(style, cracks.get());
		return [base, cracks, span](glm::fvec2 position, float distance) {
			return base(position * span, distance);
		};
	}
	case IconMaterial::Gold: {
		// The metal's own ramp, at a brightness the palette's gold decides: a theme moves the
		// tone of its gold without redefining the recipe.
		const float brightness = clamp01(luminanceOf(palette.glyphLo) * 1.7f);
		const SurfaceMaterial base =
			Lotte::Procedural::goldMaterial(seed, std::max(brightness, 0.45f));
		return [base, span](glm::fvec2 position, float distance) {
			return base(position * span, distance);
		};
	}
	case IconMaterial::Gem: {
		// Deep at the rim, bright at the centre, in the palette's glow colour (the ruby). The
		// facet ramp is already relative to the icon, so it needs no span.
		return Lotte::Procedural::gemMaterial(dim(palette.glow, 0.45f), brighten(palette.glow),
											  float(side) * 0.30f);
	}
	case IconMaterial::Parchment: {
		const SurfaceMaterial base = Lotte::Procedural::parchmentMaterial(seed);
		return [base, span](glm::fvec2 position, float distance) {
			return base(position * span, distance);
		};
	}
	case IconMaterial::Count:
		break;
	}
	return Lotte::Procedural::flatMaterial(palette.stoneLight);
}

IconLayerStyle iconTexturedLayerStyle(IconLayerRole role, const IconPalette& palette,
									  const IconRenderSettings& settings, IconMaterial material,
									  std::uint32_t seed)
{
	IconLayerStyle style = iconLayerStyle(role, palette, settings);
	if (role == IconLayerRole::Cut) return style; // geometry only, nothing to paint
	style.fill = IconFillMode::Material;
	style.material =
		iconSurfaceMaterial(material, palette, settings.size, seed != 0 ? seed : settings.seed);
	style.materialRecipe = static_cast<int>(material);
	style.materialSeed = seed != 0 ? seed : settings.seed;
	// A material answers its own albedo, so the palette reaches it as a tint. White keeps a
	// stone grey and a gold gold; a caller that wants a blue-grey stone passes the tone.
	style.materialTint = glm::fvec3(1.0f);
	// The grain is the surface now: the broad gloss ramp and the flat metalness would fight the
	// material's own shine, so they are handed over to it. Metal then gets a stronger specular
	// than a gradient needs, because a gold face is a mirror before it is a colour. The chamfer,
	// rim, glow and shadow keep the role's numbers, which is what makes a textured badge still
	// read as an icon.
	style.gloss = 0.0f;
	style.metalness = 0.0f;
	if (material == IconMaterial::Gold || material == IconMaterial::Gem) style.specular = 0.75f;
	return style;
}

IconRenderSettings iconRenderSettings(IconStyle style)
{
	// The numbers are claude's `FlatStyle::Large`/`FlatStyle::Mini` and gemini's compact and
	// glyph variants; what `Cube` adds lives in the cube block of the settings.
	IconRenderSettings settings;
	settings.style = style;
	switch (style) {
	case IconStyle::Mini:
		settings.margin = 0.045f;
		settings.plateOutline = 0.045f;
		settings.plateRim = 0.050f;
		settings.glyphOutline = 0.040f;
		settings.glyphRim = 0.035f;
		settings.bevelWidth = 0.10f;
		settings.bevelStrength = 0.60f;
		settings.gloss = 0.55f;
		settings.dropShadow = false;
		settings.shadowStrength = 0.0f;
		settings.platePattern = IconPattern::Contours;
		break;
	case IconStyle::Compact:
		settings.margin = 0.08f;
		settings.plateOutline = 0.055f;
		settings.plateRim = 0.0f;
		settings.glyphOutline = 0.055f;
		settings.glyphRim = 0.0f;
		settings.bevelWidth = 0.06f;
		settings.bevelStrength = 0.25f;
		settings.gloss = 0.20f;
		settings.shadowStrength = 0.65f;
		settings.plateMetalness = 0.0f;
		break;
	case IconStyle::Glyph:
		settings.margin = 0.06f;
		settings.plateOutline = 0.0f;
		settings.plateRim = 0.0f;
		settings.glyphOutline = 0.022f;
		settings.glyphRim = 0.010f;
		settings.bevelWidth = 0.05f;
		settings.gloss = 0.45f;
		settings.dropShadow = false;
		settings.shadowStrength = 0.0f;
		settings.glowWidth = 0.10f;
		settings.glowStrength = 0.80f;
		break;
	case IconStyle::Cube:
		settings.margin = 0.02f;
		settings.dropShadow = true;
		settings.shadowStrength = 0.0f;
		settings.platePattern = IconPattern::None;
		settings.faceResolution = 128;
		settings.supersample = 3;
		break;
	case IconStyle::Flat:
	default:
		settings.platePattern = IconPattern::Contours;
		break;
	}
	return settings;
}

IconLayerStyle iconLayerStyle(IconLayerRole role, const IconPalette& palette,
							  const IconRenderSettings& settings)
{
	IconLayerStyle style;
	const float canvas = static_cast<float>(settings.size);
	const auto widthOf = [&](float fraction, float minimum) {
		return fraction > 0.0f ? std::max(minimum, fraction * canvas) : 0.0f;
	};
	const float plateOutline = widthOf(settings.plateOutline, settings.minOutlinePixels);
	const float plateRim = widthOf(settings.plateRim, 0.8f);
	const float glyphOutline = widthOf(settings.glyphOutline, settings.minOutlinePixels);
	const float glyphRim = widthOf(settings.glyphRim, 0.8f);
	const float bevel = std::max(1.5f, settings.bevelWidth * canvas);
	style.bevelWidth = bevel;
	style.bevelStrength = settings.bevelStrength;
	style.gloss = settings.gloss;
	style.specular = 0.55f;

	switch (role) {
	case IconLayerRole::Plate:
		style.fill = IconFillMode::VerticalGradient;
		style.hi = palette.plateHi;
		style.lo = palette.plateLo;
		style.edge = palette.plateEdge;
		style.rim = palette.plateRim;
		style.outlineWidth = plateOutline;
		style.rimWidth = plateRim;
		style.bevelStrength = settings.bevelStrength * 0.6f;
		style.gloss = settings.gloss * 0.25f;
		style.metalness = settings.plateMetalness;
		style.shadowColour = palette.plateEdge;
		style.pattern = settings.platePattern;
		style.patternLines = settings.patternLines;
		style.patternColour = palette.platePattern;
		break;
	case IconLayerRole::Accent:
	case IconLayerRole::Overlay:
		style.hi = palette.accentHi;
		style.lo = palette.accentLo;
		style.edge = palette.accentEdge;
		style.rim = palette.glyphRim;
		style.outlineWidth = glyphOutline;
		style.rimWidth = glyphRim;
		style.shadowColour = palette.accentEdge;
		if (settings.style == IconStyle::Compact) {
			style.outlineWidth = std::max(glyphOutline, 0.055f * canvas);
			style.innerGlowWidth = 0.055f * canvas;
			style.innerGlowStrength = settings.bevelStrength;
			style.innerGlowColour = palette.accentHi;
		}
		break;
	case IconLayerRole::Glyph:
		style.hi = palette.glyphHi;
		style.lo = palette.glyphLo;
		style.edge = palette.glyphEdge;
		style.rim = palette.glyphRim;
		style.outlineWidth = glyphOutline;
		style.rimWidth = glyphRim;
		style.shadowColour = palette.glyphEdge;
		if (settings.style == IconStyle::Compact) {
			// gemini's status recipe: a strong dark keyline so a 24 px icon reads on any
			// background, plus a narrow inner rim instead of a bevel.
			style.outlineWidth = std::max(glyphOutline, 0.055f * canvas);
			style.rimWidth = 0.0f;
			style.innerGlowWidth = 0.055f * canvas;
			style.innerGlowStrength = settings.bevelStrength;
			style.innerGlowColour = palette.glyphRim;
		}
		if (settings.style == IconStyle::Glyph || settings.style == IconStyle::Cube) {
			// A free-standing glyph: the fill itself is the light source.
			style.fill = IconFillMode::EmissiveCore;
			style.glowWidth = settings.glowWidth > 0.0f ? settings.glowWidth * canvas
													   : 0.10f * canvas;
			style.glowStrength = settings.glowStrength > 0.0f ? settings.glowStrength : 0.85f;
			style.glowColour = palette.glow;
			style.innerGlowWidth = 0.05f * canvas;
			style.innerGlowStrength = 0.45f;
			style.innerGlowColour = palette.glyphHi;
		}
		break;
	case IconLayerRole::Detail:
		style.fill = IconFillMode::Solid;
		style.hi = palette.detail;
		style.lo = palette.detail;
		style.outlineWidth = 0.0f;
		style.rimWidth = 0.0f;
		style.bevelWidth = 0.0f;
		style.bevelStrength = 0.0f;
		style.gloss = 0.0f;
		style.specular = 0.0f;
		style.metalness = 0.0f;
		break;
	case IconLayerRole::Cut:
		break;
	}
	return style;
}


namespace {

/**
 * @brief The forward compositing surface an icon is painted into.
 *
 * Premultiplied float RGBA, because a layer stack needs straight-alpha "over" plus additive
 * glow and a screen blend, and because un-premultiplying once at the end is what keeps a glow
 * over a transparent background from darkening. This is *not* `SurfaceCanvas`: that one
 * carries albedo and a height field for one deferred lighting pass, and cannot express a
 * per-layer glow, shadow or blend mode.
 */
class IconComposite {
public:
	/**
	 * @brief Creates a transparent surface.
	 * @param width Width in pixels.
	 * @param height Height in pixels.
	 */
	IconComposite(std::uint32_t width, std::uint32_t height)
		: widthValue(width), heightValue(height),
		  pixels(std::size_t(width) * height, glm::fvec4(0.0f))
	{
	}

	/// @brief Surface width in pixels.
	std::uint32_t width() const noexcept { return widthValue; }

	/// @brief Surface height in pixels.
	std::uint32_t height() const noexcept { return heightValue; }

	/// @brief One texel, unchecked.
	glm::fvec4& at(std::uint32_t x, std::uint32_t y)
	{
		return pixels[std::size_t(y) * widthValue + x];
	}

	/**
	 * @brief Composites a straight colour source-over.
	 * @param x Column.
	 * @param y Row.
	 * @param colour Straight RGB.
	 * @param coverage Coverage in `[0, 1]`.
	 */
	void over(std::uint32_t x, std::uint32_t y, glm::fvec3 colour, float coverage)
	{
		const float alpha = clamp01(coverage);
		if (alpha <= 0.0f) return;
		glm::fvec4& destination = at(x, y);
		const float keep = 1.0f - alpha;
		destination.x = colour.x * alpha + destination.x * keep;
		destination.y = colour.y * alpha + destination.y * keep;
		destination.z = colour.z * alpha + destination.z * keep;
		destination.w = alpha + destination.w * keep;
	}

	/**
	 * @brief Adds energy, which is what a glow and a specular highlight want.
	 * @param x Column.
	 * @param y Row.
	 * @param colour Colour to add, already scaled by the caller.
	 * @param amount Coverage contribution in `[0, 1]`.
	 */
	void add(std::uint32_t x, std::uint32_t y, glm::fvec3 colour, float amount)
	{
		if (amount <= 0.0f) return;
		glm::fvec4& destination = at(x, y);
		destination.x += colour.x * amount;
		destination.y += colour.y * amount;
		destination.z += colour.z * amount;
		destination.w = clamp01(destination.w + amount * 0.5f);
	}

	/**
	 * @brief Soft-lightens, which is what an atmosphere wants.
	 * @param x Column.
	 * @param y Row.
	 * @param colour Colour to screen.
	 * @param amount Coverage contribution in `[0, 1]`.
	 */
	void screen(std::uint32_t x, std::uint32_t y, glm::fvec3 colour, float amount)
	{
		if (amount <= 0.0f) return;
		glm::fvec4& destination = at(x, y);
		const glm::fvec3 source = glm::clamp(colour * amount, glm::fvec3(0.0f), glm::fvec3(1.0f));
		destination.x = 1.0f - (1.0f - clamp01(destination.x)) * (1.0f - source.x);
		destination.y = 1.0f - (1.0f - clamp01(destination.y)) * (1.0f - source.y);
		destination.z = 1.0f - (1.0f - clamp01(destination.z)) * (1.0f - source.z);
		destination.w = clamp01(destination.w + amount * (1.0f - destination.w));
	}

	/**
	 * @brief Un-premultiplies, tonemaps and writes the styled pixel type.
	 * @return The RGBA8 image; empty when the surface has no pixels.
	 *
	 * The soft knee above 1.0 is gemini's: an emissive core may exceed the display range, and
	 * a hard clip would flatten it to white instead of keeping it saturated.
	 */
	Gfx::Rgba8Image resolve() const
	{
		if (widthValue == 0 || heightValue == 0) return Gfx::Rgba8Image();
		Gfx::Rgba8Image image(widthValue, heightValue);
		const std::span<Euph::Media::Image::PixelRGBA_U8> output = image.getPixels();
		const auto tonemap = [](float value) {
			const float mapped = value <= 1.0f ? value : 1.0f + (value - 1.0f) / (1.0f + (value - 1.0f));
			return clamp01(mapped);
		};
		for (std::size_t index = 0; index < output.size(); ++index) {
			const glm::fvec4& pixel = pixels[index];
			const float alpha = clamp01(pixel.w);
			if (alpha <= 1.0e-5f) continue;
			const glm::fvec3 straight = glm::vec3(pixel) / alpha;
			output[index].fromKernel(glm::fvec4(tonemap(straight.x), tonemap(straight.y),
											   tonemap(straight.z), alpha));
		}
		return image;
	}

private:
	/// @brief Surface width in pixels.
	std::uint32_t widthValue = 0;
	/// @brief Surface height in pixels.
	std::uint32_t heightValue = 0;
	/// @brief Premultiplied texels, row-major.
	std::vector<glm::fvec4> pixels;
};

/**
 * @brief Stamps a blurred, offset silhouette as a soft shadow.
 * @param composite Surface to paint into.
 * @param coverage Silhouette coverage of the shape the shadow belongs to.
 * @param offset Offset in pixels; the shadow is the silhouette moved by it.
 * @param softness Blur sigma in pixels.
 * @param opacity Opacity in `[0, 1]`.
 * @param clip Optional coverage that limits where the shadow may land.
 * @param colour Shadow colour.
 */
void paintShadow(IconComposite& composite, const Plane& coverage, glm::fvec2 offset, float softness,
				 float opacity, const Plane* clip, glm::fvec3 colour)
{
	if (!(opacity > 0.0f)) return;
	Plane shadow = shifted(coverage, offset.x, offset.y);
	blur(shadow, softness);
	for (std::uint32_t y = 0; y < composite.height(); ++y) {
		for (std::uint32_t x = 0; x < composite.width(); ++x) {
			float amount = shadow.at(x, y) * opacity;
			if (clip) amount *= clip->at(x, y);
			if (amount > 0.0f) composite.over(x, y, colour, amount);
		}
	}
}

} // namespace


namespace {

/// @brief What one field needs to be painted: its depth, its normals, its bounds and the light.
struct PaintContext {
	/// @brief Interior depth in pixels, continued past the payload's saturation.
	Plane deep;
	/// @brief Range-limited, lightly blurred copy of the smooth field: stable edge normals.
	Plane normals;
	/// @brief Largest interior depth, the scale of a contour ornament.
	float maxDepth = 0.0f;
	/// @brief Left edge of the painted region.
	std::uint32_t left = 0;
	/// @brief Top edge of the painted region.
	std::uint32_t top = 0;
	/// @brief Right edge (exclusive) of the painted region.
	std::uint32_t right = 0;
	/// @brief Bottom edge (exclusive) of the painted region.
	std::uint32_t bottom = 0;
	/// @brief Unit vector towards the key light.
	glm::fvec3 light = glm::fvec3(-0.55f, -0.835f, 0.75f);
	/// @brief Unit half vector between the light and the viewer.
	glm::fvec3 half = glm::fvec3(0.0f, 0.0f, 1.0f);
	/// @brief Fraction of light that reaches a surface facing away.
	float ambient = 0.3f;
};

/**
 * @brief Builds the context of one field.
 * @param field Field to paint.
 * @param style Style whose effect widths decide how far the paint may reach.
 * @param lightDirection Direction towards the key light, normalized on use.
 * @param ambient Ambient fraction.
 * @return The context; its bounds clamp an effect that reaches far off the canvas.
 */
PaintContext makeContext(const DistanceField& field, const IconLayerStyle& style,
						 glm::fvec3 lightDirection, float ambient)
{
	PaintContext context;
	context.deep = deepDistance(field);
	context.normals = field.smooth;
	// A bevel is a local slope, so clamp the field first: an unclamped interior would make
	// the gradient of a deep shape zero everywhere and the chamfer would vanish.
	const float limit = style.bevelWidth * 2.0f + 2.0f;
	for (float& value : context.normals.values) value = std::clamp(value, -limit, limit);
	blur(context.normals, 0.8f);
	for (const float value : context.deep.values) context.maxDepth = std::max(context.maxDepth, value);

	context.light = glm::normalize(lightDirection);
	context.half = glm::normalize(context.light + glm::fvec3(0.0f, 0.0f, 1.0f));
	context.ambient = clamp01(ambient);

	// Conservative bounds: everything the layer can draw is inside this rectangle, which is
	// what lets a 128 px icon paint six layers without six full-canvas passes.
	const float reach = std::max({ style.outlineWidth, style.glowWidth, style.extrusionDepth,
								   style.shadowSoftness + glm::length(style.shadowOffset) }) +
						4.0f;
	context.left = field.width();
	context.top = field.height();
	context.right = 0;
	context.bottom = 0;
	for (std::uint32_t y = 0; y < field.height(); ++y) {
		for (std::uint32_t x = 0; x < field.width(); ++x) {
			if (field.sharp.at(x, y) < -reach) continue;
			context.left = std::min(context.left, x);
			context.top = std::min(context.top, y);
			context.right = std::max(context.right, x + 1);
			context.bottom = std::max(context.bottom, y + 1);
		}
	}
	return context;
}

/**
 * @brief The plate ornament mask of one pixel.
 * @param style Style carrying the ornaments and their colour-independent widths.
 * @param context Paint context, for the depth scale and the plate centre.
 * @param x Column.
 * @param y Row.
 * @param distance Smooth distance of the pixel.
 * @param depth Interior depth of the pixel.
 * @return Ornament coverage in `[0, 1]`.
 */
float patternMask(const IconLayerStyle& style, const PaintContext& context, std::uint32_t x,
				  std::uint32_t y, float distance, float depth)
{
	const int lines = std::max(1, style.patternLines);
	const float width = std::max(1.0f, 0.012f * float(std::max(context.right - context.left,
															   context.bottom - context.top)));
	const float centreX = 0.5f * float(context.left + context.right);
	const float centreY = 0.5f * float(context.top + context.bottom);
	const float localX = float(x) + 0.5f - centreX;
	const float localY = float(y) + 0.5f - centreY;
	float mask = 0.0f;
	if (hasPattern(style.pattern, IconPattern::Contours)) {
		for (int line = 0; line < lines; ++line) {
			// Concentric offset curves: the depth gradient is the distance to the outline,
			// so a level set of it *is* an inset copy of the plate.
			const float level = context.maxDepth * float(line + 1) / float(lines + 1);
			const float falloff = 1.0f - smoothStep(width * 0.5f, width * 0.5f + 0.9f,
												   std::fabs(depth - level));
			mask = std::max(mask, falloff);
		}
	}
	if (hasPattern(style.pattern, IconPattern::Diagonals)) {
		const float diagonal =
			std::fabs(std::fabs(localX) - std::fabs(localY)) * 0.70710678f;
		mask = std::max(mask, 1.0f - smoothStep(width * 0.5f, width * 0.5f + 0.9f, diagonal));
	}
	if (hasPattern(style.pattern, IconPattern::Spokes)) {
		const float step = 2.0f * 3.14159265f / (float(lines) * 4.0f);
		const float radius = std::hypot(localX, localY);
		const float angle = std::atan2(localY, localX);
		const float lateral = std::fabs(std::remainder(angle, step));
		const float distanceToSpoke = radius * std::sin(lateral);
		const float ring = smoothStep(context.maxDepth * 0.22f, context.maxDepth * 0.22f + 2.0f,
									  radius) *
						   (1.0f - smoothStep(context.maxDepth * 0.78f,
											  context.maxDepth * 0.88f, radius));
		mask = std::max(mask, (1.0f - smoothStep(width * 0.5f, width * 0.5f + 0.9f,
											   distanceToSpoke)) *
								  ring);
	}
	(void)distance;
	(void)y;
	return clamp01(mask);
}

} // namespace


namespace {

/**
 * @brief Paints one rasterised field with one style.
 * @param composite Surface to paint into.
 * @param field Rasterised layer.
 * @param style The layer's look.
 * @param context Depth, normals, bounds and light for this field.
 * @param paintPattern Whether the plate ornament is drawn (only the plate asks for it).
 */
void paintField(IconComposite& composite, const DistanceField& field, const IconLayerStyle& style,
				const PaintContext& context, bool paintPattern)
{
	const glm::fvec3 white(1.0f);
	const glm::fvec3 black(0.0f);
	const float rampHeight = float(context.bottom - context.top);
	const float rampWidth = float(context.right - context.left);
	const float radialRadius = std::max(1.0f, 0.5f * std::max(rampWidth, rampHeight));
	const float centreX = 0.5f * float(context.left + context.right);
	const float centreY = 0.5f * float(context.top + context.bottom);
	const float opacity = clamp01(style.opacity);

	// A material fill is painted in two passes: one evaluation per pixel over the layer's
	// bounds, then the lighting loop reading what it wrote. That split is what
	// `SurfaceCanvas::shade` does with its height field, and it is what lets the material's
	// micro-height tilt the normal - its *slope* needs neighbours, so the samples cannot be
	// produced inside the shading loop itself.
	const bool materialFill =
		style.fill == IconFillMode::Material && static_cast<bool>(style.material);
	const std::size_t regionWidth = std::size_t(context.right - context.left);
	std::vector<MaterialSample> materialSamples;
	if (materialFill && regionWidth > 0) {
		materialSamples.resize(regionWidth * std::size_t(context.bottom - context.top));
		for (std::uint32_t y = context.top; y < context.bottom; ++y) {
			for (std::uint32_t x = context.left; x < context.right; ++x) {
				const glm::fvec2 position(float(x) + 0.5f, float(y) + 0.5f);
				// The two pipelines disagreed on the sign of a distance and this is the seam:
				// the icon field grows *inwards*, `SurfaceCanvas` feeds its materials a field
				// that grows *outwards*. A material reads the sign - it is how `gemMaterial`
				// knows which end is the centre and how `stoneMaterial` fades its edge wear -
				// so the sample is taken with the icon field negated, and no material has to
				// care which painter is calling it.
				materialSamples[std::size_t(y - context.top) * regionWidth + (x - context.left)] =
					style.material(position, -field.sharp.at(x, y));
			}
		}
	}
	const auto materialAt = [&](int x, int y) -> const MaterialSample& {
		const int clampedX = std::clamp(x, int(context.left), int(context.right) - 1);
		const int clampedY = std::clamp(y, int(context.top), int(context.bottom) - 1);
		return materialSamples[std::size_t(clampedY - int(context.top)) * regionWidth +
							   std::size_t(clampedX - int(context.left))];
	};

	for (std::uint32_t y = context.top; y < context.bottom; ++y) {
		for (std::uint32_t x = context.left; x < context.right; ++x) {
			const float distance = field.sharp.at(x, y);
			const float smooth = field.smooth.at(x, y);
			const float outlineCoverage = clamp01(distance + style.outlineWidth + 0.5f);
			const float fillCoverage = clamp01(distance + 0.5f);

			// Per-layer effects first, in the order gemini applies them: shadow, glow,
			// extrusion, outline, then the face. Every one of them is inside this layer's
			// own bounds, so a layer cannot tint a neighbour it does not reach.
			if (style.shadowOpacity > 0.0f) {
				const float sampled = field.smooth.bilinear(float(x) + 0.5f - style.shadowOffset.x,
															float(y) + 0.5f - style.shadowOffset.y);
				const float soft = std::max(style.shadowSoftness, 0.75f);
				const float amount = smoothStep(-soft, soft, sampled) * style.shadowOpacity * opacity;
				composite.over(x, y, style.shadowColour, amount);
			}
			if (style.glowWidth > 0.0f && style.glowStrength > 0.0f) {
				const float outside = clamp01(-smooth / style.glowWidth);
				const float amount = std::pow(1.0f - outside, std::max(style.glowFalloff, 0.1f)) *
									 style.glowStrength * (1.0f - fillCoverage) * opacity;
				composite.add(x, y, style.glowColour, amount);
			}
			if (style.extrusionDepth > 0.0f) {
				// chatgpt's sidewall: the silhouette shifted along the extrusion direction,
				// minus the front face, which is what makes a flat glyph look lifted.
				const float back = field.smooth.bilinear(
					float(x) + 0.5f - style.extrusionDirection.x * style.extrusionDepth,
					float(y) + 0.5f - style.extrusionDirection.y * style.extrusionDepth);
				const float side = clamp01(back + 0.5f) * (1.0f - fillCoverage) * opacity;
				composite.over(x, y, style.extrusionColour, side);
			}
			if (outlineCoverage > 0.0f) composite.over(x, y, style.edge, outlineCoverage * opacity);
			if (fillCoverage <= 0.0f) continue;

			const float ramp = rampHeight > 0.0f
								   ? clamp01((float(y) + 0.5f - float(context.top)) / rampHeight)
								   : 0.5f;
			const float depth = std::max(context.deep.at(x, y), 0.0f);
			const glm::fvec2 gradient(
				(context.normals.clamped(int(x) + 1, int(y)) -
				 context.normals.clamped(int(x) - 1, int(y))) * 0.5f,
				(context.normals.clamped(int(x), int(y) + 1) -
				 context.normals.clamped(int(x), int(y) - 1)) * 0.5f);
			// The field grows towards the interior, so the outward normal is its negation. A
			// material then tilts it by its micro-height's slope, which is what embossing is:
			// the grain catches the key light per pixel instead of being a colour pattern.
			glm::fvec3 normal(-gradient.x, -gradient.y, 1.0f);
			const MaterialSample* surface = nullptr;
			if (materialFill) {
				surface = &materialSamples[std::size_t(y - context.top) * regionWidth +
										   std::size_t(x - context.left)];
				if (style.materialMicroScale > 0.0f) {
					const float slopeX = (materialAt(int(x) + 1, int(y)).micro -
										  materialAt(int(x) - 1, int(y)).micro) * 0.5f;
					const float slopeY = (materialAt(int(x), int(y) + 1).micro -
										  materialAt(int(x), int(y) - 1).micro) * 0.5f;
					normal += glm::fvec3(-slopeX, -slopeY, 0.0f) * style.materialMicroScale;
				}
			}
			normal = glm::normalize(normal);
			const float lit = glm::dot(normal, context.light);

			glm::fvec3 colour(0.0f);
			switch (style.fill) {
			case IconFillMode::Solid:
				colour = style.hi;
				break;
			case IconFillMode::VerticalGradient:
				colour = glm::mix(style.hi, style.lo, ramp);
				break;
			case IconFillMode::RadialGradient: {
				const float radius = std::hypot(float(x) + 0.5f - centreX, float(y) + 0.5f - centreY);
				colour = glm::mix(style.hi, style.lo, clamp01(radius / radialRadius));
				break;
			}
			case IconFillMode::MetallicBevel: {
				// gemini's chrome: the bevel slope is the distance from the edge, the ramp runs
				// shadow to mid to highlight, and one specular lobe rides on top.
				const float fromEdge = clamp01(smooth / std::max(style.bevelWidth, 0.01f));
				const float slope = (1.0f - fromEdge) * 2.4f;
				const glm::fvec3 metal =
					glm::normalize(glm::fvec3(-gradient.x * slope, -gradient.y * slope, 1.0f));
				const float nDotL = glm::dot(metal, context.light);
				const float nDotH = std::max(0.0f, glm::dot(metal, context.half));
				const float specular = std::pow(nDotH, 18.0f) * style.specular;
				const float tone = clamp01(0.52f + 0.48f * nDotL - 0.12f * ramp);
				const glm::fvec3 base =
					tone > 0.5f ? glm::mix(style.lo, style.hi, (tone - 0.5f) * 2.0f)
								: glm::mix(style.shadowColour, style.lo, tone * 2.0f);
				const float occlusion = lerp(
					0.68f, 1.0f, smoothStep(0.0f, style.bevelWidth * 0.35f, std::max(smooth, 0.0f)));
				colour = base * occlusion + glm::fvec3(specular);
				break;
			}
			case IconFillMode::EmissiveCore: {
				const float core = smoothStep(0.0f, std::max(context.maxDepth * 0.6f, 1.0f), depth);
				colour = glm::mix(style.lo, style.hi, core) * (1.0f + 0.45f * core);
				break;
			}
			case IconFillMode::Material:
				// The material answered its own albedo; the palette reaches it as a tint.
				colour = surface != nullptr ? surface->albedo * style.materialTint : style.hi;
				break;
			}


			// chatgpt's vertical light modulation, then the plate ornament.
			colour *= 1.0f + style.verticalGradient * (0.5f - ramp);
			if (paintPattern && style.pattern != IconPattern::None)
				colour = glm::mix(colour, style.patternColour,
								  patternMask(style, context, x, y, smooth, depth) * 0.85f);

			// The chamfer: a directional edge shade from the blurred field's slope, which is
			// what a bevel is when the only geometry is a distance.
			const float band =
				1.0f - smoothStep(0.0f, std::max(style.bevelWidth, 0.01f), std::max(smooth, 0.0f));
			const float shade = lit * band * style.bevelStrength;
			if (shade > 0.0f) colour = glm::mix(colour, white, clamp01(shade));
			else if (shade < 0.0f) colour = glm::mix(colour, black, clamp01(-shade) * 0.85f);
			// A material answers its own metalness, shine and gloss; the style's numbers scale
			// them, so a gold inlay keeps its sheen without the style having to know the recipe.
			const float metalness =
				surface != nullptr ? std::max(style.metalness, surface->metal) : style.metalness;
			const float shine = surface != nullptr ? surface->shine : 0.0f;
			const float glossExponent =
				surface != nullptr ? lerp(style.glossExponent, surface->gloss, 0.5f)
								   : style.glossExponent;
			if (metalness > 0.0f)
				colour = glm::mix(colour, colour * (0.55f + 0.9f * clamp01(lit)), metalness);
			const float specularAmount =
				surface != nullptr ? style.specular * (0.45f + 0.9f * shine) : style.specular;
			if (specularAmount > 0.0f) {
				const float specular =
					std::pow(std::max(0.0f, glm::dot(normal, context.half)), glossExponent) *
					specularAmount * (0.35f + 0.65f * band);
				colour += glm::fvec3(specular);
			}

			// Bright inner rim: the lit side of the chamfer, kept narrow so it reads as a
			// polished lip rather than a second outline.
			if (style.rimWidth > 0.0f) {
				float rim = 1.0f - smoothStep(style.rimWidth, style.rimWidth + 1.0f,
											  std::max(smooth, 0.0f));
				rim *= 0.30f + 0.70f * clamp01(0.5f + 0.6f * lit);
				colour = glm::mix(colour, style.rim, rim * 0.9f);
			}
			if (style.innerGlowWidth > 0.0f && style.innerGlowStrength > 0.0f) {
				const float inner = 1.0f - clamp01(std::max(smooth, 0.0f) / style.innerGlowWidth);
				colour += style.innerGlowColour * (inner * inner * style.innerGlowStrength);
			}
			if (style.gloss > 0.0f) {
				const float gloss = style.gloss * (1.0f - smoothStep(0.10f, 0.52f, ramp)) *
									smoothStep(style.rimWidth * 0.5f, style.rimWidth + 2.5f,
											   std::max(smooth, 0.0f));
				colour = glm::mix(colour, white, clamp01(gloss) * 0.55f);
			}

			colour = glm::max(colour, glm::fvec3(0.0f));
			const float coverage = fillCoverage * opacity;
			switch (style.blend) {
			case IconBlendMode::Additive:
				composite.add(x, y, colour, coverage);
				break;
			case IconBlendMode::Screen:
				composite.screen(x, y, colour, coverage);
				break;
			case IconBlendMode::Normal:
			default:
				composite.over(x, y, colour, coverage);
				break;
			}
		}
	}
}

} // namespace


namespace {

/// @brief Renders the ray-cast stone cube; declared here because @ref renderIcon dispatches to it.
Gfx::Rgba8Image renderCube(const IconSpec& spec, const IconRenderSettings& settings);

} // namespace

Gfx::Rgba8Image renderIcon(const IconSpec& spec, const IconRenderSettings& settings)
{
	if (settings.size == 0) return Gfx::Rgba8Image();
	if (settings.style == IconStyle::Cube) return renderCube(spec, settings);

	const std::uint32_t size = settings.size;
	const auto roleIndex = [](IconLayerRole role) { return static_cast<std::size_t>(role); };
	constexpr std::size_t roleCount = 6;
	const glm::fvec2 centre(0.5f * float(size));
	const float half = 0.5f * float(size) * (1.0f - 2.0f * settings.margin);

	// One raster field per role, and the style of the first layer that filled it: a role is
	// one shape made of several payloads, exactly as claude's `LayerFields` had it.
	std::array<DistanceField, roleCount> fields = {
		DistanceField(size, size), DistanceField(size, size), DistanceField(size, size),
		DistanceField(size, size), DistanceField(size, size), DistanceField(size, size)
	};
	std::array<IconLayerStyle, roleCount> styles {};
	std::array<bool, roleCount> styled {};
	styled.fill(false);
	for (const IconLayerSpec& layer : spec.layers) {
		if (!layer.field.isValid()) continue;
		const DistanceField field = rasteriseField(
			layer, size, size, layerToPixels(layer, centre, half), layer.grow * half);
		const std::size_t index = roleIndex(layer.role);
		if (index >= roleCount) continue;
		fields[index] = unionFields(fields[index], field);
		if (!styled[index]) {
			styles[index] = layer.style;
			styled[index] = true;
		}
	}
	const auto roleStyle = [&](IconLayerRole role) {
		return styled[roleIndex(role)] ? styles[roleIndex(role)]
									   : iconLayerStyle(role, spec.palette, settings);
	};

	DistanceField& plate = fields[roleIndex(IconLayerRole::Plate)];
	DistanceField& accent = fields[roleIndex(IconLayerRole::Accent)];
	DistanceField& glyph = fields[roleIndex(IconLayerRole::Glyph)];
	DistanceField& overlay = fields[roleIndex(IconLayerRole::Overlay)];
	DistanceField& detail = fields[roleIndex(IconLayerRole::Detail)];
	const DistanceField& cut = fields[roleIndex(IconLayerRole::Cut)];

	// A `Cut` layer is geometry, not paint: it is carved out of the three silhouette roles.
	if (cut.any()) {
		accent = subtractFields(accent, cut);
		glyph = subtractFields(glyph, cut);
		overlay = subtractFields(overlay, cut);
	}

	const IconLayerStyle plateStyle = roleStyle(IconLayerRole::Plate);
	const IconLayerStyle accentStyle = roleStyle(IconLayerRole::Accent);
	const IconLayerStyle glyphStyle = roleStyle(IconLayerRole::Glyph);
	const IconLayerStyle overlayStyle = roleStyle(IconLayerRole::Overlay);
	const IconLayerStyle detailStyle = roleStyle(IconLayerRole::Detail);

	IconComposite composite(size, size);
	const glm::fvec3 shadowColour(0.08f, 0.03f, 0.14f);

	// Whole-stack shadow, then the plate, then the stack's contact shadow on the plate:
	// claude's order, which is what keeps the plate's bevel out from under the shadow.
	if (settings.dropShadow && settings.shadowStrength > 0.0f) {
		Plane silhouette(size, size, 0.0f);
		growCoverage(silhouette, coverageOf(plate.sharp, plateStyle.outlineWidth));
		growCoverage(silhouette, coverageOf(accent.sharp, accentStyle.outlineWidth));
		growCoverage(silhouette, coverageOf(glyph.sharp, glyphStyle.outlineWidth));
		growCoverage(silhouette, coverageOf(overlay.sharp, overlayStyle.outlineWidth));
		paintShadow(composite, silhouette,
					glm::fvec2(0.0f, settings.shadowOffset * float(size)),
					settings.shadowBlur * float(size), settings.shadowStrength, nullptr,
					shadowColour);
	}


	if (plate.any()) {
		paintField(composite, plate, plateStyle,
				   makeContext(plate, plateStyle, settings.lightDirection, settings.ambient), true);
		if (settings.dropShadow && settings.shadowStrength > 0.0f) {
			Plane stack(size, size, 0.0f);
			growCoverage(stack, coverageOf(accent.sharp, accentStyle.outlineWidth));
			growCoverage(stack, coverageOf(glyph.sharp, glyphStyle.outlineWidth));
			growCoverage(stack, coverageOf(overlay.sharp, overlayStyle.outlineWidth));
			const Plane clip = coverageOf(plate.sharp);
			paintShadow(composite, stack,
						glm::fvec2(settings.shadowOffset * float(size) * 0.4f,
								   settings.shadowOffset * float(size) * 0.9f),
						settings.shadowBlur * float(size) * 0.8f,
						std::min(1.0f, settings.shadowStrength * 1.2f), &clip, shadowColour);
		}
	}

	if (accent.any())
		paintField(composite, accent, accentStyle,
				   makeContext(accent, accentStyle, settings.lightDirection, settings.ambient),
				   false);
	if (glyph.any())
		paintField(composite, glyph, glyphStyle,
				   makeContext(glyph, glyphStyle, settings.lightDirection, settings.ambient),
				   false);
	if (overlay.any())
		paintField(composite, overlay, overlayStyle,
				   makeContext(overlay, overlayStyle, settings.lightDirection, settings.ambient),
				   false);
	if (detail.any())
		paintField(composite, detail, detailStyle,
				   makeContext(detail, detailStyle, settings.lightDirection, settings.ambient),
				   false);

	// The atmosphere: grok's soft glow and claude's halo, one blurred silhouette added in the
	// palette's glow colour.
	if (settings.glowWidth > 0.0f && settings.glowStrength > 0.0f) {
		Plane silhouette(size, size, 0.0f);
		growCoverage(silhouette, coverageOf(plate.sharp, plateStyle.outlineWidth));
		growCoverage(silhouette, coverageOf(accent.sharp, accentStyle.outlineWidth));
		growCoverage(silhouette, coverageOf(glyph.sharp, glyphStyle.outlineWidth));
		growCoverage(silhouette, coverageOf(overlay.sharp, overlayStyle.outlineWidth));
		blur(silhouette, settings.glowWidth * float(size));
		for (std::uint32_t y = 0; y < size; ++y) {
			for (std::uint32_t x = 0; x < size; ++x)
				composite.add(x, y, spec.palette.glow,
							  silhouette.at(x, y) * settings.glowStrength * 0.5f);
		}
	}

	return composite.resolve();
}


namespace {

/**
 * @brief Bilinearly samples a colour field.
 * @param data Row-major colours, `size * size` entries.
 * @param size Field side in texels.
 * @param texel Position in texels; centres at `+0.5`.
 * @return The filtered colour.
 */
glm::fvec3 sampleColour(const std::vector<glm::fvec3>& data, std::uint32_t size, glm::fvec2 texel)
{
	const float x = std::clamp(texel.x, 0.0f, float(size));
	const float y = std::clamp(texel.y, 0.0f, float(size));
	const float localX = x - 0.5f;
	const float localY = y - 0.5f;
	const int x0 = int(std::floor(localX));
	const int y0 = int(std::floor(localY));
	const int last = int(size) - 1;
	const auto at = [&data, size, last](int ix, int iy) {
		const std::uint32_t cx = std::uint32_t(std::clamp(ix, 0, last));
		const std::uint32_t cy = std::uint32_t(std::clamp(iy, 0, last));
		return data[std::size_t(cy) * size + cx];
	};
	return Elv::Util::blerp(at(x0, y0), at(x0 + 1, y0), at(x0, y0 + 1), at(x0 + 1, y0 + 1),
							localX - float(x0), localY - float(y0));
}

/// @brief One cube face's material: albedo, emissive, height and gloss.
struct FaceTexture {
	/// @brief Face side in texels.
	std::uint32_t size = 0;
	/// @brief Row-major albedo.
	std::vector<glm::fvec3> albedo;
	/// @brief Row-major emissive tint.
	std::vector<glm::fvec3> emissive;
	/// @brief Micro-height, in face units.
	Plane height;
	/// @brief Gloss amount in `[0, 1]`.
	Plane gloss;

	/**
	 * @brief Allocates a blank face.
	 * @param side Face side in texels.
	 */
	explicit FaceTexture(std::uint32_t side)
		: size(side), albedo(std::size_t(side) * side, glm::fvec3(0.0f)),
		  emissive(std::size_t(side) * side, glm::fvec3(0.0f)), height(side, side),
		  gloss(side, side)
	{
	}

	/// @brief Filters the albedo at a texel position.
	glm::fvec3 albedoAt(glm::fvec2 texel) const { return sampleColour(albedo, size, texel); }

	/// @brief Filters the emissive tint at a texel position.
	glm::fvec3 emissiveAt(glm::fvec2 texel) const { return sampleColour(emissive, size, texel); }
};

/**
 * @brief Builds one stone face: grain, a recessed panel and a machined groove around it.
 * @param side Face side in texels.
 * @param palette Colours of the material.
 * @param seed Noise seed.
 * @return The face; albedo, height and gloss filled in.
 *
 * The three noise octaves are `Euph::Util::Noise` calls, not a private hash: the reference
 * cube carried its own `HashU`/`ValueNoise`/`Fbm`, which is the duplication the reuse policy
 * exists to stop.
 */
FaceTexture makeStoneFace(std::uint32_t side, const IconPalette& palette, std::uint32_t seed)
{
	FaceTexture face(side);
	const SdfFunction panel = roundedBox(glm::fvec2(-0.8f, -0.8f), glm::fvec2(0.8f, 0.8f), 0.13f);
	for (std::uint32_t y = 0; y < side; ++y) {
		for (std::uint32_t x = 0; x < side; ++x) {
			const float u = (float(x) + 0.5f) / float(side) * 2.0f - 1.0f;
			const float v = (float(y) + 0.5f) / float(side) * 2.0f - 1.0f;
			const float coarse =
				Euph::Util::Noise::latticeGradientFbm2D(u * 3.0f + 10.0f, v * 3.0f + 10.0f, seed, 4);
			const float medium =
				Euph::Util::Noise::latticeGradientFbm2D(u * 24.0f, v * 24.0f, seed + 101u, 3);
			const float fine =
				Euph::Util::Noise::latticeGradient2D(u * 90.0f, v * 90.0f, seed + 55u);
			const float tone = clamp01(0.72f + (coarse - 0.5f) * 0.8f + (medium - 0.5f) * 0.45f +
									   (fine - 0.5f) * 0.15f);
			glm::fvec3 stone = glm::mix(palette.stoneDark, palette.stoneLight, tone);
			const float distance = panel(glm::fvec2(u, v));
			const float recess = 1.0f - smoothStep(-0.05f, 0.0f, distance);
			const float groove = std::exp(-(distance * distance) / (0.012f * 0.012f));
			stone *= (1.0f - 0.10f * recess) * (1.0f - 0.35f * groove);
			const std::size_t index = std::size_t(y) * side + x;
			face.albedo[index] = stone;
			face.height.values[index] =
				(medium - 0.5f) * 0.012f + (fine - 0.5f) * 0.004f - 0.06f * recess;
			face.gloss.values[index] = 0.22f + 0.12f * (1.0f - tone);
		}
	}
	return face;
}

/**
 * @brief Slab intersection test against the axis-aligned cube.
 * @param origin Ray origin.
 * @param direction Ray direction; need not be normalized.
 * @param hit Receives the distance along @p direction.
 * @param axis Receives the axis the ray entered through.
 * @param sign Receives the entry face's sign.
 * @return True when the ray hits the cube.
 */
bool rayBox(glm::vec3 origin, glm::vec3 direction, float& hit, int& axis, float& sign)
{
	float near = -1.0e30f;
	float far = 1.0e30f;
	int nearAxis = -1;
	float nearSign = 0.0f;
	for (int component = 0; component < 3; ++component) {
		const float start = origin[component];
		const float delta = direction[component];
		if (std::fabs(delta) < 1.0e-8f) {
			if (std::fabs(start) > 1.0f) return false;
			continue;
		}
		float first = (-1.0f - start) / delta;
		float second = (1.0f - start) / delta;
		const float entrySign = delta > 0.0f ? -1.0f : 1.0f;
		if (first > second) std::swap(first, second);
		if (first > near) {
			near = first;
			nearAxis = component;
			nearSign = entrySign;
		}
		far = std::min(far, second);
		if (near > far) return false;
	}
	if (nearAxis < 0) return false;
	hit = near;
	axis = nearAxis;
	sign = nearSign;
	return true;
}

} // namespace


namespace {

/**
 * @brief Renders the glowing stone cube: a chamfered box with the icon inlaid into its front.
 * @param spec Layer stack and palette.
 * @param settings Cube camera, sizes and glow.
 * @return The shaded image.
 */
Gfx::Rgba8Image renderCube(const IconSpec& spec, const IconRenderSettings& settings)
{
	const std::uint32_t faceSide = std::max<std::uint32_t>(32, settings.faceResolution);
	const std::uint32_t smallSide = std::max<std::uint32_t>(16, faceSide / 2);
	const std::uint32_t output = settings.size;

	// 1. The emblem: the whole glyph stack, painted on transparency by the flat pipeline.
	IconRenderSettings emblemSettings = settings;
	emblemSettings.style = IconStyle::Glyph;
	emblemSettings.size = faceSide;
	emblemSettings.margin = 0.02f;
	emblemSettings.dropShadow = false;
	emblemSettings.glowWidth = 0.14f;
	emblemSettings.glowStrength = 1.0f;
	const IconLayerStyle glowStyle =
		iconLayerStyle(IconLayerRole::Glyph, spec.palette, emblemSettings);
	IconSpec emblemSpec;
	emblemSpec.palette = spec.palette;
	DistanceField dishField(faceSide, faceSide);
	const float dishHalf = 0.5f * float(faceSide) * settings.cubeContentScale;
	const glm::fvec2 faceCentre(0.5f * float(faceSide));
	for (const IconLayerSpec& layer : spec.layers) {
		if (layer.role == IconLayerRole::Plate) {
			if (layer.field.isValid()) {
				dishField = unionFields(
					dishField, rasteriseField(layer, faceSide, faceSide,
											  layerToPixels(layer, faceCentre, dishHalf),
											  layer.grow * dishHalf));
			}
			continue;
		}
		IconLayerSpec copy = layer;
		if (copy.role != IconLayerRole::Cut) {
			copy.role = IconLayerRole::Glyph;
			// A textured layer keeps its own material and only borrows the emblem's glow; a
			// flat one takes the glow recipe wholesale, which is what the cube always did.
			copy.style = layer.style.fill == IconFillMode::Material ? layer.style : glowStyle;
		}
		emblemSpec.layers.push_back(copy);
	}
	const Gfx::Rgba8Image emblem =
		emblemSpec.layers.empty() ? Gfx::Rgba8Image() : renderIcon(emblemSpec, emblemSettings);

	// 2. The front face: stone, a recessed dish with concentric grooves, then the emblem.
	FaceTexture front = makeStoneFace(faceSide, spec.palette, settings.seed);
	const float px = float(faceSide) / 256.0f;
	Plane dishCoverage(faceSide, faceSide, 0.0f);
	if (dishField.any()) {
		dishCoverage = coverageOf(dishField.sharp);
		Plane soft = dishCoverage;
		blur(soft, 1.6f * px);
		const Plane deep = deepDistance(dishField);
		for (std::uint32_t y = 0; y < faceSide; ++y) {
			for (std::uint32_t x = 0; x < faceSide; ++x) {
				const std::size_t index = std::size_t(y) * faceSide + x;
				const float coverage = dishCoverage.values[index];
				if (coverage <= 0.0f && soft.values[index] <= 0.0f) continue;
				const float ring = 0.5f + 0.5f * std::cos(2.0f * 3.14159265f * deep.values[index] /
														  (10.0f * px));
				const glm::fvec3 dish =
					spec.palette.dish * ((0.80f + 0.45f * (1.0f - float(y) / float(faceSide))) *
										 (1.0f - 0.22f * ring));
				front.albedo[index] = glm::mix(front.albedo[index], dish, coverage);
				front.gloss.values[index] = lerp(front.gloss.values[index], 0.65f, coverage);
				front.height.values[index] += -0.11f * soft.values[index] + 0.004f * ring * coverage;
			}
		}
	}

	Plane emblemCoverage(faceSide, faceSide, 0.0f);
	const Euph::Media::Image::ImageDimensions& emblemDimensions = emblem.getDimensions();
	if (emblemDimensions.width == faceSide && emblemDimensions.height == faceSide) {
		const std::span<const Euph::Media::Image::PixelRGBA_U8> pixels = emblem.getPixels();
		for (std::size_t index = 0; index < pixels.size(); ++index) {
			glm::fvec4 kernel;
			pixels[index].toKernel(kernel);
			emblemCoverage.values[index] = kernel.a;
			const glm::fvec3 colour(kernel.x, kernel.y, kernel.z);
			front.albedo[index] = glm::mix(front.albedo[index], colour * 0.9f, kernel.a);
			front.emissive[index] = glm::mix(front.emissive[index], colour * 0.55f, kernel.a);
			front.gloss.values[index] = lerp(front.gloss.values[index], 0.95f, kernel.a);
			front.height.values[index] += 0.045f * kernel.a;
		}
		Plane bleed = emblemCoverage;
		blur(bleed, 6.0f * px);
		Plane tight = emblemCoverage;
		blur(tight, 2.0f * px);
		for (std::size_t index = 0; index < front.emissive.size(); ++index) {
			const float amount = (bleed.values[index] * 0.55f + tight.values[index] * 0.5f) *
								 (1.0f - emblemCoverage.values[index]);
			front.emissive[index] += spec.palette.glow * amount;
		}
	}

	const FaceTexture top = makeStoneFace(smallSide, spec.palette, settings.seed * 7u + 3u);
	const FaceTexture flank = makeStoneFace(smallSide, spec.palette, settings.seed * 13u + 5u);

	// 3. The camera: two rotations, then the box is fitted into the canvas. `glm::rotate`
	//    only exists for mat4, so the two 3x3 rotations are written out - the same matrices
	//    claude's `Mat3::RotX`/`RotY` built for this exact shot.
	const auto rotateX = [](float angle) {
		const float c = std::cos(angle);
		const float s = std::sin(angle);
		glm::mat3 matrix(1.0f);
		matrix[1][1] = c;
		matrix[1][2] = s;
		matrix[2][1] = -s;
		matrix[2][2] = c;
		return matrix;
	};
	const auto rotateY = [](float angle) {
		const float c = std::cos(angle);
		const float s = std::sin(angle);
		glm::mat3 matrix(1.0f);
		matrix[0][0] = c;
		matrix[0][2] = -s;
		matrix[2][0] = s;
		matrix[2][2] = c;
		return matrix;
	};
	const glm::mat3 rotation = rotateX(glm::radians(settings.cubePitchDegrees)) *
							   rotateY(glm::radians(settings.cubeYawDegrees));
	const glm::mat3 inverse = glm::transpose(rotation);
	float minX = 1.0e9f;
	float maxX = -1.0e9f;
	float minY = 1.0e9f;
	float maxY = -1.0e9f;
	for (int corner = 0; corner < 8; ++corner) {
		const glm::vec3 point = rotation * glm::vec3((corner & 1) ? 1.0f : -1.0f,
													(corner & 2) ? 1.0f : -1.0f,
													(corner & 4) ? 1.0f : -1.0f);
		minX = std::min(minX, point.x);
		maxX = std::max(maxX, point.x);
		minY = std::min(minY, point.y);
		maxY = std::max(maxY, point.y);
	}
	const float scale =
		settings.cubeFill * float(output) / std::max(maxX - minX, maxY - minY);
	const float centreX = 0.5f * (minX + maxX);
	const float centreY = 0.5f * (minY + maxY);
	const glm::vec3 light = glm::normalize(glm::vec3(-0.45f, 0.78f, 0.55f));
	const glm::vec3 halfVector = glm::normalize(light + glm::vec3(0.0f, 0.0f, 1.0f));
	const glm::vec3 direction = inverse * glm::vec3(0.0f, 0.0f, -1.0f);


	// 4. The cube's own shading: face material, chamfered edges, key light, specular and the
	// glow fresnel. claude's `shade` lambda, with the noise replaced by the face textures.
	const auto shade = [&](const glm::vec3& point, int axis, float sign) {
		const int along = (axis + 1) % 3;
		const int across = (axis + 2) % 3;
		const FaceTexture* texture =
			(axis == 2 && sign > 0.0f) ? &front : (axis == 1 ? &top : &flank);
		const float u = point[along];
		const float v = point[across];
		const float texelX = (u + 1.0f) * 0.5f * float(texture->size);
		const float texelY = (1.0f - v) * 0.5f * float(texture->size);
		glm::fvec3 colour = texture->albedoAt(glm::fvec2(texelX, texelY));
		const glm::fvec3 emissive = texture->emissiveAt(glm::fvec2(texelX, texelY));
		const float gloss = texture->gloss.bilinear(texelX, texelY);
		const float heightU = (texture->height.bilinear(texelX + 1.0f, texelY) -
							   texture->height.bilinear(texelX - 1.0f, texelY)) *
							  float(texture->size) * 0.25f;
		const float heightV = -(texture->height.bilinear(texelX, texelY + 1.0f) -
								texture->height.bilinear(texelX, texelY - 1.0f)) *
							  float(texture->size) * 0.25f;

		glm::vec3 normal(0.0f);
		normal[axis] = sign;
		normal[along] = -heightU;
		normal[across] = -heightV;
		float bevelGlow = 0.0f;
		const float edge = 1.0f - std::max(std::fabs(u), std::fabs(v));
		if (edge < settings.cubeBevel) {
			const float falloff = 1.0f - edge / std::max(settings.cubeBevel, 1.0e-4f);
			const int tilted = std::fabs(u) > std::fabs(v) ? along : across;
			const float side = (tilted == along ? u : v) >= 0.0f ? 1.0f : -1.0f;
			normal[tilted] += side * falloff * falloff * 1.25f;
			colour *= 1.0f + 0.20f * falloff * falloff;
			bevelGlow = falloff * falloff;
		}
		normal = glm::normalize(normal);
		const glm::vec3 cameraNormal = glm::normalize(rotation * normal);
		const float nDotL = std::max(0.0f, glm::dot(cameraNormal, light));
		const float hemisphere = cameraNormal.y * 0.5f + 0.5f;
		// The top face is darkened so the glowing inlay on the front face reads against it -
		// claude's `topDarken`, and the reason the reference cubes do not look like white boxes.
		const bool isTopFace = axis == 1 && sign > 0.0f;
		const float topDarken = isTopFace ? 0.62f : 1.0f;
		const glm::fvec3 ambient = glm::mix(glm::fvec3(0.50f, 0.50f, 0.58f),
											glm::fvec3(0.86f, 0.90f, 0.98f), hemisphere);
		glm::fvec3 lit = colour * ((ambient * 0.78f +
								   glm::fvec3(1.0f, 0.97f, 0.93f) * (nDotL * 0.62f)) *
								  topDarken);
		const float specular = std::pow(std::max(0.0f, glm::dot(cameraNormal, halfVector)), 38.0f) *
							   gloss * 0.85f;
		lit += glm::fvec3(specular) + emissive;
		const float fresnel = std::pow(1.0f - std::max(0.0f, cameraNormal.z), 3.0f);
		lit += spec.palette.glow * (settings.cubeGlowStrength *
									(0.30f * fresnel + 0.10f * bevelGlow));
		return glm::max(lit, glm::fvec3(0.0f));
	};

	// 5. One ray per sub-sample: the box is convex, so the slab test is exact and no
	//    marching is needed (gemini sphere-traced it; the result is the same picture).
	IconComposite composite(output, output);
	Plane coverage(output, output, 0.0f);
	std::vector<glm::fvec3> accumulated(std::size_t(output) * output, glm::fvec3(0.0f));
	const std::uint32_t samples = std::max<std::uint32_t>(1, settings.supersample);
	for (std::uint32_t y = 0; y < output; ++y) {
		for (std::uint32_t x = 0; x < output; ++x) {
			glm::fvec3 sum(0.0f);
			int hits = 0;
			for (std::uint32_t j = 0; j < samples; ++j) {
				for (std::uint32_t i = 0; i < samples; ++i) {
					const float sampleX = float(x) + (float(i) + 0.5f) / float(samples);
					const float sampleY = float(y) + (float(j) + 0.5f) / float(samples);
					const glm::vec3 screen((sampleX - 0.5f * float(output)) / scale + centreX,
										   -(sampleY - 0.5f * float(output)) / scale + centreY,
										   10.0f);
					const glm::vec3 origin = inverse * screen;
					float distance = 0.0f;
					float sign = 0.0f;
					int axis = 0;
					if (!rayBox(origin, direction, distance, axis, sign)) continue;
					sum += shade(origin + direction * distance, axis, sign);
					++hits;
				}
			}
			if (hits == 0) continue;
			accumulated[std::size_t(y) * output + x] = sum / float(hits);
			coverage.at(x, y) = float(hits) / float(samples * samples);
		}
	}

	// 6. Compose: shadow, halo, then the cube over both.
	const glm::fvec3 shadowColour(0.08f, 0.03f, 0.14f);
	paintShadow(composite, coverage, glm::fvec2(0.010f * float(output), 0.035f * float(output)),
				0.028f * float(output), settings.cubeShadowStrength, nullptr, shadowColour);
	Plane halo = coverage;
	blur(halo, settings.cubeGlowRadius * float(output));
	Plane tightHalo = coverage;
	blur(tightHalo, settings.cubeGlowRadius * float(output) * 0.4f);
	for (std::uint32_t y = 0; y < output; ++y) {
		for (std::uint32_t x = 0; x < output; ++x) {
			const float amount = clamp01((1.35f * halo.at(x, y) + 0.65f * tightHalo.at(x, y)) *
										 settings.cubeGlowStrength);
			composite.add(x, y, spec.palette.glow, amount);
			const float cubeCoverage = coverage.at(x, y);
			if (cubeCoverage > 0.0f)
				composite.over(x, y, accumulated[std::size_t(y) * output + x], cubeCoverage);
		}
	}
	return composite.resolve();
}

} // namespace


const IconAtlasRect* IconAtlas::find(std::string_view name) const noexcept
{
	for (const IconAtlasRect& rectangle : parts) {
		if (rectangle.name == name) return &rectangle;
	}
	return nullptr;
}

IconAtlas buildIconAtlas(std::span<const IconAtlasEntry> entries, const IconAtlasSettings& settings)
{
	IconAtlas atlas;
	if (entries.empty() || settings.atlasWidth == 0 || settings.size == 0) return atlas;

	IconRenderSettings render = settings.render;
	render.size = settings.size;
	std::vector<Gfx::Rgba8Image> images;
	images.reserve(entries.size());
	std::vector<glm::uvec2> sizes;
	sizes.reserve(entries.size());
	for (const IconAtlasEntry& entry : entries) {
		images.push_back(renderIcon(entry.spec, render));
		sizes.push_back(glm::uvec2(settings.size, settings.size));
	}

	const ShelfPack packed = shelfPack(sizes, settings.atlasWidth, settings.gap);
	if (!packed.isValid()) return atlas;
	atlas.image = Gfx::Rgba8Image(packed.width, packed.height);
	atlas.parts.reserve(entries.size());
	for (std::size_t index = 0; index < entries.size(); ++index) {
		const ShelfPlacement& placement = packed.placements[index];
		Gfx::blitOver(atlas.image, images[index], glm::uvec2(placement.x, placement.y));
		IconAtlasRect rectangle;
		rectangle.name = entries[index].name;
		rectangle.x = placement.x;
		rectangle.y = placement.y;
		rectangle.width = placement.width;
		rectangle.height = placement.height;
		atlas.parts.push_back(std::move(rectangle));
	}
	return atlas;
}

} // namespace Procedural
} // namespace Lotte

