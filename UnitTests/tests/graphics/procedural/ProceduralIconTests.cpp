/**
 * @file ProceduralIconTests.cpp
 * @brief Checks the procedural icon pipeline: payload, glyphs, renderer, atlas, padding.
 *
 * The icon port is three layers, and the checks follow them: the SDF payload keeps the
 * FontPacker padding convention (so an icon and a glyph size a quad the same way), the stock
 * glyph library is real geometry that survives both the analytic and the raster form, and the
 * renderer produces a covered, deterministic image for every style - with the `Cut` role
 * actually removing pixels rather than merely being listed.
 */
#include <catch2/catch_test_macros.hpp>
#include <Sandbox/IconDemo.hpp>
#include <Sandbox/IconSetJson.hpp>
#include <Lotte/Procedural/LteGuiAtlas.hpp>
#include <Lotte/Procedural/LteGuiMaterials.hpp>
#include <Lotte/Procedural/LteIconGlyphs.hpp>
#include <Lotte/Procedural/LteIconRenderer.hpp>
#include <Lotte/Procedural/LteIconSdf.hpp>
#include <Lotte/Procedural/LteSdf.hpp>
#include <Lotte/Procedural/LteShelfPack.hpp>
#include <Lotte/Procedural/LteSurfaceCanvas.hpp>
#include <Euphemy/Io/EuphMemoryDevice.hpp>
#include <Euphemy/Media/Image/EuphImageDecodeTarget.hpp>
#include <Euphemy/Media/Image/EuphPNG.hpp>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace Lotte::Procedural;

/// @brief Fraction of an image's pixels that carry a visible alpha.
double coveredFraction(const Lotte::Gfx::Rgba8Image& image)
{
	const auto pixels = image.getPixels();
	if (pixels.empty()) return 0.0;
	std::size_t covered = 0;
	for (const Euph::Media::Image::PixelRGBA_U8& pixel : pixels) {
		if (pixel.a > 8) ++covered;
	}
	return double(covered) / double(pixels.size());
}

/// @brief Per-channel means of the covered pixels.
glm::dvec3 meanChannels(const Lotte::Gfx::Rgba8Image& image)
{
	glm::dvec3 sum(0.0);
	std::size_t count = 0;
	for (const Euph::Media::Image::PixelRGBA_U8& pixel : image.getPixels()) {
		if (pixel.a <= 8) continue;
		sum += glm::dvec3(pixel.r, pixel.g, pixel.b);
		++count;
	}
	return count > 0 ? sum / double(count) : glm::dvec3(0.0);
}

/// @brief Whether two images hold the same pixels.
bool imagesEqual(const Lotte::Gfx::Rgba8Image& a, const Lotte::Gfx::Rgba8Image& b)
{
	const auto left = a.getPixels();
	const auto right = b.getPixels();
	if (left.size() != right.size()) return false;
	return std::equal(left.begin(), left.end(), right.begin(), [](const auto& x, const auto& y) {
		return x.r == y.r && x.g == y.g && x.b == y.b && x.a == y.a;
	});
}

/// @brief Median luminance step between horizontally adjacent opaque pixels.
///
/// A fill that is flat or a slow gradient steps by well under one level per pixel; a surface
/// that carries grain steps by several. The median is what makes the number robust: a handful
/// of rim and outline pixels step by tens of levels, and a mean would report those instead of
/// the face. Only opaque neighbours count, so the silhouette's edge is out of it too.
double medianNeighbourStep(const Lotte::Gfx::Rgba8Image& image)
{
	const auto& dimensions = image.getDimensions();
	const auto pixels = image.getPixels();
	if (dimensions.width < 2 || pixels.empty()) return 0.0;
	const auto luminance = [](const Euph::Media::Image::PixelRGBA_U8& pixel) {
		return 0.2126 * double(pixel.r) + 0.7152 * double(pixel.g) + 0.0722 * double(pixel.b);
	};
	std::vector<double> steps;
	steps.reserve(std::size_t(dimensions.width) * dimensions.height);
	for (std::uint32_t y = 0; y < dimensions.height; ++y) {
		for (std::uint32_t x = 0; x + 1 < dimensions.width; ++x) {
			const Euph::Media::Image::PixelRGBA_U8& left =
				pixels[std::size_t(y) * dimensions.width + x];
			const Euph::Media::Image::PixelRGBA_U8& right =
				pixels[std::size_t(y) * dimensions.width + x + 1];
			if (left.a <= 200 || right.a <= 200) continue;
			steps.push_back(std::abs(luminance(left) - luminance(right)));
		}
	}
	if (steps.empty()) return 0.0;
	const std::size_t middle = steps.size() / 2;
	std::nth_element(steps.begin(), steps.begin() + std::ptrdiff_t(middle), steps.end());
	return steps[middle];
}

/// @brief A glyph payload at a small size, ready to hand to the renderer.
IconSdfImage makePayload(IconGlyph glyph, std::uint32_t size = 32,
						 IconSdfFormat format = IconSdfFormat::Grey8)
{
	IconSdfRasterSettings settings;
	settings.size = size;
	settings.padding = 4;
	settings.supersample = 1;
	settings.format = format;
	return rasteriseIconShape(iconGlyphShape(glyph), settings);
}

/// @brief One layer of a spec, dressed by the role's recipe.
IconLayerSpec makeLayer(const IconSdfView& field, IconLayerRole role, const IconPalette& palette,
						const IconRenderSettings& settings, float scale = 1.0f)
{
	IconLayerSpec layer;
	layer.field = field;
	layer.role = role;
	layer.scale = scale;
	layer.style = iconLayerStyle(role, palette, settings);
	return layer;
}

} // namespace

TEST_CASE("Shelf pack: the placements tile the sheet without overlap", "[procedural][icon]")
{
	const std::vector<glm::uvec2> sizes = { glm::uvec2(40, 20), glm::uvec2(60, 40),
										   glm::uvec2(60, 24) };
	const ShelfPack pack = shelfPack(sizes, 128, 4);
	REQUIRE(pack.isValid());
	REQUIRE(pack.placements.size() == sizes.size());
	REQUIRE(pack.width == 128);
	for (std::size_t index = 0; index < sizes.size(); ++index) {
		const ShelfPlacement& placement = pack.placements[index];
		REQUIRE(placement.width == sizes[index].x);
		REQUIRE(placement.height == sizes[index].y);
		REQUIRE(placement.x + placement.width <= pack.width);
		REQUIRE(placement.y + placement.height <= pack.height);
	}
	// The first two fit on one shelf (40 + 4 + 60 = 104 <= 128), the third wraps
	// (104 + 4 + 60 > 128), so the sheet is 40 + 4 + 24 tall.
	REQUIRE(pack.placements[0].y == pack.placements[1].y);
	REQUIRE(pack.placements[2].y == 44);
	REQUIRE(pack.height == 68);
	REQUIRE(pack.placements[2].x == 0);
	// Degenerate settings pack nothing instead of dividing by zero.
	REQUIRE_FALSE(shelfPack(sizes, 0, 4).isValid());
	REQUIRE_FALSE(shelfPack({}, 128, 4).isValid());
}

TEST_CASE("Icon payload: the padding block is the FontPacker one", "[procedural][icon]")
{
	IconSdfRasterSettings settings;
	settings.size = 32;
	settings.padding = 4;
	settings.supersample = 2;
	const IconSdfImage image = rasteriseIconShape(iconGlyphShape(IconGlyph::Circle), settings);
	REQUIRE(image.isValid());
	REQUIRE(image.format() == IconSdfFormat::Grey8);
	REQUIRE(image.width() == 32);
	REQUIRE(image.height() == 32);

	const IconSdfMetrics& metrics = image.metrics;
	REQUIRE(metrics.processingSize == 64);
	REQUIRE(metrics.actualSize == 32);
	REQUIRE(metrics.padding == 4);
	// P * S / L, the formula `StoredVectorImage` uses.
	REQUIRE(std::fabs(metrics.paddingInTexels() - 2.0f) < 1.0e-6f);
	REQUIRE(std::fabs(metrics.contentFraction() - 0.875f) < 1.0e-6f);
	REQUIRE(std::fabs(metrics.quadExpansion().x - 1.0f / 0.875f) < 1.0e-6f);
	// UV to content and back: the content box sits inside the padding runway.
	REQUIRE(std::fabs(metrics.uvToContent(glm::fvec2(0.5f)).x - 0.5f) < 1.0e-6f);
	REQUIRE(std::fabs(metrics.contentToUv(glm::fvec2(0.0f)).x - 0.0625f) < 1.0e-6f);
}

