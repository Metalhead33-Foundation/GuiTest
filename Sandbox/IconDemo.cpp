/**
 * @file IconDemo.cpp
 * @brief The `--icons` smoke test: claude's and grok's icon sheets, rebuilt and written out.
 *
 * The catalogue is the reference demos' own content, translated to the Lotte vocabulary:
 * claude's `IconSpec` stack (plate / accent / glyph / overlay / detail / cut) and its four
 * looks, grok's `SDFLayer` parameter set (base colour, glow, bevel, metalness, emission, UV
 * scale). Nothing here is new rendering: it composes `renderIcon`, `rasteriseIconShape`,
 * `rasteriseIconSdf` and `iconGlyphShape` into the sheets the two references shipped, which is
 * what makes it a smoke test rather than a second renderer.
 */
#include "IconDemo.hpp"
#include "ThemeDemo.hpp"
#include <Euphemy/Io/EuphFile.hpp>
#include <Euphemy/Media/Image/EuphPNG.hpp>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <utility>

namespace Sandbox {

namespace {

using namespace Lotte::Procedural;

/// @brief The four themes claude's catalogue cycles: red, blue, neutral, green.
IconPaletteName claudePalette(int theme)
{
	switch (theme & 3) {
	case 0: return IconPaletteName::Crimson;
	case 1: return IconPaletteName::Cobalt;
	case 2: return IconPaletteName::Slate;
	default: return IconPaletteName::Verdant;
	}
}

/// @brief The plate claude paired with each theme: square, octagon, circle, diamond.
const IconSdfImage& claudePlate(IconPayloads& payloads, int theme)
{
	switch (theme & 3) {
	case 0:
		return payloads.analytic("plate_square",
								 roundedBox(glm::fvec2(0.05f), glm::fvec2(0.95f), 0.06f));
	case 1: return payloads.glyph(IconGlyph::Octagon);
	case 2: return payloads.glyph(IconGlyph::Circle);
	default: return payloads.glyph(IconGlyph::Diamond);
	}
}

/// @brief The ornament claude's demo gave each theme.
IconPattern claudePattern(int theme)
{
	switch (theme & 3) {
	case 0: return IconPattern::Contours | IconPattern::Diagonals;
	case 1: return IconPattern::Contours;
	case 2: return IconPattern::Spokes;
	default: return IconPattern::Contours;
	}
}

/// @brief The three stripe bars claude carved out of its wedge, as contour geometry.
IconShape stripeShape()
{
	const auto height = [](float x) { return 0.26f - (x - 0.10f) / 0.82f * 0.26f; };
	IconShape shape;
	for (const float x : { 0.22f, 0.38f, 0.54f }) {
		const float first = x;
		const float second = x + 0.06f;
		shape.push_back({ glm::fvec2(first, 0.5f - height(first) + 0.02f),
						  glm::fvec2(second, 0.5f - height(second) + 0.02f),
						  glm::fvec2(second, 0.5f + height(second) - 0.02f),
						  glm::fvec2(first, 0.5f + height(first) - 0.02f) });
	}
	return shape;
}

/// @brief claude's bust, rebuilt from the `LteSdf` vocabulary instead of a closed form.
///
/// The two lobes overlap slightly (head bottom 0.52, shoulders top 0.48) because claude's
/// ellipse reached up to 0.56 under a head that ended at 0.51: a union of two shapes that do
/// not touch would draw a floating head, which is not a bust.
SdfFunction bustShape()
{
	return unite(circle(glm::fvec2(0.5f, 0.36f), 0.16f),
				 roundedBox(glm::fvec2(0.16f, 0.48f), glm::fvec2(0.84f, 1.02f), 0.16f));
}

/// @brief grok's plate layer: dark metal with a chamfer and a specular sweep.
IconLayerStyle grokPlateStyle(glm::fvec3 tint, std::uint32_t size)
{
	IconLayerStyle style;
	style.fill = IconFillMode::MetallicBevel;
	style.hi = glm::fvec3(0.62f, 0.66f, 0.74f) * tint;
	style.lo = glm::fvec3(0.30f, 0.34f, 0.42f) * tint;
	style.shadowColour = glm::fvec3(0.10f, 0.12f, 0.16f);
	style.edge = glm::fvec3(0.06f, 0.07f, 0.09f);
	style.outlineWidth = 2.0f;
	style.bevelWidth = float(size) * 0.12f;
	style.bevelStrength = 0.55f;
	style.metalness = 0.75f;
	style.specular = 0.60f;
	style.glossExponent = 32.0f;
	style.rimWidth = float(size) * 0.02f;
	style.rim = glm::fvec3(0.90f, 0.94f, 1.0f);
	return style;
}

/// @brief grok's symbol layer: a self-lit inlay with the glow grok's `SDFLayer` carried.
IconLayerStyle grokSymbolStyle(glm::fvec3 base, glm::fvec3 glow, float emission,
							   std::uint32_t size)
{
	IconLayerStyle style;
	style.fill = IconFillMode::EmissiveCore;
	style.hi = base * (0.8f + 0.8f * emission);
	style.lo = base * 0.45f;
	style.edge = base * 0.12f;
	style.outlineWidth = 1.5f;
	style.bevelWidth = float(size) * 0.05f;
	style.bevelStrength = 0.40f;
	style.metalness = 0.25f;
	style.specular = 0.50f;
	style.glowWidth = float(size) * 0.09f;
	style.glowStrength = 1.4f;
	style.glowFalloff = 2.0f;
	style.glowColour = glow;
	style.innerGlowWidth = float(size) * 0.05f;
	style.innerGlowStrength = 0.50f;
	style.innerGlowColour = glow;
	return style;
}

/// @brief Scales a colour down, for an outline or a recess.
glm::fvec3 dimmed(glm::fvec3 colour, float factor = 0.45f)
{
	return glm::clamp(colour * factor, glm::fvec3(0.0f), glm::fvec3(1.0f));
}

/// @brief Mixes a colour towards white, for a rim.
glm::fvec3 brightened(glm::fvec3 colour)
{
	return glm::clamp(glm::mix(colour, glm::fvec3(1.0f), 0.55f), glm::fvec3(0.0f), glm::fvec3(1.0f));
}

/// @brief grok's plate layer wearing a theme's stone instead of grok's own metal.
IconLayerStyle grokPlateStyleFromPalette(const Lotte::Procedural::IconPalette& palette,
										std::uint32_t size)
{
	IconLayerStyle style = grokPlateStyle(glm::fvec3(1.0f), size);
	style.hi = palette.stoneLight;
	style.lo = palette.stoneDark;
	style.shadowColour = palette.dish;
	style.edge = dimmed(palette.stoneDark);
	style.rim = brightened(palette.stoneLight);
	return style;
}

/// @brief One layer of a catalogue entry, dressed by a role's recipe.
/// @param dressing How the theme dresses it: flat gradients, or a library material.
/// @param seed Texture seed of the material.
/// @param grow Distance-field offset in icon-space units.
IconLayerSpec layerOf(const IconSdfImage& payload, IconLayerRole role, const IconPalette& palette,
					  const IconRenderSettings& settings, float scale,
					  const IconCatalogueTheme& dressing, std::uint32_t seed, float grow = 0.0f)
{
	IconLayerSpec layer;
	layer.field = payload.view();
	layer.role = role;
	layer.scale = scale;
	layer.grow = grow;
	layer.style = dressing.textured
					  ? iconTexturedLayerStyle(role, palette, settings, iconMaterialForRole(role), seed)
					  : iconLayerStyle(role, palette, settings);
	return layer;
}

/// @brief A per-entry texture seed: the theme's, mixed with the entry's name.
///
/// Every icon would otherwise be the same chips of stone in the same place, because the
/// material's noise is a function of the pixel position and the entries share a canvas size.
std::uint32_t entrySeed(const std::string& name, const IconCatalogueTheme& dressing)
{
	std::uint32_t hash = dressing.materialSeed != 0 ? dressing.materialSeed : 2166136261u;
	for (const char character : name)
		hash = (hash ^ static_cast<std::uint8_t>(character)) * 16777619u;
	return hash == 0 ? 1u : hash;
}

/// @brief Writes one RGBA8 image as PNG next to the working directory.
bool writePng(const std::string& path, const Lotte::Gfx::Rgba8Image& image)
{
	Euph::Io::File file(path.c_str(), Elv::Io::Mode::WRITE);
	if (!file.isValid()) return false;
	// The image is already Euphemy's, so Euphemy's own bridge hands it to the encoder.
	Euph::Media::Image::PNG::encode(
		file, Euph::Media::Image::fromImageToDecodeTarget(image), 6.0f);
	return true;
}

/// @brief Fraction of an icon's pixels that carry a visible alpha.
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

} // namespace

IconPayloads::IconPayloads(std::uint32_t size, Lotte::Procedural::IconSdfFormat format,
						   std::uint32_t supersample)
{
	rasterSettings.size = std::max<std::uint32_t>(8, size);
	rasterSettings.padding = std::max<std::uint32_t>(2, rasterSettings.size / 8);
	rasterSettings.supersample = std::max<std::uint32_t>(1, supersample);
	rasterSettings.format = format;
}

const Lotte::Procedural::IconSdfImage& IconPayloads::glyph(Lotte::Procedural::IconGlyph glyph)
{
	const auto found = glyphs.find(static_cast<unsigned>(glyph));
	if (found != glyphs.end()) return *found->second;
	storage.push_back(
		Lotte::Procedural::rasteriseIconShape(Lotte::Procedural::iconGlyphShape(glyph), rasterSettings));
	const Lotte::Procedural::IconSdfImage* stored = &storage.back();
	glyphs.emplace(static_cast<unsigned>(glyph), stored);
	return *stored;
}

const Lotte::Procedural::IconSdfImage& IconPayloads::analytic(
	const std::string& name, const Lotte::Procedural::SdfFunction& shape)
{
	const auto found = named.find(name);
	if (found != named.end()) return *found->second;
	storage.push_back(Lotte::Procedural::rasteriseIconSdf(shape, rasterSettings));
	const Lotte::Procedural::IconSdfImage* stored = &storage.back();
	named.emplace(name, stored);
	return *stored;
}

const Lotte::Procedural::IconSdfImage& IconPayloads::contours(
	const std::string& name, const Lotte::Procedural::IconShape& shape)
{
	const auto found = named.find(name);
	if (found != named.end()) return *found->second;
	storage.push_back(Lotte::Procedural::rasteriseIconShape(shape, rasterSettings));
	const Lotte::Procedural::IconSdfImage* stored = &storage.back();
	named.emplace(name, stored);
	return *stored;
}

const Lotte::Procedural::IconSdfImage& IconPayloads::adopt(
	const std::string& name, Lotte::Procedural::IconSdfImage image)
{
	const auto found = named.find(name);
	if (found != named.end()) return *found->second;
	storage.push_back(std::move(image));
	const Lotte::Procedural::IconSdfImage* stored = &storage.back();
	named.emplace(name, stored);
	return *stored;
}

namespace {

/// @brief One of claude's sixteen glyph kinds, translated to the stock vocabulary.
struct ClaudeKind {
	/// @brief Name the reference used.
	const char* name;
	/// @brief The glyph itself.
	Lotte::Procedural::IconGlyph glyph;
	/// @brief The glyph drawn behind it, or @ref Lotte::Procedural::IconGlyph::None.
	Lotte::Procedural::IconGlyph accent;
	/// @brief `0` plain, `1` striped wedge (a `Cut`), `2` the analytic bust.
	int special;
};

/// @brief claude's `G` enumeration, in its order.
const ClaudeKind ClaudeKinds[] = {
	{ "pinwheel", Lotte::Procedural::IconGlyph::Flower, Lotte::Procedural::IconGlyph::None, 0 },
	{ "claw", Lotte::Procedural::IconGlyph::Claw, Lotte::Procedural::IconGlyph::None, 0 },
	{ "flower", Lotte::Procedural::IconGlyph::Flower, Lotte::Procedural::IconGlyph::None, 0 },
	{ "bolt", Lotte::Procedural::IconGlyph::Bolt, Lotte::Procedural::IconGlyph::None, 0 },
	{ "bolt_claw", Lotte::Procedural::IconGlyph::Bolt, Lotte::Procedural::IconGlyph::Claw, 0 },
	{ "spire", Lotte::Procedural::IconGlyph::Spire, Lotte::Procedural::IconGlyph::None, 0 },
	{ "cross", Lotte::Procedural::IconGlyph::Cross, Lotte::Procedural::IconGlyph::None, 0 },
	{ "cross_spikes", Lotte::Procedural::IconGlyph::Cross, Lotte::Procedural::IconGlyph::Burst, 0 },
	{ "ring", Lotte::Procedural::IconGlyph::Ring, Lotte::Procedural::IconGlyph::None, 0 },
	{ "eye", Lotte::Procedural::IconGlyph::Eye, Lotte::Procedural::IconGlyph::None, 0 },
	{ "star", Lotte::Procedural::IconGlyph::Star4, Lotte::Procedural::IconGlyph::None, 0 },
	{ "gear", Lotte::Procedural::IconGlyph::Gear, Lotte::Procedural::IconGlyph::None, 0 },
	{ "wedge", Lotte::Procedural::IconGlyph::Wedge, Lotte::Procedural::IconGlyph::None, 0 },
	{ "chevrons", Lotte::Procedural::IconGlyph::Chevrons, Lotte::Procedural::IconGlyph::None, 0 },
	{ "wedge_stripes", Lotte::Procedural::IconGlyph::Wedge, Lotte::Procedural::IconGlyph::None, 1 },
	{ "bust", Lotte::Procedural::IconGlyph::None, Lotte::Procedural::IconGlyph::None, 2 },
};

/// @brief Number of entries in @ref ClaudeKinds.
constexpr int ClaudeKindCount = 16;

/// @brief The kinds claude's flat and cube sheets walked, and their themes.
struct ClaudeSlot {
	/// @brief Theme index: `0` red, `1` blue, `2` neutral, `3` green.
	int theme;
	/// @brief Index into @ref ClaudeKinds.
	int kind;
};

/// @brief The twenty icons of claude's cube and flat sheets, in its order.
const ClaudeSlot ClaudeSheet[20] = {
	{ 0, 0 }, { 0, 1 }, { 0, 2 },  { 0, 3 },  { 0, 4 },
	{ 1, 5 }, { 2, 0 }, { 2, 6 },  { 2, 7 },  { 2, 8 },
	{ 2, 9 }, { 1, 10 }, { 1, 10 }, { 2, 1 }, { 3, 11 },
	{ 3, 8 }, { 3, 14 }, { 1, 13 }, { 1, 12 }, { 0, 9 },
};

/// @brief The sixteen kinds of claude's mini sheet, in its order.
const int ClaudeMinis[16] = { 15, 6, 3, 10, 9, 11, 1, 13, 12, 0, 2, 8, 5, 14, 7, 4 };

/// @brief claude's mini themes: green, red, blue as our indices.
const int ClaudeMiniThemes[3] = { 3, 0, 1 };


/**
 * @brief Builds one claude entry.
 * @param payloads Payload cache.
 * @param name Entry name.
 * @param theme Theme index the entry wears.
 * @param kind Index into @ref ClaudeKinds.
 * @param style Which claude look to dress it for.
 * @param size Icon side in pixels.
 * @param withPlate Whether the backing plate layer is drawn.
 * @param glyphScale Symbol scale, claude's per-look number.
 * @param dressing Optional GUI theme: its palette and bevel replace the reference ones.
 * @param plateTheme Theme whose plate shape is used, or `-1` for @p colourIndex.
 * @return The entry.
 */
IconDemoEntry makeClaudeEntry(IconPayloads& payloads, std::string name, int colourIndex, int kind,
							  Lotte::Procedural::IconStyle style, std::uint32_t size, bool withPlate,
							  float glyphScale, const IconCatalogueTheme& dressing,
							  int plateTheme = -1)
{
	IconDemoEntry entry;
	entry.name = std::move(name);
	entry.reference = "claude";
	entry.settings = Lotte::Procedural::iconRenderSettings(style);
	entry.settings.size = size;
	entry.settings.platePattern = claudePattern(colourIndex);
	entry.settings.patternLines = 2;
	// A theme's CSS border-width carves the icon's chamfer, exactly as it carves the widget
	// atlas': the fraction is `borderWidth / size`, so the bevel is that many pixels.
	if (dressing.bevelFraction > 0.0f) entry.settings.bevelWidth = dressing.bevelFraction;
	entry.spec.palette = dressing.palette != nullptr
							 ? *dressing.palette
							 : Lotte::Procedural::iconPalette(claudePalette(colourIndex));
	const std::uint32_t textureSeed = entrySeed(entry.name, dressing);

	if (withPlate) {
		// The mini recipes darken the plate so the glyph stays the bright half of the icon.
		Lotte::Procedural::IconPalette platePalette = entry.spec.palette;
		if (style == Lotte::Procedural::IconStyle::Mini)
			platePalette = Lotte::Procedural::dimIconPalette(platePalette, 0.55f);
		IconLayerSpec plate;
		plate.field = claudePlate(payloads, plateTheme < 0 ? colourIndex : plateTheme).view();
		plate.role = Lotte::Procedural::IconLayerRole::Plate;
		plate.style =
			dressing.textured
				? Lotte::Procedural::iconTexturedLayerStyle(
					  Lotte::Procedural::IconLayerRole::Plate, platePalette, entry.settings,
					  Lotte::Procedural::IconMaterial::Stone, textureSeed)
				: Lotte::Procedural::iconLayerStyle(Lotte::Procedural::IconLayerRole::Plate,
													platePalette, entry.settings);
		entry.spec.layers.push_back(plate);
	}

	const ClaudeKind& info = ClaudeKinds[kind];
	if (info.accent != Lotte::Procedural::IconGlyph::None) {
		entry.spec.layers.push_back(layerOf(payloads.glyph(info.accent),
											Lotte::Procedural::IconLayerRole::Accent,
											entry.spec.palette, entry.settings, glyphScale, dressing,
											textureSeed + 1u));
	}
	if (info.special == 2) {
		entry.spec.layers.push_back(layerOf(payloads.analytic("bust", bustShape()),
											Lotte::Procedural::IconLayerRole::Glyph,
											entry.spec.palette, entry.settings, glyphScale, dressing,
											textureSeed + 2u));
	} else {
		entry.spec.layers.push_back(layerOf(payloads.glyph(info.glyph),
											Lotte::Procedural::IconLayerRole::Glyph,
											entry.spec.palette, entry.settings, glyphScale, dressing,
											textureSeed + 3u));
	}
	if (info.special == 1) {
		// claude's `wedgeStripes`: contour geometry carved out of the wedge by the `Cut` role.
		entry.spec.layers.push_back(layerOf(payloads.contours("wedge_stripes", stripeShape()),
											Lotte::Procedural::IconLayerRole::Cut,
											entry.spec.palette, entry.settings, 1.0f, dressing,
											textureSeed));
	}
	return entry;
}


/**
 * @brief Builds one grok entry: an optional metal plate under an emissive symbol.
 * @param plate Plate payload; only read when @p symbolScale is below one.
 * @param symbol Symbol payload.
 * @param name Entry name.
 * @param base Symbol colour.
 * @param glow Glow colour.
 * @param emission Self-illumination in `[0, 1]`, grok's `emission`.
 * @param symbolScale Symbol scale, grok's `uvScale`.
 * @param size Icon side in pixels.
 * @param dressing Optional GUI theme: its stone plates the icon and its bevel carves it.
 * @param palette Palette the entry wears; the material is built in these colours.
 * @return The entry.
 */
IconDemoEntry makeGrokEntry(std::string name, const Lotte::Procedural::IconSdfImage& plate,
							const Lotte::Procedural::IconSdfImage& symbol, glm::fvec3 base,
							glm::fvec3 glow, float emission, float symbolScale,
							std::uint32_t size, const IconCatalogueTheme& dressing,
							const Lotte::Procedural::IconPalette& palette)
{
	IconDemoEntry entry;
	entry.name = std::move(name);
	entry.reference = "grok";
	entry.settings = Lotte::Procedural::iconRenderSettings(Lotte::Procedural::IconStyle::Glyph);
	entry.settings.size = size;
	entry.settings.margin = 0.03f;
	entry.settings.lightDirection = glm::normalize(glm::fvec3(0.55f, -0.65f, 0.52f));
	entry.settings.ambient = 0.18f;
	entry.spec.palette = palette;
	const std::uint32_t textureSeed = entrySeed(entry.name, dressing);

	if (symbolScale < 1.0f) {
		IconLayerSpec plateLayer;
		plateLayer.field = plate.view();
		plateLayer.role = Lotte::Procedural::IconLayerRole::Plate;
		plateLayer.style = dressing.textured
							   ? Lotte::Procedural::iconTexturedLayerStyle(
									 Lotte::Procedural::IconLayerRole::Plate, palette,
									 entry.settings, Lotte::Procedural::IconMaterial::Steel,
									 textureSeed)
							   : (dressing.palette != nullptr
									  ? grokPlateStyleFromPalette(palette, size)
									  : grokPlateStyle(glm::fvec3(1.0f), size));
		entry.spec.layers.push_back(plateLayer);
	}
	IconLayerSpec symbolLayer;
	symbolLayer.field = symbol.view();
	symbolLayer.role = Lotte::Procedural::IconLayerRole::Glyph;
	symbolLayer.scale = symbolScale;
	if (dressing.textured) {
		// grok's symbol is a self-lit inlay; as a material it becomes the gem of the palette's
		// glow colour, which keeps the entry's own hue when no theme overrides it.
		IconLayerStyle style = Lotte::Procedural::iconTexturedLayerStyle(
			Lotte::Procedural::IconLayerRole::Glyph, palette, entry.settings,
			Lotte::Procedural::IconMaterial::Gem, textureSeed + 7u);
		style.glowColour = glow;
		style.glowStrength = std::max(style.glowStrength, 1.1f);
		style.innerGlowColour = glow;
		symbolLayer.style = style;
	} else {
		symbolLayer.style = grokSymbolStyle(base, glow, emission, size);
	}
	if (dressing.bevelFraction > 0.0f) {
		// The theme's CSS border-width carves the chamfer of whatever this icon has.
		const float bevel = dressing.bevelFraction * float(size);
		if (!entry.spec.layers.empty()) entry.spec.layers.back().style.bevelWidth = bevel;
		symbolLayer.style.bevelWidth = bevel;
	}
	entry.spec.layers.push_back(symbolLayer);
	return entry;
}

/// @brief The palette suffix of an entry's name: the reference theme, or the GUI theme's.
const char* dressedPaletteName(int colourIndex, const IconCatalogueTheme& dressing)
{
	return dressing.palette != nullptr
			   ? "theme"
			   : Lotte::Procedural::iconPaletteName(claudePalette(colourIndex));
}

} // namespace

std::vector<IconDemoEntry> claudeCatalogue(IconPayloads& payloads,
										   Lotte::Procedural::IconStyle style, std::uint32_t size,
										   const IconCatalogueTheme& dressing)
{
	using Lotte::Procedural::IconStyle;
	std::vector<IconDemoEntry> entries;
	if (style == IconStyle::Cube) {
		// claude's cube sheet put every icon on the same circular dish.
		entries.reserve(20);
		for (int index = 0; index < 20; ++index) {
			const ClaudeSlot& slot = ClaudeSheet[index];
			char name[96];
			std::snprintf(name, sizeof(name), "cube_%02d_%s_%s", index, ClaudeKinds[slot.kind].name,
						  dressedPaletteName(slot.theme, dressing));
			entries.push_back(makeClaudeEntry(payloads, name, slot.theme, slot.kind, style, size,
											  true, 0.92f, dressing, 2));
		}
		return entries;
	}
	if (style == IconStyle::Mini) {
		// claude's mini sheet: six rows of twenty, one theme per two rows, plate on odd rows.
		entries.reserve(120);
		for (int row = 0; row < 6; ++row) {
			for (int column = 0; column < 20; ++column) {
				const int kind = ClaudeMinis[(column + row * 3) % 16];
				const int colourIndex = ClaudeMiniThemes[row / 2];
				const bool withPlate = (row % 2) == 1;
				char name[96];
				std::snprintf(name, sizeof(name), "mini_r%dc%02d_%s", row, column,
							  ClaudeKinds[kind].name);
				entries.push_back(makeClaudeEntry(payloads, name, colourIndex, kind, style, size,
												  withPlate, withPlate ? 0.66f : 0.96f, dressing, 2));
			}
		}
		return entries;
	}

	// The flat sheet: the same twenty icons, each on the plate its theme asks for. A GUI theme
	// has one badge shape (the rounded box its buttons are), so the whole themed sheet uses it
	// instead of cycling claude's four.
	const int plateTheme = dressing.palette != nullptr ? 0 : -1;
	entries.reserve(20);
	for (int index = 0; index < 20; ++index) {
		const ClaudeSlot& slot = ClaudeSheet[index];
		char name[96];
		std::snprintf(name, sizeof(name), "flat_%02d_%s_%s", index, ClaudeKinds[slot.kind].name,
					  dressedPaletteName(slot.theme, dressing));
		entries.push_back(makeClaudeEntry(payloads, name, slot.theme, slot.kind, style, size, true,
										  0.66f, dressing, plateTheme));
	}
	return entries;
}


std::vector<IconDemoEntry> grokCatalogue(IconPayloads& payloads,
										 const IconCatalogueTheme& dressing)
{
	using namespace Lotte::Procedural;
	std::vector<IconDemoEntry> entries;
	// A theme turns grok's per-icon colours into the interface's gold on its own stone; the
	// shapes, scales and emissions stay grok's.
	const bool themed = dressing.palette != nullptr;

	// grok's plate: a rounded box filling most of the icon (its `boxSdf`, 0.38 half extent).
	const IconSdfImage& plate =
		payloads.analytic("grok_plate", roundedBox(glm::fvec2(0.10f), glm::fvec2(0.90f), 0.07f));

	struct GrokLook {
		const char* name;
		IconGlyph glyph;
		glm::fvec3 base;
		glm::fvec3 glow;
		float emission;
		float scale;
		std::uint32_t size;
	};
	// The five plated icons grok's demo wrote: red plus, cyan eye, then the colour row.
	const GrokLook plated[] = {
		{ "3d_red_plus", IconGlyph::Cross, glm::fvec3(0.95f, 0.25f, 0.15f),
		  glm::fvec3(1.00f, 0.35f, 0.10f), 0.65f, 0.75f, 128 },
		{ "3d_cyan_eye", IconGlyph::Eye, glm::fvec3(0.20f, 0.85f, 1.00f),
		  glm::fvec3(0.10f, 0.70f, 1.00f), 0.70f, 0.70f, 128 },
		{ "3d_red_plus_small", IconGlyph::Cross, glm::fvec3(0.95f, 0.20f, 0.15f),
		  glm::fvec3(1.00f, 0.20f, 0.15f), 0.70f, 0.72f, 96 },
		{ "3d_cyan_plus", IconGlyph::Cross, glm::fvec3(0.15f, 0.85f, 1.00f),
		  glm::fvec3(0.15f, 0.85f, 1.00f), 0.70f, 0.72f, 96 },
		{ "3d_green_plus", IconGlyph::Cross, glm::fvec3(0.20f, 0.95f, 0.35f),
		  glm::fvec3(0.20f, 0.95f, 0.35f), 0.70f, 0.72f, 96 },
	};
	for (const GrokLook& look : plated) {
		const glm::fvec3 base = themed ? dressing.palette->glyphHi : look.base;
		const glm::fvec3 glow = themed ? dressing.palette->glow : look.glow;
		// Without a theme the entry keeps grok's own colour, and a texture is built in it; the
		// untextured set keeps the neutral Slate palette the reference sheets used, because a
		// palette also feeds the halo and that must not change under the reference's feet.
		IconPalette palette = themed ? *dressing.palette : iconPalette(IconPaletteName::Slate);
		if (!themed && dressing.textured) {
			palette.glow = look.glow;
			palette.glyphHi = look.base;
			palette.glyphLo = glm::mix(look.base, glm::fvec3(0.0f), 0.35f);
			palette.glyphRim = brightened(look.base);
		}
		entries.push_back(makeGrokEntry(look.name, plate, payloads.glyph(look.glyph), base, glow,
										look.emission, look.scale, look.size, dressing, palette));
	}

	// The two single-layer looks: a flat magenta glyph and a "tech" one. grok's own numbers -
	// a weak bevel and a low metalness for the flat bolt, a stronger glow and emission for the
	// tech diamond - are what separate them, so they are the styles, not the fill colour.
	const auto single = [&](const char* name, IconGlyph glyph, glm::fvec3 base, glm::fvec3 glow,
							float bevelStrength, float metalness, float emission,
							std::uint32_t size) {
		IconDemoEntry entry;
		entry.name = name;
		entry.reference = "grok";
		entry.settings = iconRenderSettings(IconStyle::Glyph);
		entry.settings.size = size;
		entry.settings.margin = 0.03f;
		entry.settings.lightDirection = glm::normalize(glm::fvec3(0.55f, -0.65f, 0.52f));
		IconPalette palette = themed ? *dressing.palette : iconPalette(IconPaletteName::Slate);
		if (!themed && dressing.textured) {
			palette.glow = glow;
			palette.glyphHi = base;
			palette.glyphLo = glm::mix(base, glm::fvec3(0.0f), 0.35f);
			palette.glyphRim = brightened(base);
		}
		entry.spec.palette = palette;
		IconLayerSpec symbol;
		symbol.field = payloads.glyph(glyph).view();
		symbol.role = IconLayerRole::Glyph;
		if (dressing.textured) {
			IconLayerStyle style = iconTexturedLayerStyle(
				IconLayerRole::Glyph, palette, entry.settings, IconMaterial::Gem,
				entrySeed(entry.name, dressing));
			style.glowColour = glow;
			style.glowStrength = std::max(style.glowStrength, 1.0f);
			style.innerGlowColour = glow;
			if (dressing.bevelFraction > 0.0f)
				style.bevelWidth = dressing.bevelFraction * float(size);
			symbol.style = style;
		} else {
			// The reference style reads the entry's own colours; a theme replaces them, exactly
			// as the reference sheets' themed run did.
			IconLayerStyle style = grokSymbolStyle(themed ? palette.glyphHi : base,
												   themed ? palette.glow : glow, emission, size);
			style.bevelStrength = bevelStrength;
			style.metalness = metalness;
			style.outlineWidth = 2.0f;
			if (dressing.bevelFraction > 0.0f)
				style.bevelWidth = dressing.bevelFraction * float(size);
			symbol.style = style;
		}
		entry.spec.layers.push_back(symbol);
		entries.push_back(std::move(entry));
	};
	single("flat_bolt", IconGlyph::Bolt, glm::fvec3(0.95f, 0.15f, 0.55f),
		   glm::fvec3(1.00f, 0.30f, 0.60f), 0.15f, 0.10f, 0.55f, 96);
	single("tech_diamond", IconGlyph::Diamond, glm::fvec3(0.15f, 0.95f, 0.55f),
		   glm::fvec3(0.10f, 1.00f, 0.40f), 0.25f, 0.40f, 0.60f, 64);
	return entries;
}

Lotte::Gfx::Rgba8Image renderEntry(const IconDemoEntry& entry)
{
	return Lotte::Procedural::renderIcon(entry.spec, entry.settings);
}

Lotte::Gfx::Rgba8Image composeSheet(std::span<const IconDemoEntry> entries, std::uint32_t columns,
									std::uint32_t cellSize, glm::fvec4 background)
{
	if (entries.empty() || columns == 0 || cellSize == 0) return Lotte::Gfx::Rgba8Image();
	const std::uint32_t rows = (std::uint32_t(entries.size()) + columns - 1) / columns;
	Lotte::Gfx::Rgba8Image sheet(columns * cellSize, rows * cellSize);
	if (background.a > 0.0f) {
		const std::uint32_t width = sheet.getDimensions().width;
		const std::uint32_t height = sheet.getDimensions().height;
		for (std::uint32_t y = 0; y < height; ++y) {
			for (std::uint32_t x = 0; x < width; ++x) sheet.setPixel(glm::uvec2(x, y), background);
		}
	}
	for (std::size_t index = 0; index < entries.size(); ++index) {
		const Lotte::Gfx::Rgba8Image icon = renderEntry(entries[index]);
		const Euph::Media::Image::ImageDimensions& dimensions = icon.getDimensions();
		if (dimensions.width == 0 || dimensions.height == 0) continue;
		const std::uint32_t cellX = std::uint32_t(index % columns) * cellSize;
		const std::uint32_t cellY = std::uint32_t(index / columns) * cellSize;
		// An icon larger than the cell is clipped rather than wrapped; a smaller one is centred.
		const std::uint32_t offsetX = dimensions.width < cellSize ? (cellSize - dimensions.width) / 2 : 0;
		const std::uint32_t offsetY = dimensions.height < cellSize ? (cellSize - dimensions.height) / 2 : 0;
		Lotte::Gfx::blitOver(sheet, icon, glm::uvec2(cellX + offsetX, cellY + offsetY));
	}
	return sheet;
}

Lotte::Gfx::Rgba8Image upscaleNearest(const Lotte::Gfx::Rgba8Image& image, std::uint32_t factor)
{
	if (factor <= 1) return image;
	const Euph::Media::Image::ImageDimensions& dimensions = image.getDimensions();
	if (dimensions.width == 0 || dimensions.height == 0) return Lotte::Gfx::Rgba8Image();
	Lotte::Gfx::Rgba8Image enlarged(dimensions.width * factor, dimensions.height * factor);
	const auto source = image.getPixels();
	const std::uint32_t width = enlarged.getDimensions().width;
	for (std::uint32_t y = 0; y < enlarged.getDimensions().height; ++y) {
		for (std::uint32_t x = 0; x < width; ++x) {
			const Euph::Media::Image::PixelRGBA_U8& pixel =
				source[std::size_t(y / factor) * dimensions.width + x / factor];
			enlarged.getPixels()[std::size_t(y) * width + x] = pixel;
		}
	}
	return enlarged;
}


namespace {

/// @brief Visible fraction of one cell of a sheet, which is how the report proves an icon drew.
double cellCoverage(const Lotte::Gfx::Rgba8Image& sheet, std::size_t index, std::uint32_t columns,
					std::uint32_t cell)
{
	const std::uint32_t cellX = std::uint32_t(index % columns) * cell;
	const std::uint32_t cellY = std::uint32_t(index / columns) * cell;
	const std::uint32_t width = sheet.getDimensions().width;
	std::size_t covered = 0;
	for (std::uint32_t y = cellY; y < cellY + cell && y < sheet.getDimensions().height; ++y) {
		for (std::uint32_t x = cellX; x < cellX + cell && x < width; ++x) {
			if (sheet.getPixels()[std::size_t(y) * width + x].a > 8) ++covered;
		}
	}
	return double(covered) / (double(cell) * double(cell));
}

} // namespace

namespace {

/// @brief Prints one palette, so the theme mapping is visible in the report.
void reportPalette(const Lotte::Procedural::IconPalette& palette)
{
	const auto show = [](const char* label, const glm::fvec3& colour) {
		std::printf("    %-12s %3u %3u %3u\n", label,
					unsigned(glm::clamp(colour.r, 0.0f, 1.0f) * 255.0f + 0.5f),
					unsigned(glm::clamp(colour.g, 0.0f, 1.0f) * 255.0f + 0.5f),
					unsigned(glm::clamp(colour.b, 0.0f, 1.0f) * 255.0f + 0.5f));
	};
	show("glow", palette.glow);
	show("stone light", palette.stoneLight);
	show("stone dark", palette.stoneDark);
	show("dish", palette.dish);
	show("plate hi", palette.plateHi);
	show("plate lo", palette.plateLo);
	show("gold hi", palette.glyphHi);
	show("gold lo", palette.glyphLo);
	show("detail", palette.detail);
}

} // namespace

int runIconDemo(Elv::Io::System& io, const std::string& outputDirectory,
				const std::string& themePath)
{
	std::error_code directoryError;
	std::filesystem::create_directories(outputDirectory, directoryError);
	if (directoryError) {
		std::printf("icon demo: could not create '%s': %s\n", outputDirectory.c_str(),
					directoryError.message().c_str());
		return 1;
	}

	IconPayloads payloads;
	int exitCode = 0;

	// The theme, when one was named: its generated atlas is the palette's source, so the icons
	// and the interface are cut from the same pixels.
	Lotte::Procedural::IconPalette themePalette {};
	IconCatalogueTheme dressing;
	if (!themePath.empty()) {
		std::vector<std::string> problems;
		const ThemeAtlasLoad load = loadThemeAtlas(io, themePath, &problems);
		for (const std::string& problem : problems)
			std::printf("theme problem: %s\n", problem.c_str());
		if (load.atlas == nullptr) {
			std::printf("icon demo: '%s' yielded no atlas; the themed set is skipped\n",
						themePath.c_str());
			exitCode = 1;
		} else {
			themePalette = Lotte::Procedural::iconPaletteFromGuiAtlas(*load.atlas);
			dressing.palette = &themePalette;
			std::printf("icon demo: dressing the catalogue after '%s' (atlas %ux%u)\n",
						themePath.c_str(), load.atlas->image.getDimensions().width,
						load.atlas->image.getDimensions().height);
			reportPalette(themePalette);
		}
	}

	// One set of six sheets, into a directory: the theme-free reference set uses the output
	// directory itself, the themed one a `themed/` below it.
	const auto renderSet = [&](const std::string& directory,
							   const IconCatalogueTheme& dressingUsed) {
		const auto write = [&](const std::string& fileName,
							   const Lotte::Gfx::Rgba8Image& image) {
			const Euph::Media::Image::ImageDimensions& dimensions = image.getDimensions();
			if (dimensions.width == 0 || dimensions.height == 0) {
				std::printf("icon demo: '%s' would be empty\n", fileName.c_str());
				exitCode = 1;
				return;
			}
			const std::string path = directory + "/" + fileName;
			if (!writePng(path, image)) {
				std::printf("icon demo: could not write '%s'\n", path.c_str());
				exitCode = 1;
				return;
			}
			std::printf("%-22s %4ux%-4u -> %s\n", fileName.c_str(), dimensions.width,
						dimensions.height, path.c_str());
		};
		const auto report = [&](const char* title, std::span<const IconDemoEntry> entries,
								const Lotte::Gfx::Rgba8Image& sheet, std::uint32_t columns,
								std::uint32_t cell) {
			std::printf("%s: %zu icon(s)\n", title, entries.size());
			for (std::size_t index = 0; index < entries.size(); ++index) {
				const IconDemoEntry& entry = entries[index];
				const double coverage = cellCoverage(sheet, index, columns, cell);
				std::printf("  %-26s %-6s %3u px  %5.1f%% covered\n", entry.name.c_str(),
							entry.reference.c_str(), entry.settings.size, coverage * 100.0);
				// A style that renders nothing is a bug in the style, not a quiet icon.
				if (coverage < 0.05) exitCode = 1;
			}
		};

		// claude's three looks, at the sizes its demo used.
		const std::vector<IconDemoEntry> cubes =
			claudeCatalogue(payloads, Lotte::Procedural::IconStyle::Cube, 128, dressingUsed);
		const std::vector<IconDemoEntry> flat =
			claudeCatalogue(payloads, Lotte::Procedural::IconStyle::Flat, 128, dressingUsed);
		const std::vector<IconDemoEntry> mini =
			claudeCatalogue(payloads, Lotte::Procedural::IconStyle::Mini, 32, dressingUsed);
		const std::vector<IconDemoEntry> grok = grokCatalogue(payloads, dressingUsed);

		const Lotte::Gfx::Rgba8Image cubeSheet = composeSheet(cubes, 4, 128, glm::fvec4(0.0f));
		const Lotte::Gfx::Rgba8Image flatSheet = composeSheet(flat, 4, 128, glm::fvec4(0.0f));
		const Lotte::Gfx::Rgba8Image miniSheet = composeSheet(mini, 20, 32, glm::fvec4(0.0f));
		const Lotte::Gfx::Rgba8Image grokSheet = composeSheet(grok, 4, 128, glm::fvec4(0.0f));

		report("claude cubes", cubes, cubeSheet, 4, 128);
		report("claude flat", flat, flatSheet, 4, 128);
		report("claude mini", mini, miniSheet, 20, 32);
		report("grok", grok, grokSheet, 4, 128);

		write("claude_cubes.png", cubeSheet);
		write("claude_flat.png", flatSheet);
		write("claude_mini.png", miniSheet);
		write("claude_mini_x3.png", upscaleNearest(miniSheet, 3));
		write("grok_sheet.png", grokSheet);

		// claude's `atlas.png`: the three claude sheets stacked on one white sheet.
		const Euph::Media::Image::ImageDimensions& cubeDimensions = cubeSheet.getDimensions();
		const Euph::Media::Image::ImageDimensions& flatDimensions = flatSheet.getDimensions();
		const Euph::Media::Image::ImageDimensions& miniDimensions = miniSheet.getDimensions();
		if (cubeDimensions.width != 0 && flatDimensions.width != 0 &&
			miniDimensions.width != 0) {
			const std::uint32_t atlasWidth =
				std::max(cubeDimensions.width + flatDimensions.width, miniDimensions.width);
			const std::uint32_t atlasHeight = cubeDimensions.height + miniDimensions.height;
			Lotte::Gfx::Rgba8Image atlas(atlasWidth, atlasHeight);
			for (std::uint32_t y = 0; y < atlasHeight; ++y) {
				for (std::uint32_t x = 0; x < atlasWidth; ++x)
					atlas.setPixel(glm::uvec2(x, y), glm::fvec4(1.0f));
			}
			Lotte::Gfx::blitOver(atlas, cubeSheet, glm::uvec2(0, 0));
			Lotte::Gfx::blitOver(atlas, flatSheet, glm::uvec2(cubeDimensions.width, 0));
			Lotte::Gfx::blitOver(atlas, miniSheet, glm::uvec2(0, cubeDimensions.height));
			write("claude_atlas.png", atlas);
		}
	};

	// The reference set first, so `--icons` without a theme keeps its output byte for byte.
	renderSet(outputDirectory, IconCatalogueTheme());
	if (dressing.palette != nullptr) {
		// Two themed sets, because a theme contributes two separable things: a palette and a
		// set of materials. `themed/` is the flat-gradient recipe in the theme's colours and
		// `textured/` cuts the same shapes out of the theme's stone and gold, which is the
		// combination that sits in the interface. Either half is a valid request on its own:
		// `--icons <dir>` above is the third, and a texture with no palette the fourth.
		const auto renderUnder = [&](const std::string& name, const IconCatalogueTheme& used) {
			const std::string directory = outputDirectory + "/" + name;
			std::error_code error;
			std::filesystem::create_directories(directory, error);
			if (error) {
				std::printf("icon demo: could not create '%s': %s\n", directory.c_str(),
							error.message().c_str());
				exitCode = 1;
				return;
			}
			std::printf("icon demo: the %s set, after '%s'\n", name.c_str(), themePath.c_str());
			renderSet(directory, used);
		};
		renderUnder("themed", dressing);
		IconCatalogueTheme textured = dressing;
		textured.textured = true;
		renderUnder("textured", textured);
	}

	std::printf("icon demo: %s\n", exitCode == 0 ? "every icon rendered"
												: "at least one icon or sheet failed");
	return exitCode;
}

} // namespace Sandbox

