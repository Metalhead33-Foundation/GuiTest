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
#include <Lotte/Procedural/LteIconGlyphs.hpp>
#include <Lotte/Procedural/LteIconRenderer.hpp>
#include <Lotte/Procedural/LteIconSdf.hpp>
#include <Lotte/Procedural/LteSdf.hpp>
#include <Lotte/Procedural/LteShelfPack.hpp>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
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