TEST_CASE("Icon payload: a grey field is inside at the centre and outside at the corner",
		  "[procedural][icon]")
{
	const IconSdfImage image = makePayload(IconGlyph::Circle, 32);
	const IconSdfView view = image.view();
	REQUIRE(view.isValid());
	// The circle fills the box, so the centre is well inside and the corner well outside.
	REQUIRE(view.sampleSharp(glm::fvec2(16.0f, 16.0f)) > 0.55f);
	REQUIRE(view.sampleSharp(glm::fvec2(1.5f, 1.5f)) < 0.45f);
	// The gradient points towards the interior on the left half.
	REQUIRE(view.gradientSmooth(glm::fvec2(8.0f, 16.0f)).x > 0.0f);
	// Outside the payload the distance keeps falling: the rectangle itself costs distance.
	REQUIRE(view.sampleSharp(glm::fvec2(-6.0f, 16.0f)) <
			view.sampleSharp(glm::fvec2(1.0f, 16.0f)));
}

TEST_CASE("Icon payload: an analytic field rasterises with the same polarity as a contour",
		  "[procedural][icon]")
{
	// An `SdfFunction` is negative inside; an encoded payload is positive inside. The bust
	// icon caught this the hard way - it came out as the *outline* of a bust - so the two
	// rasterisers are compared here instead of trusted.
	IconSdfRasterSettings settings;
	settings.size = 32;
	settings.padding = 4;
	settings.supersample = 1;
	const IconSdfImage analytic = rasteriseIconSdf(
		roundedBox(glm::fvec2(0.12f), glm::fvec2(0.88f), 0.08f), settings);
	REQUIRE(analytic.isValid());
	REQUIRE(analytic.format() == IconSdfFormat::Grey8);
	// Filled in the middle, empty in the corner, and the interior is a real distance rather
	// than the plateau an inverted field would give at the edge.
	REQUIRE(analytic.view().sampleSharp(glm::fvec2(16.0f, 16.0f)) > 0.6f);
	REQUIRE(analytic.view().sampleSharp(glm::fvec2(1.5f, 1.5f)) < 0.45f);

	// The same square as a contour: the two fields have to agree where they are sampled. The
	// probes avoid the corners, which is the one place a rounded box and a sharp polygon are
	// allowed to differ.
	const IconShape square = { { glm::fvec2(0.12f, 0.12f), glm::fvec2(0.88f, 0.12f),
								 glm::fvec2(0.88f, 0.88f), glm::fvec2(0.12f, 0.88f) } };
	const IconSdfImage contour = rasteriseIconShape(square, settings);
	REQUIRE(contour.isValid());
	for (const glm::fvec2 probe : { glm::fvec2(16.0f, 16.0f), glm::fvec2(8.8f, 16.0f),
									glm::fvec2(16.0f, 23.2f), glm::fvec2(4.5f, 4.5f) }) {
		CAPTURE(probe.x, probe.y);
		REQUIRE(std::fabs(analytic.view().sampleSharp(probe) -
						  contour.view().sampleSharp(probe)) < 0.05f);
	}
}

TEST_CASE("Icon payload: the bust shapes are solid silhouettes, not outlines",
		  "[procedural][icon][catalogue]")
{
	// The demo's own bust payload (the head and shoulders the reference built from a closed
	// form), sampled at the head and at the shoulder: both are inside, the gap between the
	// head and the shoulder box is not.
	Sandbox::IconPayloads payloads(48, IconSdfFormat::MsdfaRgba8, 1);
	const std::vector<Sandbox::IconDemoEntry> mini =
		Sandbox::claudeCatalogue(payloads, IconStyle::Mini, 24);
	const Sandbox::IconDemoEntry* bust = nullptr;
	for (const Sandbox::IconDemoEntry& entry : mini) {
		if (entry.name.find("bust") != std::string::npos) {
			bust = &entry;
			break;
		}
	}
	REQUIRE(bust != nullptr);
	REQUIRE(!bust->spec.layers.empty());
	const IconSdfView field = bust->spec.layers.back().field;
	REQUIRE(field.isValid());
	// Content coordinates of the head (0.5, 0.36) and of a shoulder corner (0.25, 0.88),
	// mapped through the payload's padding block into texels.
	const IconSdfMetrics& metrics = field.metrics;
	const auto texelOf = [&](glm::fvec2 content) {
		const glm::fvec2 uv = metrics.contentToUv(content);
		return glm::fvec2(uv.x * float(field.width), uv.y * float(field.height));
	};
	const float head = field.sampleSharp(texelOf(glm::fvec2(0.5f, 0.36f)));
	const float shoulder = field.sampleSharp(texelOf(glm::fvec2(0.30f, 0.86f)));
	// Above the head and beside the shoulders: the two places a silhouette is not.
	const float above = field.sampleSharp(texelOf(glm::fvec2(0.5f, 0.10f)));
	const float beside = field.sampleSharp(texelOf(glm::fvec2(0.06f, 0.86f)));
	CAPTURE(head, shoulder, above, beside);
	REQUIRE(head > 0.5f);
	REQUIRE(shoulder > 0.5f);
	REQUIRE(above < 0.5f);
	REQUIRE(beside < 0.5f);
}

TEST_CASE("Icon payload: the MSDF payload keeps its channels and its smooth alpha",
		  "[procedural][icon]")

{
	const IconSdfImage image = makePayload(IconGlyph::Star5, 32, IconSdfFormat::MsdfaRgba8);
	REQUIRE(image.isValid());
	REQUIRE(image.format() == IconSdfFormat::MsdfaRgba8);
	const IconSdfView view = image.view();
	REQUIRE(view.isValid());
	const IconSdfSample centre = view.sample(glm::fvec2(16.0f, 16.0f));
	REQUIRE(centre.sharp > 0.5f);
	REQUIRE(centre.smooth > 0.5f);
	// A grey payload has no alpha channel of its own: both channels agree there.
	const IconSdfImage grey = makePayload(IconGlyph::Star5, 32);
	const IconSdfSample greyCentre = grey.view().sample(glm::fvec2(16.0f, 16.0f));
	REQUIRE(std::fabs(greyCentre.sharp - greyCentre.smooth) < 1.0e-6f);
}

TEST_CASE("Icon payload: a stored vector image carries the padding block", "[procedural][icon]")
{
	const IconSdfImage image = makePayload(IconGlyph::Bolt, 32, IconSdfFormat::MsdfaRgba8);
	const Lotte::VectorGraphic::StoredVectorImage stored = toStoredVectorImage(image);
	REQUIRE(stored.mipmaps.size() == 1);
	REQUIRE_FALSE(stored.mipmaps.front().data.empty());
	REQUIRE(stored.imageFormatName() == "PNG");
	REQUIRE(stored.type == Lotte::Text::SDFType::MSDFA);
	REQUIRE(stored.distType == Lotte::Text::DistanceType::Euclidean);
	REQUIRE(stored.processingSize == image.metrics.processingSize);
	REQUIRE(stored.actualSize == image.metrics.actualSize);
	REQUIRE(stored.padding == image.metrics.padding);

	// The icon-side reader returns the same block, which is what lets one quad policy serve
	// an icon and a glyph.
	const IconSdfMetrics metrics = iconSdfMetricsOf(stored);
	REQUIRE(metrics.processingSize == image.metrics.processingSize);
	REQUIRE(metrics.actualSize == image.metrics.actualSize);
	REQUIRE(metrics.padding == image.metrics.padding);
	REQUIRE(metrics.distanceRangeX == image.metrics.distanceRangeX);

	// And a glyph record reads the face-level fields.
	Lotte::Text::PreprocessedFontFace face;
	face.bitmapSize = 8;
	face.bitmapLogicalSize = 16;
	face.bitmapPadding = 2;
	face.distanceRangeX = 2.0f;
	face.distanceRangeY = 2.0f;
	const Lotte::Text::StoredCharacter character;
	const IconSdfMetrics glyphMetrics = iconSdfMetricsOf(character, face);
	REQUIRE(glyphMetrics.processingSize == 16);
	REQUIRE(glyphMetrics.actualSize == 8);
	REQUIRE(glyphMetrics.padding == 2);
	REQUIRE(std::fabs(glyphMetrics.paddingInTexels() - 1.0f) < 1.0e-6f);
}

TEST_CASE("Icon glyphs: every name round-trips and every glyph has geometry",
		  "[procedural][icon]")
{
	for (std::size_t index = 0; index < IconGlyphCount; ++index) {
		const auto glyph = static_cast<IconGlyph>(index);
		IconGlyph parsed = IconGlyph::Count;
		REQUIRE(parseIconGlyph(iconGlyphName(glyph), parsed));
		REQUIRE(parsed == glyph);
	}
	IconGlyph unused = IconGlyph::Count;
	REQUIRE_FALSE(parseIconGlyph("not_a_glyph", unused));
	REQUIRE_FALSE(parseIconGlyph("", unused));

	REQUIRE(iconGlyphShape(IconGlyph::None).empty());
	for (std::size_t index = 1; index < IconGlyphCount; ++index) {
		const auto glyph = static_cast<IconGlyph>(index);
		CAPTURE(iconGlyphName(glyph));
		const IconShape shape = iconGlyphShape(glyph);
		REQUIRE_FALSE(shape.empty());
		for (const IconContour& contour : shape) REQUIRE(contour.size() >= 3);
		// The analytic form of the same geometry: some of it is inside, and a corner is not.
		// A hole in the middle (a ring, the flower's centre, the cog's hub) is *correct*
		// geometry, so the check has to look for an inside point instead of assuming one.
		const SdfFunction sdf = shapeSdf(shape);
		bool anyInside = false;
		for (int row = 0; row < 32 && !anyInside; ++row) {
			for (int column = 0; column < 32 && !anyInside; ++column) {
				const glm::fvec2 point((float(column) + 0.5f) / 32.0f,
									   (float(row) + 0.5f) / 32.0f);
				if (sdf(point) <= 0.0f) anyInside = true;
			}
		}
		REQUIRE(anyInside);
		REQUIRE(sdf(glm::fvec2(-0.4f, -0.4f)) > 0.0f);
	}
	// Scale is applied about the box centre.
	const IconShape scaled = iconGlyphShape(IconGlyph::Diamond, 0.5f);
	REQUIRE_FALSE(scaled.empty());
	for (const glm::fvec2& point : scaled.front()) {
		REQUIRE(point.x > 0.2f);
		REQUIRE(point.x < 0.8f);
	}
}

TEST_CASE("Icon palettes: names round-trip and the themes differ", "[procedural][icon]")
{
	for (std::size_t index = 0; index < IconPaletteCount; ++index) {
		const auto name = static_cast<IconPaletteName>(index);
		IconPaletteName parsed = IconPaletteName::Count;
		REQUIRE(parseIconPaletteName(iconPaletteName(name), parsed));
		REQUIRE(parsed == name);
	}
	IconPaletteName unused = IconPaletteName::Count;
	REQUIRE_FALSE(parseIconPaletteName("nope", unused));

	const IconPalette crimson = iconPalette(IconPaletteName::Crimson);
	const IconPalette cobalt = iconPalette(IconPaletteName::Cobalt);
	REQUIRE(crimson.glow.r > crimson.glow.b);
	REQUIRE(cobalt.glow.b > cobalt.glow.r);
	REQUIRE(dimIconPalette(cobalt, 0.5f).plateHi.b < cobalt.plateHi.b);
}


TEST_CASE("Icon renderer: a flat icon covers its plate and is deterministic",
		  "[procedural][icon]")
{
	const IconSdfImage plate = makePayload(IconGlyph::Circle, 32);
	const IconSdfImage glyph = makePayload(IconGlyph::Cross, 32);
	IconRenderSettings settings = iconRenderSettings(IconStyle::Flat);
	settings.size = 64;
	settings.platePattern = IconPattern::Contours | IconPattern::Diagonals;

	IconSpec spec;
	spec.palette = iconPalette(IconPaletteName::Crimson);
	spec.layers.push_back(makeLayer(plate.view(), IconLayerRole::Plate, spec.palette, settings));
	spec.layers.push_back(
		makeLayer(glyph.view(), IconLayerRole::Glyph, spec.palette, settings, 0.66f));

	const Lotte::Gfx::Rgba8Image first = renderIcon(spec, settings);
	REQUIRE(first.getDimensions().width == 64);
	REQUIRE(first.getDimensions().height == 64);
	const double covered = coveredFraction(first);
	REQUIRE(covered > 0.3);
	REQUIRE(covered < 1.0);
	// The plated icon is opaque at the centre and clear in the corner.
	const std::size_t centre = std::size_t(32) * 64 + 32;
	REQUIRE(first.getPixels()[centre].a > 200);
	REQUIRE(first.getPixels()[0].a < 32);

	const Lotte::Gfx::Rgba8Image second = renderIcon(spec, settings);
	REQUIRE(std::equal(first.getPixels().begin(), first.getPixels().end(),
					   second.getPixels().begin(), [](const auto& a, const auto& b) {
						   return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
					   }));

	// A different palette is a different picture - and for these two the hue flips.
	spec.palette = iconPalette(IconPaletteName::Cobalt);
	for (IconLayerSpec& layer : spec.layers)
		layer.style = iconLayerStyle(layer.role, spec.palette, settings);
	const Lotte::Gfx::Rgba8Image recoloured = renderIcon(spec, settings);
	const glm::dvec3 warm = meanChannels(first);
	const glm::dvec3 cool = meanChannels(recoloured);
	CAPTURE(warm.x, warm.z, cool.x, cool.z);
	REQUIRE(warm.x > warm.z);
	REQUIRE(cool.z > cool.x);
}

TEST_CASE("Icon renderer: every style renders something and keeps a clear margin",
		  "[procedural][icon]")
{
	const IconSdfImage plate = makePayload(IconGlyph::Octagon, 32);
	const IconSdfImage glyph = makePayload(IconGlyph::Star5, 32);
	for (const IconStyle style : { IconStyle::Flat, IconStyle::Mini, IconStyle::Compact,
								   IconStyle::Glyph, IconStyle::Cube }) {
		CAPTURE(static_cast<int>(style));
		IconRenderSettings settings = iconRenderSettings(style);
		settings.size = style == IconStyle::Cube ? 48 : 64;
		settings.faceResolution = 64;
		settings.supersample = 2;
		IconSpec spec;
		spec.palette = iconPalette(IconPaletteName::Verdant);
		if (style != IconStyle::Glyph)
			spec.layers.push_back(
				makeLayer(plate.view(), IconLayerRole::Plate, spec.palette, settings));
		spec.layers.push_back(
			makeLayer(glyph.view(), IconLayerRole::Glyph, spec.palette, settings, 0.7f));
		const Lotte::Gfx::Rgba8Image image = renderIcon(spec, settings);
		REQUIRE(image.getDimensions().width == settings.size);
		REQUIRE(coveredFraction(image) > 0.1);
		// Nothing is painted into the outermost corner: every style keeps a margin.
		REQUIRE(image.getPixels()[0].a < 32);
	}
}

TEST_CASE("Icon renderer: a Cut layer removes geometry instead of adding it",
		  "[procedural][icon]")
{
	const IconSdfImage glyph = makePayload(IconGlyph::Cross, 32);

	// No plate: then the coverage really is the glyph, and a carved hole lowers it.
	IconRenderSettings settings = iconRenderSettings(IconStyle::Glyph);
	settings.size = 64;
	settings.dropShadow = false;
	IconSpec spec;
	spec.palette = iconPalette(IconPaletteName::Slate);
	spec.layers.push_back(
		makeLayer(glyph.view(), IconLayerRole::Glyph, spec.palette, settings, 0.9f));
	const Lotte::Gfx::Rgba8Image solid = renderIcon(spec, settings);
	const double whole = coveredFraction(solid);
	REQUIRE(whole > 0.1);
	const std::size_t centre = std::size_t(32) * 64 + 32;
	REQUIRE(solid.getPixels()[centre].a > 200);

	// A cut through the middle of the glyph: the centre stops being a painted pixel and
	// becomes a hole that only the glow reaches. (A cut narrower than the glyph's own
	// outline is filled by that outline, which is why this one is half the size.)
	spec.layers.push_back(
		makeLayer(glyph.view(), IconLayerRole::Cut, spec.palette, settings, 0.5f));
	const Lotte::Gfx::Rgba8Image carvedImage = renderIcon(spec, settings);
	const int solidAlpha = int(solid.getPixels()[centre].a);
	const int carvedAlpha = int(carvedImage.getPixels()[centre].a);
	CAPTURE(solidAlpha, carvedAlpha);
	REQUIRE(carvedAlpha < 120);
	REQUIRE(coveredFraction(carvedImage) <= whole);
}

TEST_CASE("Icon renderer: an MSDFA payload renders like the grey one", "[procedural][icon]")
{
	const IconSdfImage plate = makePayload(IconGlyph::Ring, 32);
	const IconSdfImage greyGlyph = makePayload(IconGlyph::Bolt, 32, IconSdfFormat::Grey8);
	const IconSdfImage msdfGlyph = makePayload(IconGlyph::Bolt, 32, IconSdfFormat::MsdfaRgba8);

	IconRenderSettings settings = iconRenderSettings(IconStyle::Mini);
	settings.size = 48;
	const auto render = [&](const IconSdfImage& glyph) {
		IconSpec spec;
		spec.palette = iconPalette(IconPaletteName::Gold);
		spec.layers.push_back(
			makeLayer(plate.view(), IconLayerRole::Plate, spec.palette, settings));
		spec.layers.push_back(
			makeLayer(glyph.view(), IconLayerRole::Glyph, spec.palette, settings, 0.66f));
		return renderIcon(spec, settings);
	};
	const Lotte::Gfx::Rgba8Image grey = render(greyGlyph);
	const Lotte::Gfx::Rgba8Image msdf = render(msdfGlyph);
	REQUIRE(coveredFraction(grey) > 0.1);
	REQUIRE(coveredFraction(msdf) > 0.1);
	// Same shape, so the silhouettes agree to within a few percent.
	REQUIRE(std::fabs(coveredFraction(grey) - coveredFraction(msdf)) < 0.05);
}


TEST_CASE("Icon atlas: every named icon has a rectangle inside the sheet", "[procedural][icon]")
{
	IconRenderSettings settings = iconRenderSettings(IconStyle::Flat);
	settings.size = 48;
	const IconPalette palette = iconPalette(IconPaletteName::Amethyst);
	const IconSdfImage plate = makePayload(IconGlyph::Circle, 32);
	const std::vector<std::pair<std::string, IconGlyph>> glyphs = {
		{ "attack", IconGlyph::Bolt },  { "defend", IconGlyph::Diamond },
		{ "heal", IconGlyph::Cross },   { "magic", IconGlyph::Star5 },
		{ "flee", IconGlyph::Chevrons }
	};

	std::vector<IconAtlasEntry> entries;
	std::vector<IconSdfImage> payloads;
	payloads.reserve(glyphs.size());
	for (const auto& [name, glyph] : glyphs) payloads.push_back(makePayload(glyph, 32));
	for (std::size_t index = 0; index < glyphs.size(); ++index) {
		IconSpec spec;
		spec.palette = palette;
		spec.layers.push_back(makeLayer(plate.view(), IconLayerRole::Plate, palette, settings));
		spec.layers.push_back(
			makeLayer(payloads[index].view(), IconLayerRole::Glyph, palette, settings, 0.66f));
		entries.push_back(IconAtlasEntry{ glyphs[index].first, spec });
	}

	IconAtlasSettings atlasSettings;
	atlasSettings.size = 48;
	atlasSettings.atlasWidth = 128;
	atlasSettings.gap = 2;
	atlasSettings.render = settings;
	const IconAtlas atlas = buildIconAtlas(entries, atlasSettings);
	REQUIRE(atlas.image.getDimensions().width == 128);
	REQUIRE(atlas.image.getDimensions().height > 0);
	REQUIRE(atlas.parts.size() == entries.size());
	for (const IconAtlasEntry& entry : entries) {
		const IconAtlasRect* rectangle = atlas.find(entry.name);
		REQUIRE(rectangle != nullptr);
		REQUIRE(rectangle->width == 48);
		REQUIRE(rectangle->height == 48);
		REQUIRE(rectangle->x + rectangle->width <= atlas.image.getDimensions().width);
		REQUIRE(rectangle->y + rectangle->height <= atlas.image.getDimensions().height);
		// The part is not an empty square: the icon landed in it.
		std::size_t covered = 0;
		for (std::uint32_t y = rectangle->y; y < rectangle->y + rectangle->height; ++y) {
			for (std::uint32_t x = rectangle->x; x < rectangle->x + rectangle->width; ++x) {
				const Euph::Media::Image::PixelRGBA_U8& pixel =
					atlas.image
						.getPixels()[std::size_t(y) * atlas.image.getDimensions().width + x];
				if (pixel.a > 8) ++covered;
			}
		}
		REQUIRE(covered > std::size_t(48 * 48 / 10));
	}
	REQUIRE(atlas.find("no_such_icon") == nullptr);
	REQUIRE_FALSE(buildIconAtlas({}, atlasSettings).image.getDimensions().width != 0);
}

TEST_CASE("Icon payload: a WODI round trip decodes back into the same payload",
		  "[procedural][icon][wodi]")
{
	const IconSdfImage source = makePayload(IconGlyph::Gear, 32, IconSdfFormat::MsdfaRgba8);
	const Lotte::VectorGraphic::StoredVectorImage stored = toStoredVectorImage(source);

	// Write the container through the shared reader/writer, the way a caller saves an asset.
	Euph::Io::MemoryDevice device(Elv::Io::Mode::READ_WRITE);
	Lotte::VectorGraphic::writeStoredVectorImage(device, stored);
	REQUIRE(device.size() > 0);
	REQUIRE(device.seek(0, Elv::Io::SeekOrigin::SET) == 0);
	const Lotte::VectorGraphic::StoredVectorImage loaded =
		Lotte::VectorGraphic::readStoredVectorImage(device);
	REQUIRE(loaded.mipmaps.size() == 1);

	// And back into a payload: same size, same layout, same padding block.
	const IconSdfImage decoded = iconSdfFromStoredVectorImage(loaded);
	REQUIRE(decoded.isValid());
	REQUIRE(decoded.format() == IconSdfFormat::MsdfaRgba8);
	REQUIRE(decoded.width() == source.width());
	REQUIRE(decoded.height() == source.height());
	REQUIRE(decoded.metrics.processingSize == source.metrics.processingSize);
	REQUIRE(decoded.metrics.padding == source.metrics.padding);
	REQUIRE(decoded.metrics.distanceRangeX == source.metrics.distanceRangeX);

	// PNG is lossless, so every filtered sample has to agree with the original.
	const IconSdfView before = source.view();
	const IconSdfView after = decoded.view();
	for (const glm::fvec2 probe : { glm::fvec2(16.0f, 16.0f), glm::fvec2(9.0f, 21.0f),
									glm::fvec2(23.5f, 12.5f), glm::fvec2(4.0f, 28.0f) }) {
		const IconSdfSample expected = before.sample(probe);
		const IconSdfSample actual = after.sample(probe);
		REQUIRE(std::fabs(expected.sharp - actual.sharp) < 1.0e-6f);
		REQUIRE(std::fabs(expected.smooth - actual.smooth) < 1.0e-6f);
	}

	// A single-channel payload survives the same trip through the grey layout.
	const IconSdfImage greySource = makePayload(IconGlyph::Diamond, 32);
	const IconSdfImage greyDecoded =
		iconSdfFromStoredVectorImage(toStoredVectorImage(greySource));
	REQUIRE(greyDecoded.format() == IconSdfFormat::Grey8);
	REQUIRE(std::fabs(greyDecoded.view().sample(glm::fvec2(16.0f, 16.0f)).sharp -
					  greySource.view().sample(glm::fvec2(16.0f, 16.0f)).sharp) < 1.0e-6f);

	// Asking for a level that does not exist is an error, not an empty payload.
	REQUIRE_THROWS_AS(iconSdfFromStoredVectorImage(loaded, 1), std::runtime_error);
}

TEST_CASE("Icon payload: a stored glyph becomes an icon payload", "[procedural][icon][wodi]")
{
	// Encode the field the way FontPacker does: a PNG payload inside a glyph record.
	const IconSdfImage field = makePayload(IconGlyph::Star5, 32);
	const Euph::Media::Image::DecodeTarget target =
		Euph::Media::Image::fromImageToDecodeTarget(field.grey);
	Euph::Io::MemoryDevice device(Elv::Io::Mode::READ_WRITE);
	Euph::Media::Image::PNG::encode(device, target, 0.0f);
	REQUIRE(device.size() > 0);
	REQUIRE(device.seek(0, Elv::Io::SeekOrigin::SET) == 0);
	std::vector<std::byte> bytes(device.size());
	REQUIRE(device.read(bytes.data(), 1, bytes.size()) == bytes.size());

	Lotte::Text::PreprocessedFontFace face;
	face.familyName = "test";
	face.type = Lotte::Text::SDFType::SDF;
	face.bitmapSize = 32;
	face.bitmapLogicalSize = 64;
	face.bitmapPadding = 4;
	face.distanceRangeX = 32.0f;
	face.distanceRangeY = 32.0f;
	face.setImageFormat("PNG");
	Lotte::Text::StoredCharacter character;
	character.valid = true;
	character.sdf = std::move(bytes);

	const IconSdfImage decoded = iconSdfFromStoredCharacter(character, face);
	REQUIRE(decoded.isValid());
	REQUIRE(decoded.format() == IconSdfFormat::Grey8);
	REQUIRE(decoded.metrics.processingSize == 64);
	REQUIRE(decoded.metrics.padding == 4);
	// The star's centre is inside the glyph, its corner is not.
	REQUIRE(decoded.view().sampleSharp(glm::fvec2(16.0f, 16.0f)) > 0.5f);
	REQUIRE(decoded.view().sampleSharp(glm::fvec2(1.0f, 1.0f)) < 0.5f);

	// A glyph with no payload is not an error, it is simply not an icon.
	const Lotte::Text::StoredCharacter empty;
	REQUIRE_FALSE(iconSdfFromStoredCharacter(empty, face).isValid());
}



TEST_CASE("Icon payload: a placed payload is an analytic distance field",
		  "[procedural][icon][wodi]")
{
	const IconSdfImage field = makePayload(IconGlyph::Cross, 32);
	const glm::fvec2 origin(10.0f, 6.0f);

	const glm::fvec2 extent(32.0f, 32.0f);
	const SdfFunction shape = iconSdfFunction(field.view(), origin, extent);
	// Inside at the payload's centre, outside at a corner of the placed rectangle.
	REQUIRE(shape(origin + extent * 0.5f) < 0.0f);
	REQUIRE(shape(glm::fvec2(0.0f, 0.0f)) > 0.0f);

	// The field is what `SurfaceCanvas` paints, which is the path the GUI emblems take: a
	// gold inlay of a decoded payload shades to a covered image.
	Lotte::Procedural::SurfaceCanvas canvas(48, 48);
	canvas.paint(iconSdfFunction(field.view(), glm::fvec2(8.0f, 8.0f), glm::fvec2(32.0f)),
				 Lotte::Procedural::flatMaterial(glm::fvec3(0.8f, 0.6f, 0.2f)));
	const Lotte::Gfx::Rgba8Image image = canvas.shade();
	REQUIRE(coveredFraction(image) > 0.05);
	REQUIRE(image.getPixels()[std::size_t(24) * 48 + 24].a > 200);
}

TEST_CASE("Gui atlas: an emblem from a stored vector image lands in its element",
		  "[procedural][icon][wodi][gui]")
{
	// A vector asset: rasterise, store as `WODI`, load it back through the shared reader.
	const IconSdfImage asset = makePayload(IconGlyph::Bolt, 32);
	const Lotte::VectorGraphic::StoredVectorImage stored = toStoredVectorImage(asset);
	Euph::Io::MemoryDevice device(Elv::Io::Mode::READ_WRITE);
	Lotte::VectorGraphic::writeStoredVectorImage(device, stored);
	REQUIRE(device.seek(0, Elv::Io::SeekOrigin::SET) == 0);
	const IconSdfImage emblem = iconSdfFromStoredVectorImage(
		Lotte::VectorGraphic::readStoredVectorImage(device));
	REQUIRE(emblem.isValid());

	GuiAtlasSettings baseline;
	baseline.seed = 4242;
	baseline.buttonWidth = 64;
	baseline.buttonHeight = 48;
	const GuiAtlas plain = buildGuiAtlas(baseline);

	GuiAtlasSettings decorated = baseline;
	GuiAtlasEmblem decal;
	decal.part = GuiAtlasPart::ButtonIdle;
	decal.field = emblem.view();
	decal.scale = 0.6f;
	decorated.emblems.push_back(decal);
	const GuiAtlas emblazoned = buildGuiAtlas(decorated);

	REQUIRE(emblazoned.image.getDimensions().width == plain.image.getDimensions().width);
	REQUIRE(emblazoned.image.getDimensions().height == plain.image.getDimensions().height);

	// The emblem changes the element it names and nothing else: the panel keeps its bytes.
	const auto rectsEqual = [&](const GuiAtlasRect& left, const GuiAtlasRect& right) {
		for (std::uint32_t y = 0; y < left.height; ++y) {
			for (std::uint32_t x = 0; x < left.width; ++x) {
				const auto& a = plain.image.getPixels()[
					std::size_t(left.y + y) * plain.image.getDimensions().width + left.x + x];
				const auto& b = emblazoned.image.getPixels()[
					std::size_t(right.y + y) * emblazoned.image.getDimensions().width + right.x + x];
				if (a.r != b.r || a.g != b.g || a.b != b.b || a.a != b.a) return false;
			}
		}
		return true;
	};
	const GuiAtlasRect* plainButton = plain.find(GuiAtlasPart::ButtonIdle);
	const GuiAtlasRect* emblemButton = emblazoned.find(GuiAtlasPart::ButtonIdle);
	REQUIRE(plainButton != nullptr);
	REQUIRE(emblemButton != nullptr);
	REQUIRE(plainButton->width == emblemButton->width);
	REQUIRE_FALSE(rectsEqual(*plainButton, *emblemButton));

	const GuiAtlasRect* plainPanel = plain.find(GuiAtlasPart::Panel);
	const GuiAtlasRect* emblemPanel = emblazoned.find(GuiAtlasPart::Panel);
	REQUIRE(plainPanel != nullptr);
	REQUIRE(emblemPanel != nullptr);
	REQUIRE(plainPanel->width == emblemPanel->width);
	REQUIRE(rectsEqual(*plainPanel, *emblemPanel));
}


TEST_CASE("Icon catalogue: both reference sets render every icon and compose into sheets",
		  "[procedural][icon][catalogue]")
{
	// The Sandbox's `--icons` catalogue, rendered small: this is the automated half of that
	// smoke test, so a broken glyph, style or palette fails here instead of producing a blank
	// sheet somebody has to notice by eye.
	Sandbox::IconPayloads payloads(48, IconSdfFormat::MsdfaRgba8, 1);

	const std::vector<Sandbox::IconDemoEntry> cubes =
		Sandbox::claudeCatalogue(payloads, IconStyle::Cube, 64);
	const std::vector<Sandbox::IconDemoEntry> flat =
		Sandbox::claudeCatalogue(payloads, IconStyle::Flat, 64);
	const std::vector<Sandbox::IconDemoEntry> mini =
		Sandbox::claudeCatalogue(payloads, IconStyle::Mini, 24);
	const std::vector<Sandbox::IconDemoEntry> grok = Sandbox::grokCatalogue(payloads);

	// claude's sheets were 20, 20 and 120 icons; grok's demo wrote seven.
	REQUIRE(cubes.size() == 20);
	REQUIRE(flat.size() == 20);
	REQUIRE(mini.size() == 120);
	REQUIRE(grok.size() == 7);

	// Every name is distinct, which is what the sheets and the report are keyed by.
	std::vector<std::string> names;
	for (const auto* set : { &cubes, &flat, &mini, &grok })
		for (const Sandbox::IconDemoEntry& entry : *set) names.push_back(entry.name);
	std::sort(names.begin(), names.end());
	REQUIRE(std::adjacent_find(names.begin(), names.end()) == names.end());

	// Every icon of every set draws something, at the size it asked for.
	for (const auto* set : { &cubes, &flat, &mini, &grok }) {
		for (const Sandbox::IconDemoEntry& entry : *set) {
			CAPTURE(entry.name, entry.reference);
			const Lotte::Gfx::Rgba8Image icon = Sandbox::renderEntry(entry);
			REQUIRE(icon.getDimensions().width == entry.settings.size);
			REQUIRE(icon.getDimensions().height == entry.settings.size);
			REQUIRE(coveredFraction(icon) > 0.1);
		}
	}

	// claude's special kinds really used the payload API: the striped wedge carries a `Cut`
	// layer and the bust is an analytic rasterisation rather than a stock glyph. (A sheet may
	// name the same kind twice - claude's star did - so the entries are found by kind.)
	const auto findLike = [](const std::vector<Sandbox::IconDemoEntry>& set,
							 std::string_view fragment) {
		for (const Sandbox::IconDemoEntry& entry : set) {
			if (entry.name.find(fragment) != std::string::npos) return &entry;
		}
		return static_cast<const Sandbox::IconDemoEntry*>(nullptr);
	};
	const Sandbox::IconDemoEntry* stripes = findLike(flat, "wedge_stripes");
	REQUIRE(stripes != nullptr);
	// plate, glyph and the carved stripes.
	REQUIRE(stripes->spec.layers.size() == 3);
	REQUIRE(stripes->spec.layers.back().role == IconLayerRole::Cut);
	// claude's bust kind only appears on the mini sheet, which is where its demo used it.
	const Sandbox::IconDemoEntry* bust = findLike(mini, "bust");
	REQUIRE(bust != nullptr);
	REQUIRE_FALSE(bust->spec.layers.empty());

	// The sheets: a grid of the requested cell size, and the mini sheet's x3 enlargement.
	const Lotte::Gfx::Rgba8Image sheet = Sandbox::composeSheet(flat, 4, 64, glm::fvec4(0.0f));
	REQUIRE(sheet.getDimensions().width == 4 * 64);
	REQUIRE(sheet.getDimensions().height == 5 * 64);
	REQUIRE(coveredFraction(sheet) > 0.1);
	// Every cell carries its icon: a placement bug would leave one of them empty.
	for (std::uint32_t row = 0; row < 5; ++row) {
		for (std::uint32_t column = 0; column < 4; ++column) {
			std::size_t covered = 0;
			for (std::uint32_t y = 0; y < 64; ++y) {
				for (std::uint32_t x = 0; x < 64; ++x) {
					const std::size_t index =
						std::size_t(row * 64 + y) * sheet.getDimensions().width + column * 64 + x;
					if (sheet.getPixels()[index].a > 8) ++covered;
				}
			}
			CAPTURE(row, column);
			REQUIRE(covered > std::size_t(64 * 64 / 10));
		}
	}
	const Lotte::Gfx::Rgba8Image enlarged = Sandbox::upscaleNearest(
		Sandbox::composeSheet(mini, 20, 32, glm::fvec4(0.0f)), 3);
	REQUIRE(enlarged.getDimensions().width == 20 * 32 * 3);
	REQUIRE(enlarged.getDimensions().height == 6 * 32 * 3);
	REQUIRE(Sandbox::composeSheet({}, 4, 64, glm::fvec4(0.0f)).getDimensions().width == 0);
}


TEST_CASE("Icon palette: a generated widget atlas yields the interface's colours",
		  "[procedural][icon][theme]")
{
	const GuiAtlas atlas = buildGuiAtlas({});
	REQUIRE(atlas.image.getDimensions().width > 0);
	const IconPalette palette = iconPaletteFromGuiAtlas(atlas);

	// The theme's stone is blue: its light tone is blue-dominant, and so is its dark one.
	REQUIRE(palette.stoneLight.b > palette.stoneLight.r);
	REQUIRE(palette.stoneDark.b > palette.stoneDark.r);
	REQUIRE(palette.stoneLight.b > palette.stoneDark.b);
	// Its gems are rubies and its metal is gold, which is what the glyph and the halo read.
	REQUIRE(palette.glow.r > palette.glow.b);
	REQUIRE(palette.glyphHi.r > 0.85f);
	REQUIRE(palette.glyphHi.b < palette.glyphHi.r);
	REQUIRE(palette.glyphLo.r > palette.glyphLo.b);
	// Parchment is warm and lighter than the stone it sits on.
	REQUIRE(palette.detail.r > palette.detail.b);

	// Deterministic: the same atlas yields the same palette.
	const IconPalette again = iconPaletteFromGuiAtlas(atlas);
	REQUIRE(again.stoneLight == palette.stoneLight);
	REQUIRE(again.glow == palette.glow);

	// An empty atlas falls back to the neutral slate palette instead of a black one.
	const IconPalette neutral = iconPaletteFromGuiAtlas(GuiAtlas{});
	REQUIRE(neutral.stoneLight == iconPalette(IconPaletteName::Slate).stoneLight);

	// A warm face tint moves the stone's hue with it, because the palette is sampled.
	GuiAtlasSettings warm;
	warm.faceTint = glm::fvec3(1.0f, 0.55f, 0.25f);
	const IconPalette tinted = iconPaletteFromGuiAtlas(buildGuiAtlas(warm));
	CAPTURE(tinted.stoneLight.r, tinted.stoneLight.b);
	REQUIRE(tinted.stoneLight.r > tinted.stoneLight.b);
}

TEST_CASE("Icon catalogue: a theme dresses every entry and carves its bevel",
		  "[procedural][icon][theme]")
{
	Sandbox::IconPayloads payloads(48, IconSdfFormat::MsdfaRgba8, 1);
	const IconPalette palette = iconPaletteFromGuiAtlas(buildGuiAtlas({}));
	Sandbox::IconCatalogueTheme dressing;
	dressing.palette = &palette;
	dressing.bevelFraction = 2.0f / 64.0f; // a 2 px CSS border on a 64 px icon

	const std::vector<Sandbox::IconDemoEntry> plain =
		Sandbox::claudeCatalogue(payloads, IconStyle::Flat, 64);
	const std::vector<Sandbox::IconDemoEntry> themed =
		Sandbox::claudeCatalogue(payloads, IconStyle::Flat, 64, dressing);
	REQUIRE(plain.size() == themed.size());
	REQUIRE(plain.front().spec.palette.stoneLight ==
			iconPalette(IconPaletteName::Crimson).stoneLight);

	for (const Sandbox::IconDemoEntry& entry : themed) {
		CAPTURE(entry.name);
		// Every entry wears the theme, and its name says so.
		REQUIRE(entry.spec.palette.stoneLight == palette.stoneLight);
		REQUIRE(entry.spec.palette.glow == palette.glow);
		REQUIRE(entry.name.find("_theme") != std::string::npos);
		// The CSS border reaches the carved chamfer: 2 px on a 64 px canvas.
		REQUIRE(entry.settings.bevelWidth > 0.0f);
		for (const IconLayerSpec& layer : entry.spec.layers) {
			if (layer.role == IconLayerRole::Cut) continue;
			REQUIRE(std::fabs(layer.style.bevelWidth - 2.0f) < 1.0e-3f);
		}
	}

	// The theme actually changes the pixels, and the icons still draw.
	const Lotte::Gfx::Rgba8Image reference = Sandbox::renderEntry(plain.front());
	const Lotte::Gfx::Rgba8Image dressed = Sandbox::renderEntry(themed.front());
	REQUIRE(coveredFraction(dressed) > 0.1);
	REQUIRE_FALSE(std::equal(reference.getPixels().begin(), reference.getPixels().end(),
							 dressed.getPixels().begin(), [](const auto& a, const auto& b) {
								 return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
							 }));

	// grok's plate is the theme's stone and its halo the theme's ruby.
	const std::vector<Sandbox::IconDemoEntry> grok = Sandbox::grokCatalogue(payloads, dressing);
	REQUIRE(grok.size() == 7);
	const Sandbox::IconDemoEntry& plated = grok.front();
	REQUIRE(plated.spec.layers.size() == 2);
	REQUIRE(plated.spec.layers.front().role == IconLayerRole::Plate);
	REQUIRE(plated.spec.layers.front().style.hi == palette.stoneLight);
	REQUIRE(plated.spec.layers.back().style.glowColour == palette.glow);
	for (const Sandbox::IconDemoEntry& entry : grok)
		REQUIRE(coveredFraction(Sandbox::renderEntry(entry)) > 0.1);
}

TEST_CASE("Icon materials: every name round-trips and every recipe answers", "[procedural][icon]")
{
	REQUIRE(IconMaterialCount == 5);
	for (std::size_t index = 0; index < IconMaterialCount; ++index) {
		const IconMaterial material = static_cast<IconMaterial>(index);
		const char* name = iconMaterialName(material);
		CAPTURE(index, name);
		REQUIRE(name != nullptr);
		REQUIRE(std::string(name).size() > 2);
		IconMaterial parsed = IconMaterial::Count;
		REQUIRE(parseIconMaterialName(name, parsed));
		REQUIRE(parsed == material);
	}
	IconMaterial untouched = IconMaterial::Stone;
	REQUIRE_FALSE(parseIconMaterialName("marble", untouched));
	REQUIRE(untouched == IconMaterial::Stone);
	REQUIRE(std::string(iconMaterialName(IconMaterial::Count)).empty());

	// A role names the material it is made of, which is what the catalogue asks it for.
	REQUIRE(iconMaterialForRole(IconLayerRole::Plate) == IconMaterial::Stone);
	REQUIRE(iconMaterialForRole(IconLayerRole::Glyph) == IconMaterial::Gold);
	REQUIRE(iconMaterialForRole(IconLayerRole::Accent) == IconMaterial::Gold);
	REQUIRE(iconMaterialForRole(IconLayerRole::Detail) == IconMaterial::Parchment);

	const IconPalette palette = iconPaletteFromGuiAtlas(buildGuiAtlas({}));
	for (std::size_t index = 0; index < IconMaterialCount; ++index) {
		const IconMaterial material = static_cast<IconMaterial>(index);
		CAPTURE(iconMaterialName(material));
		const SurfaceMaterial surface = iconSurfaceMaterial(material, palette, 64, 5u);
		REQUIRE(static_cast<bool>(surface));

		float lowest = 1.0e9f;
		float highest = -1.0e9f;
		for (int step = 0; step < 24; ++step) {
			const MaterialSample sample =
				surface(glm::fvec2(6.0f + 2.2f * float(step), 9.0f + 1.7f * float(step)), -12.0f);
			REQUIRE(std::isfinite(sample.albedo.r));
			REQUIRE(std::isfinite(sample.albedo.g));
			REQUIRE(std::isfinite(sample.albedo.b));
			REQUIRE(std::isfinite(sample.micro));
			REQUIRE(sample.albedo.r >= 0.0f);
			REQUIRE(sample.albedo.g >= 0.0f);
			REQUIRE(sample.albedo.b >= 0.0f);
			REQUIRE(sample.albedo.r <= 1.0f);
			REQUIRE(sample.albedo.g <= 1.0f);
			REQUIRE(sample.albedo.b <= 1.0f);
			lowest = std::min(lowest, sample.micro);
			highest = std::max(highest, sample.micro);
		}
		// The stone, the steel and the gold emboss, i.e. their micro-height is not a constant;
		// that is the channel the renderer turns into the normal's grain.
		if (material == IconMaterial::Stone || material == IconMaterial::Steel ||
			material == IconMaterial::Gold) {
			REQUIRE(highest - lowest > 0.01f);
		}
	}

	// The same recipe in two palettes is two surfaces: the palette is a colour input, not a
	// filter over a fixed texture.
	const SurfaceMaterial blue = iconSurfaceMaterial(IconMaterial::Stone, palette, 64, 5u);
	const SurfaceMaterial amber = iconSurfaceMaterial(
		IconMaterial::Stone, iconPalette(IconPaletteName::Gold), 64, 5u);
	REQUIRE_FALSE(blue(glm::fvec2(20.0f, 20.0f), -10.0f).albedo ==
				  amber(glm::fvec2(20.0f, 20.0f), -10.0f).albedo);
	// ... and the same recipe with the same palette is deterministic.
	REQUIRE(blue(glm::fvec2(20.0f, 20.0f), -10.0f).albedo ==
			iconSurfaceMaterial(IconMaterial::Stone, palette, 64, 5u)(glm::fvec2(20.0f, 20.0f), -10.0f)
				.albedo);
}

TEST_CASE("Icon renderer: a material fill embosses the face and keeps the palette", "[procedural][icon]")
{
	// A solid plate, because the measurement below is about the face rather than a thin arm.
	IconSdfRasterSettings raster;
	raster.size = 48;
	raster.padding = 4;
	raster.supersample = 2;
	const IconSdfImage payload = rasteriseIconSdf(
		roundedBox(glm::fvec2(0.12f, 0.12f), glm::fvec2(0.88f, 0.88f), 0.10f), raster);
	const IconPalette palette = iconPaletteFromGuiAtlas(buildGuiAtlas({}));
	IconRenderSettings settings = iconRenderSettings(IconStyle::Flat);
	settings.size = 48;
	settings.margin = 0.10f;
	// The untextured recipe stays a gradient: the themed-but-flat set keeps its old look.
	const IconLayerStyle gradient = iconLayerStyle(IconLayerRole::Plate, palette, settings);
	REQUIRE(gradient.fill == IconFillMode::VerticalGradient);
	REQUIRE_FALSE(static_cast<bool>(gradient.material));

	IconLayerSpec embossedLayer =
		makeLayer(payload.view(), IconLayerRole::Plate, palette, settings);
	embossedLayer.style =
		iconTexturedLayerStyle(IconLayerRole::Plate, palette, settings, IconMaterial::Stone, 9u);
	REQUIRE(embossedLayer.style.fill == IconFillMode::Material);
	REQUIRE(static_cast<bool>(embossedLayer.style.material));
	// The shape recipe is the role's, not a fresh one: the chamfer and the rim survive.
	REQUIRE(embossedLayer.style.bevelWidth == gradient.bevelWidth);
	REQUIRE(embossedLayer.style.rimWidth == gradient.rimWidth);
	REQUIRE(embossedLayer.style.outlineWidth == gradient.outlineWidth);
	REQUIRE(embossedLayer.style.edge == gradient.edge);

	IconSpec flat;
	flat.layers.push_back(makeLayer(payload.view(), IconLayerRole::Plate, palette, settings));
	IconSpec stone;
	stone.layers.push_back(embossedLayer);
	// The plate ornament is structure, not surface: both sides of the comparison drop it, so
	// what is left is the fill alone.
	flat.layers.front().style.pattern = IconPattern::None;
	stone.layers.front().style.pattern = IconPattern::None;
	// The baseline is the same shape, the same chamfer and the same rim with a solid face.
	IconSpec solid = stone;
	solid.layers.front().style.fill = IconFillMode::Solid;
	solid.layers.front().style.hi = palette.plateHi;
	solid.layers.front().style.material = SurfaceMaterial();

	const Lotte::Gfx::Rgba8Image solidImage = renderIcon(solid, settings);
	const Lotte::Gfx::Rgba8Image stoneImage = renderIcon(stone, settings);
	REQUIRE(coveredFraction(stoneImage) > 0.2);
	REQUIRE_FALSE(imagesEqual(renderIcon(flat, settings), stoneImage));
	REQUIRE_FALSE(imagesEqual(solidImage, stoneImage));

	// The surface carries grain: neighbouring pixels step by more than a flat face ever does.
	const double solidStep = medianNeighbourStep(solidImage);
	const double stoneStep = medianNeighbourStep(stoneImage);
	CAPTURE(solidStep, stoneStep);
	REQUIRE(stoneStep > 2.0 * solidStep);
	REQUIRE(stoneStep > 1.0);

	// Deterministic, because the recipe is seeded.
	REQUIRE(imagesEqual(stoneImage, renderIcon(stone, settings)));

	// The palette reaches the surface as a tint, which is how a theme recolours a texture.
	IconSpec tinted = stone;
	tinted.layers.front().style.materialTint = glm::fvec3(1.0f, 0.25f, 0.25f);
	const Lotte::Gfx::Rgba8Image tintedImage = renderIcon(tinted, settings);
	REQUIRE(meanChannels(tintedImage).g < meanChannels(stoneImage).g - 0.02);
	REQUIRE(meanChannels(tintedImage).r > meanChannels(tintedImage).g);

	// The micro-height is a real input: flattening it changes the shading, so the grain of the
	// albedo alone is a different picture.
	IconSpec smooth = stone;
	smooth.layers.front().style.materialMicroScale = 0.0f;
	REQUIRE_FALSE(imagesEqual(renderIcon(smooth, settings), stoneImage));

	// A style that asks for a material fill but carries no material still paints its colour
	// instead of leaving the plate empty.
	IconSpec empty = stone;
	empty.layers.front().style.material = SurfaceMaterial();
	REQUIRE(coveredFraction(renderIcon(empty, settings)) > 0.2);
}

TEST_CASE("Icon catalogue: a textured theme cuts every entry from the library's materials",
		  "[procedural][icon][theme]")
{
	Sandbox::IconPayloads payloads(48, IconSdfFormat::MsdfaRgba8, 1);
	const IconPalette palette = iconPaletteFromGuiAtlas(buildGuiAtlas({}));

	Sandbox::IconCatalogueTheme flatTheme;
	flatTheme.palette = &palette;
	Sandbox::IconCatalogueTheme texturedTheme;
	texturedTheme.palette = &palette;
	texturedTheme.textured = true;

	const std::vector<Sandbox::IconDemoEntry> plain =
		Sandbox::claudeCatalogue(payloads, IconStyle::Flat, 48);
	const std::vector<Sandbox::IconDemoEntry> themed =
		Sandbox::claudeCatalogue(payloads, IconStyle::Flat, 48, flatTheme);
	const std::vector<Sandbox::IconDemoEntry> textured =
		Sandbox::claudeCatalogue(payloads, IconStyle::Flat, 48, texturedTheme);
	REQUIRE(textured.size() == themed.size());

	for (const Sandbox::IconDemoEntry& entry : textured) {
		CAPTURE(entry.name);
		// The palette is still the theme's: the texture is the *other* half of the dressing.
		REQUIRE(entry.spec.palette.stoneLight == palette.stoneLight);
		REQUIRE(entry.name.find("_theme") != std::string::npos);
		for (const IconLayerSpec& layer : entry.spec.layers) {
			if (layer.role == IconLayerRole::Cut) {
				// A cut layer is geometry; there is no surface to texture.
				REQUIRE(layer.style.fill != IconFillMode::Material);
				continue;
			}
			REQUIRE(layer.style.fill == IconFillMode::Material);
			REQUIRE(static_cast<bool>(layer.style.material));
			REQUIRE(layer.style.materialTint == glm::fvec3(1.0f));
			REQUIRE(layer.style.materialMicroScale > 0.0f);
		}
		REQUIRE(coveredFraction(Sandbox::renderEntry(entry)) > 0.1);
	}
	for (const Sandbox::IconDemoEntry& entry : themed) {
		for (const IconLayerSpec& layer : entry.spec.layers)
			REQUIRE(layer.style.fill != IconFillMode::Material);
	}

	// Texturing changes the pixels, and it is a surface rather than a recolour of the same
	// gradient: the detail below the ornament is grain rather than a slow ramp.
	const Lotte::Gfx::Rgba8Image plainImage = Sandbox::renderEntry(plain.front());
	const Lotte::Gfx::Rgba8Image themedImage = Sandbox::renderEntry(themed.front());
	const Lotte::Gfx::Rgba8Image texturedImage = Sandbox::renderEntry(textured.front());
	REQUIRE_FALSE(imagesEqual(themedImage, texturedImage));
	REQUIRE_FALSE(imagesEqual(plainImage, texturedImage));

	// Two entries are two pieces of stone, because their seeds differ.
	REQUIRE_FALSE(imagesEqual(Sandbox::renderEntry(textured[0]),
							  Sandbox::renderEntry(textured[1])));

	// grok's plates are steel and its symbols gems, and every entry still draws.
	const std::vector<Sandbox::IconDemoEntry> grok = Sandbox::grokCatalogue(payloads, texturedTheme);
	REQUIRE(grok.size() == 7);
	REQUIRE(grok.front().spec.layers.front().role == IconLayerRole::Plate);
	REQUIRE(grok.front().spec.layers.front().style.fill == IconFillMode::Material);
	REQUIRE(grok.front().spec.layers.back().style.fill == IconFillMode::Material);
	REQUIRE(grok.front().spec.layers.back().style.glowColour == palette.glow);
	for (const Sandbox::IconDemoEntry& entry : grok)
		REQUIRE(coveredFraction(Sandbox::renderEntry(entry)) > 0.1);

	// A texture with no palette at all is the fourth combination: the library's own colours.
	Sandbox::IconCatalogueTheme bare;
	bare.textured = true;
	const std::vector<Sandbox::IconDemoEntry> bareEntries =
		Sandbox::claudeCatalogue(payloads, IconStyle::Flat, 48, bare);
	REQUIRE(bareEntries.size() == plain.size());
	REQUIRE(bareEntries.front().spec.palette.stoneLight ==
			iconPalette(IconPaletteName::Crimson).stoneLight);
	REQUIRE(coveredFraction(Sandbox::renderEntry(bareEntries.front())) > 0.1);
}

TEST_CASE("An icon-set JSON manifest round-trips and builds renderable entries",
	  "[procedural][icon][json]")
{
	using namespace Lotte::Procedural;
	const std::string source = R"json({
	  "format": "lotte.icon-set",
	  "version": 1,
	  "name": "demo",
	  "icons": [
	    { "name": "bolt", "reference": "custom", "style": "glyph", "size": 64,
	      "palette": "cobalt",
	      "layers": [
	        { "glyph": "octagon", "role": "plate", "fill": "solid" },
	        { "glyph": "bolt", "role": "glyph", "fill": "emissiveCore", "scale": 0.8 }
	      ] }
	  ]
	})json";
	const Sandbox::IconSetParseResult parsed = Sandbox::parseIconSetJson(source);
	REQUIRE(parsed.ok);
	REQUIRE(parsed.problems.empty());
	REQUIRE(parsed.manifest.name == "demo");
	REQUIRE(parsed.manifest.icons.size() == 1);
	const Sandbox::IconSetIcon& icon = parsed.manifest.icons.front();
	CHECK(icon.style == IconStyle::Glyph);
	CHECK(icon.size == 64u);
	CHECK(icon.palette == IconPaletteName::Cobalt);
	REQUIRE(icon.layers.size() == 2u);
	CHECK(std::abs(icon.layers[1].scale - 0.8f) < 1e-5f);

	const std::string serialised = Sandbox::iconSetJson(parsed.manifest);
	const Sandbox::IconSetParseResult again = Sandbox::parseIconSetJson(serialised);
	REQUIRE(again.ok);
	REQUIRE(again.manifest.icons.size() == 1u);
	CHECK(again.manifest.icons.front().name == "bolt");
	CHECK(again.manifest.icons.front().layers.size() == 2u);

	Sandbox::IconPayloads payloads(64);
	const std::vector<Sandbox::IconDemoEntry> entries =
		Sandbox::buildIconSetEntries(parsed.manifest, payloads);
	REQUIRE(entries.size() == 1u);
	REQUIRE(entries.front().spec.layers.size() == 2u);
	CHECK(entries.front().spec.layers.front().role == IconLayerRole::Plate);
	CHECK(entries.front().spec.layers.back().style.fill == IconFillMode::EmissiveCore);
	CHECK(coveredFraction(Sandbox::renderEntry(entries.front())) > 0.05);

	const Sandbox::IconSetParseResult bad = Sandbox::parseIconSetJson("{}");
	CHECK_FALSE(bad.ok);
	CHECK_FALSE(bad.problems.empty());
}
