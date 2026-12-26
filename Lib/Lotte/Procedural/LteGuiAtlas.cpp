#include "LteGuiAtlas.hpp"
#include <Elvavena/Util/Math/ElvMathUtil.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <span>

namespace Lotte {
namespace Procedural {

namespace {

/// @brief Names in the same order as the @ref GuiAtlasPart enumerators.
constexpr std::array<const char*, GuiAtlasPartCount> PartNames = {
	"panel",          "button_idle",  "button_hover",     "button_pressed",
	"button_disabled", "slot",        "title_plate",      "checkbox_empty",
	"checkbox_checked", "slider_track", "slider_thumb",   "slider_track_plain",
	"slider_wedge_track", "slider_wedge_fill", "parchment", "bar",
	"radio_empty",    "radio_checked", "arrow_up",        "arrow_down",
	"tri_down",       "tri_up",       "scroll_track", "scroll_thumb",   "tab_active",
	"tab_inactive",   "frame_text",   "slot_group",   "border_strip",
	"gem_tile",       "slider_track_vertical", "slider_track_vertical_plain",
	"slider_detent_horizontal", "slider_detent_vertical", "dial_face",
	"dial_tick",      "dial_needle",   "window_corner"
};

/// @brief Pointer to a rectangle's top-left corner.
glm::fvec2 corner(float x, float y)
{
	return glm::fvec2(x, y);
}

/// @brief Multiplies a stone palette by the theme's face tint.
GuiStoneStyle tinted(GuiStoneStyle style, glm::fvec3 tint)
{
	style.dark *= tint;
	style.mid *= tint;
	style.light *= tint;
	style.frost *= tint;
	return style;
}

/// @brief The bevel a recipe carves: the theme's CSS border width when it set one.
float bevelWidth(const GuiAtlasSettings& settings, float fallback)
{
	return settings.bevelWidth > 0.0f ? settings.bevelWidth : fallback;
}

// Clamps a manifest slice hint to the actual source rectangle so tiny custom sizes remain valid.
void fitSliceAxis(std::uint32_t& nearBand, std::uint32_t& farBand, std::uint32_t extent) noexcept
{
if (nearBand > extent) nearBand = extent;
if (farBand > extent) farBand = extent;
if (nearBand + farBand > extent) {
if (extent == 0) { nearBand = 0; farBand = 0; return; }
const std::uint64_t sum = static_cast<std::uint64_t>(nearBand) + farBand;
farBand = static_cast<std::uint32_t>(static_cast<std::uint64_t>(farBand) * extent / sum);
nearBand = extent - farBand;
}
}

GuiAtlasSlice fittedSlice(GuiAtlasSlice slice, std::uint32_t width, std::uint32_t height) noexcept
{
fitSliceAxis(slice.left, slice.right, width);
fitSliceAxis(slice.top, slice.bottom, height);
return slice;
}

/// @brief Paints a raised chamfered body with a stone face.
void paintRaised(SurfaceCanvas& canvas, const SdfFunction& shape, const GuiStoneStyle& style,
				 const GuiField* cracks, float bevel = 3.0f, float slope = 0.85f)
{
	PaintOptions options;
	options.bevel = bevel;
	options.slope = slope;
	options.sign = 1.0f;
	canvas.paint(shape, stoneMaterial(style, cracks), options);
}

/// @brief Paints a sunken chamfered body with a stone face.
void paintSunken(SurfaceCanvas& canvas, const SdfFunction& shape, const GuiStoneStyle& style,
				 const GuiField* cracks, float bevel = 3.0f, float slope = 0.9f)
{
	PaintOptions options;
	options.bevel = bevel;
	options.slope = slope;
	options.sign = -1.0f;
	canvas.paint(shape, stoneMaterial(style, cracks), options);
}

/// @brief Paints gold with a thin dark engraving line under it, so it separates from stone.
void paintGold(SurfaceCanvas& canvas, const SdfFunction& shape, std::uint32_t seed,
			   bool engrave = true)
{
	if (engrave) {
		PaintOptions options;
		options.bevel = 1.0f;
		options.slope = 0.0f;
		canvas.paint(inset(shape, -1.5f), flatMaterial(glm::fvec3(0.043f, 0.039f, 0.071f)), options);
	}
	PaintOptions options;
	options.bevel = 1.6f;
	options.slope = 1.0f;
	canvas.paint(shape, goldMaterial(seed), options);
}

/// @brief Adds a gem: gold bezel, faceted body, highlight dot.
void paintGem(SurfaceCanvas& canvas, glm::fvec2 centre, float halfWidth, float halfHeight,
			  std::uint32_t seed)
{
	paintGold(canvas, diamond(centre, halfWidth + 3.4f, halfHeight + 4.0f), seed);
	const float innerRadius = halfWidth * halfHeight / std::hypot(halfWidth, halfHeight);
	PaintOptions options;
	options.bevel = innerRadius * 0.62f;
	options.slope = 1.35f;
	canvas.paint(diamond(centre, halfWidth, halfHeight),
gemMaterial(glm::fvec3(0.557f, 0.0f, 0.078f), glm::fvec3(1.0f, 0.227f, 0.282f),
innerRadius),
options);
	PaintOptions glint;
	glint.bevel = 0.5f;
	glint.slope = 0.2f;
	canvas.paint(circle(centre + corner(-halfWidth * 0.28f, -halfHeight * 0.30f), 1.5f),
flatMaterial(glm::fvec3(1.0f, 0.91f, 0.91f), 0.0f, 1.0f), glint);
}

/**
 * @brief Chases the settings' emblems for one element into its canvas.
 * @param canvas Element canvas, element plus margin, as the recipes build it.
 * @param part Which element the canvas belongs to.
 * @param settings Atlas settings carrying the emblems.
 *
 * The emblem is placed in the element's *content* box (the canvas minus its margin), its
 * padding included, so the same payload lands where a themed quad would put it. The inlay is
 * two paints: a dark engraving one and a half pixels wider than the shape, then the metal or
 * the gem, so the emblem stays legible against every palette.
 */
void paintEmblems(SurfaceCanvas& canvas, GuiAtlasPart part, const GuiAtlasSettings& settings)
{
	if (settings.emblems.empty()) return;
	const float margin = static_cast<float>(settings.margin);
	const glm::fvec2 content(float(canvas.width()) - 2.0f * margin,
							 float(canvas.height()) - 2.0f * margin);
	if (!(content.x > 0.0f) || !(content.y > 0.0f)) return;
	const glm::fvec2 centre(0.5f * float(canvas.width()), 0.5f * float(canvas.height()));

	for (const GuiAtlasEmblem& emblem : settings.emblems) {
		if (emblem.part != part || !emblem.field.isValid() || !(emblem.scale > 0.0f)) continue;
		const float side = std::min(content.x, content.y) * emblem.scale;
		const glm::fvec2 extent(side);
		const glm::fvec2 origin = centre - extent * 0.5f + emblem.offset * content * 0.5f;
		const SdfFunction shape = iconSdfFunction(emblem.field, origin, extent);

		PaintOptions engraving;
		engraving.bevel = 1.0f;
		engraving.slope = 0.0f;
		canvas.paint(inset(shape, -1.5f), flatMaterial(glm::fvec3(0.043f, 0.039f, 0.071f)),
					 engraving);

		PaintOptions inlay;
		if (emblem.inlay == GuiAtlasInlay::Gem) {
			const float inner = side * 0.30f;
			inlay.bevel = inner * 0.62f;
			inlay.slope = 1.35f;
			canvas.paint(shape,
						 gemMaterial(glm::fvec3(0.557f, 0.0f, 0.078f) * settings.faceTint,
									 glm::fvec3(1.0f, 0.227f, 0.282f) * settings.faceTint, inner),
						 inlay);
		} else {
			inlay.bevel = std::max(1.5f, side * 0.12f);
			inlay.slope = 1.0f;
			canvas.paint(shape, goldMaterial(emblem.seed == 0 ? settings.seed : emblem.seed), inlay);
		}
	}
}

SurfaceCanvas paintPanel(const GuiAtlasSettings& settings, std::uint32_t seed)
{
	const float margin = static_cast<float>(settings.margin);
	const float width = static_cast<float>(settings.panelWidth);
	const float height = static_cast<float>(settings.panelHeight);
	SurfaceCanvas canvas(settings.panelWidth + settings.margin * 2,
settings.panelHeight + settings.margin * 2);
	const GuiField cracks = makeVoronoiCrackField(canvas.width(), canvas.height(), 22, seed);
	const SdfFunction body = roughen(
roundedBox(corner(margin, margin), corner(margin + width, margin + height), 6.0f), 1.3f,
0.12f, seed);
	paintRaised(canvas, body, tinted(stoneStyle(StonePalette::Blue, seed), settings.faceTint), &cracks,
				bevelWidth(settings, 3.6f), 0.85f);
	paintSunken(canvas, roundedBox(corner(margin + 14.0f, margin + 14.0f),
corner(margin + width - 14.0f, margin + height - 14.0f), 3.0f),
tinted(stoneStyle(StonePalette::Void, seed + 2u), settings.faceTint), &cracks, 2.4f, 0.7f);
	paintGold(canvas, outline(roundedBox(corner(margin + 18.0f, margin + 18.0f),
corner(margin + width - 18.0f, margin + height - 18.0f), 2.0f),
2.0f, 0.0f),
seed + 3u);
	return canvas;
}

SurfaceCanvas paintButton(const GuiAtlasSettings& settings, std::uint32_t seed, int state)
{
	const float margin = static_cast<float>(settings.margin);
	const float width = static_cast<float>(settings.buttonWidth);
	const float height = static_cast<float>(settings.buttonHeight);
	SurfaceCanvas canvas(settings.buttonWidth + settings.margin * 2,
settings.buttonHeight + settings.margin * 2);
	const GuiField cracks = makeVoronoiCrackField(canvas.width(), canvas.height(), 16, seed);

	GuiStoneStyle style = tinted(stoneStyle(StonePalette::Grey, seed), settings.faceTint);
	if (state == 1) style = tinted(stoneStyle(StonePalette::Rim, seed + 2u), settings.faceTint);
	if (state == 3) style = dimStone(style, 0.58f);
	style.mid = state == 1 ? glm::fvec3(0.659f, 0.663f, 0.706f) : style.mid;
	style.dark = state == 1 ? glm::fvec3(0.486f, 0.490f, 0.533f) : style.dark;

	const SdfFunction body = roughen(
roundedBox(corner(margin, margin), corner(margin + width, margin + height), 4.0f), 0.9f,
0.15f, seed);
	if (state == 2) {
		paintSunken(canvas, body, dimStone(style, 0.8f), &cracks, bevelWidth(settings, 3.6f), 0.85f);
	} else {
		paintRaised(canvas, body, style, &cracks, bevelWidth(settings, 4.0f), 0.9f);
	}
	if (state == 1) {
		paintGold(canvas, outline(roundedBox(corner(margin, margin),
corner(margin + width, margin + height), 4.0f),
2.0f, 1.0f),
seed + 9u, false);
	}
	return canvas;
}

SurfaceCanvas paintSlot(const GuiAtlasSettings& settings, std::uint32_t seed)
{
	const float margin = static_cast<float>(settings.margin);
	const float size = static_cast<float>(settings.slotSize);
	SurfaceCanvas canvas(settings.slotSize + settings.margin * 2,
settings.slotSize + settings.margin * 2);
	const GuiField cracks = makeVoronoiCrackField(canvas.width(), canvas.height(), 14, seed);
	paintRaised(canvas, roundedBox(corner(margin, margin), corner(margin + size, margin + size), 1.5f),
tinted(stoneStyle(StonePalette::Rim, seed), settings.faceTint), &cracks, 1.5f, 0.6f);
	const float rim = 3.6f;
	paintSunken(canvas, roundedBox(corner(margin + rim, margin + rim),
corner(margin + size - rim, margin + size - rim), 1.0f),
tinted(stoneStyle(StonePalette::Slot, seed + 1u), settings.faceTint), &cracks, 3.2f, 0.9f);
	return canvas;
}

SurfaceCanvas paintTitlePlate(const GuiAtlasSettings& settings, std::uint32_t seed)
{
const float margin = static_cast<float>(settings.margin);
const float width = static_cast<float>(settings.titleWidth);
const float height = static_cast<float>(settings.titleHeight);
SurfaceCanvas canvas(settings.titleWidth + settings.margin * 2,
settings.titleHeight + settings.margin * 2);
const GuiField cracks = makeVoronoiCrackField(canvas.width(), canvas.height(), 20, seed);

// Stepped ends plus a slightly inset bar: the classic banner silhouette.
const SdfFunction ends = unite(
roundedBox(corner(margin, margin), corner(margin + 40.0f, margin + height), 3.0f),
roundedBox(corner(margin + width - 40.0f, margin), corner(margin + width, margin + height),
3.0f));
const SdfFunction body = roughen(
unite(ends, roundedBox(corner(margin, margin + height * 0.14f),
corner(margin + width, margin + height * 0.86f), 3.0f)),
0.9f, 0.15f, seed);
paintRaised(canvas, body, tinted(stoneStyle(StonePalette::Deep, seed), settings.faceTint), &cracks, 3.6f, 0.85f);

const SdfFunction field = roundedBox(corner(margin + 14.0f, margin + height * 0.27f),
corner(margin + width - 14.0f, margin + height * 0.73f), 2.0f);
paintSunken(canvas, field, dimStone(tinted(stoneStyle(StonePalette::Deep, seed + 2u), settings.faceTint), 0.55f), &cracks,
2.8f, 0.8f);
PaintOptions trim;
trim.bevel = 0.8f;
trim.slope = 0.4f;
canvas.paint(outline(field, 1.6f, -2.2f), flatMaterial(glm::fvec3(0.624f, 0.690f, 0.878f)), trim);
return canvas;
}

SurfaceCanvas paintCheckbox(const GuiAtlasSettings& settings, std::uint32_t seed, bool checked)
{
const float margin = static_cast<float>(settings.margin);
const float size = static_cast<float>(settings.checkboxSize);
SurfaceCanvas canvas(settings.checkboxSize + settings.margin * 2,
settings.checkboxSize + settings.margin * 2);
const GuiField cracks = makeVoronoiCrackField(canvas.width(), canvas.height(), 12, seed);
const SdfFunction frame = roundedBox(corner(margin, margin), corner(margin + size, margin + size),
2.0f);
if (checked) {
paintGold(canvas, frame, seed, false);
} else {
paintRaised(canvas, frame, tinted(stoneStyle(StonePalette::Steel, seed), settings.faceTint), &cracks, 2.6f, 0.8f);
}
const float border = checked ? 4.2f : 5.0f;
paintSunken(canvas, roundedBox(corner(margin + border, margin + border),
corner(margin + size - border, margin + size - border), 1.0f),
stoneStyle(checked ? StonePalette::Void : StonePalette::Navy, seed + 1u), &cracks, 2.2f,
0.7f);
if (checked) {
const SdfFunction tick = unite(
capsule(corner(margin + size * 0.24f, margin + size * 0.53f),
corner(margin + size * 0.43f, margin + size * 0.74f), 2.6f),
capsule(corner(margin + size * 0.43f, margin + size * 0.74f),
corner(margin + size * 0.80f, margin + size * 0.27f), 2.6f));
canvas.glow(tick, glm::fvec3(1.0f, 0.659f, 0.125f), 5.0f, 0.55f);
PaintOptions options;
options.bevel = 1.6f;
options.slope = 0.5f;
canvas.paint(tick, flatMaterial(glm::fvec3(1.0f, 0.941f, 0.627f), 0.0f, 0.6f), options);
canvas.glow(tick, glm::fvec3(1.0f, 0.878f, 0.502f), 1.5f, 0.45f);
}
return canvas;
}

/// @brief Shared body of both round-cornered grooves: stone slab, sunken groove, optional gold ring.
///
/// `paintSliderTrack` and `paintSliderTrackPlain` differ in exactly one call - the gold ring the
/// reference's `elSlider(gold)` adds - so the slab and the groove live here once. A ring that
/// drifted from the groove would be two recipes pretending to be one.
SurfaceCanvas sliderTrackBody(const GuiAtlasSettings& settings, std::uint32_t seed, bool goldRing,
			      bool vertical)
{
const float margin = static_cast<float>(settings.margin);
const float width = static_cast<float>(vertical ? settings.sliderHeight : settings.sliderWidth);
const float height = static_cast<float>(vertical ? settings.sliderWidth : settings.sliderHeight);
SurfaceCanvas canvas(static_cast<std::uint32_t>(width) + settings.margin * 2,
static_cast<std::uint32_t>(height) + settings.margin * 2);
const GuiField cracks = makeVoronoiCrackField(canvas.width(), canvas.height(), 18, seed);
paintRaised(canvas,
roughen(roundedBox(corner(margin, margin), corner(margin + width, margin + height), 9.0f),
0.7f, 0.15f, seed),
tinted(stoneStyle(StonePalette::Deep, seed), settings.faceTint), &cracks, 3.0f, 0.8f);
const SdfFunction groove = vertical
? roundedBox(corner(margin + width * 0.34f, margin + 16.0f),
corner(margin + width * 0.66f, margin + height - 16.0f), width * 0.16f)
: roundedBox(corner(margin + 16.0f, margin + height * 0.34f),
corner(margin + width - 16.0f, margin + height * 0.66f), height * 0.16f);
paintSunken(canvas, groove, tinted(stoneStyle(StonePalette::Void, seed + 1u), settings.faceTint), &cracks, 2.2f, 0.7f);
if (goldRing) {
paintGold(canvas, outline(groove, 2.4f, 0.0f), seed + 2u);
}
return canvas;
}

SurfaceCanvas paintSliderTrack(const GuiAtlasSettings& settings, std::uint32_t seed)
{
return sliderTrackBody(settings, seed, true, false);
}

SurfaceCanvas paintSliderTrackPlain(const GuiAtlasSettings& settings, std::uint32_t seed)
{
return sliderTrackBody(settings, seed, false, false);
}

SurfaceCanvas paintSliderTrackVertical(const GuiAtlasSettings& settings, std::uint32_t seed)
{
return sliderTrackBody(settings, seed, true, true);
}

SurfaceCanvas paintSliderTrackVerticalPlain(const GuiAtlasSettings& settings, std::uint32_t seed)
{
return sliderTrackBody(settings, seed, false, true);
}

/// @brief A stone tooth: the track's slab/grain recipe in miniature.
SurfaceCanvas paintSliderDetent(const GuiAtlasSettings& settings, std::uint32_t seed, bool vertical)
{
const float margin = static_cast<float>(settings.margin);
const float width = static_cast<float>(vertical ? settings.sliderHeight : settings.detentThickness);
const float height = static_cast<float>(vertical ? settings.detentThickness : settings.sliderHeight);
SurfaceCanvas canvas(static_cast<std::uint32_t>(width) + settings.margin * 2,
static_cast<std::uint32_t>(height) + settings.margin * 2);
const GuiField cracks = makeVoronoiCrackField(canvas.width(), canvas.height(), 10, seed);
const SdfFunction body = roundedBox(corner(margin, margin),
corner(margin + width, margin + height), std::min(width, height) * 0.35f);
paintRaised(canvas, body, tinted(stoneStyle(StonePalette::Deep, seed), settings.faceTint),
&cracks, 1.6f, 0.7f);
const SdfFunction slot = vertical
? roundedBox(corner(margin + width * 0.24f, margin + 2.0f),
corner(margin + width * 0.76f, margin + height - 2.0f), 1.0f)
: roundedBox(corner(margin + 2.0f, margin + height * 0.24f),
corner(margin + width - 2.0f, margin + height * 0.76f), 1.0f);
paintSunken(canvas, slot, dimStone(tinted(stoneStyle(StonePalette::Void, seed + 1u),
settings.faceTint), 0.7f), &cracks, 1.2f, 0.8f);
return canvas;
}

/// @brief A dial tick: a small gold-edged stone mark, generated as an angled sprite.
SurfaceCanvas paintDialTick(const GuiAtlasSettings& settings, std::uint32_t seed)
{
const float margin = static_cast<float>(settings.margin);
const float width = static_cast<float>(settings.dialTickWidth);
const float height = static_cast<float>(settings.dialTickHeight);
SurfaceCanvas canvas(settings.dialTickWidth + settings.margin * 2,
settings.dialTickHeight + settings.margin * 2);
const GuiField cracks = makeVoronoiCrackField(canvas.width(), canvas.height(), 8, seed);
const SdfFunction body = roundedBox(corner(margin, margin),
corner(margin + width, margin + height), width * 0.30f);
paintRaised(canvas, body, tinted(stoneStyle(StonePalette::Deep, seed), settings.faceTint),
&cracks, 1.3f, 0.7f);
paintGold(canvas, outline(body, 1.2f, 0.0f), seed + 1u);
return canvas;
}

/// @brief A dial needle: a tapered gold blade, generated as an angled sprite.
SurfaceCanvas paintDialNeedle(const GuiAtlasSettings& settings, std::uint32_t seed)
{
const float margin = static_cast<float>(settings.margin);
const float width = static_cast<float>(settings.dialNeedleWidth);
const float height = static_cast<float>(settings.dialNeedleHeight);
SurfaceCanvas canvas(settings.dialNeedleWidth + settings.margin * 2,
settings.dialNeedleHeight + settings.margin * 2);
const std::array<glm::fvec2, 4> blade = {
corner(margin + width * 0.5f, margin),
corner(margin + width * 0.82f, margin + height * 0.55f),
corner(margin + width * 0.5f, margin + height),
corner(margin + width * 0.18f, margin + height * 0.55f)
};
paintGold(canvas, polygon(std::span<const glm::fvec2>(blade)), seed);
return canvas;
}

/// @brief The rotary face: stone, an embossed outer ring and a recessed centre - no gem.
SurfaceCanvas paintDialFace(const GuiAtlasSettings& settings, std::uint32_t seed)


{
const float margin = static_cast<float>(settings.margin);
const float size = static_cast<float>(settings.dialSize);
SurfaceCanvas canvas(settings.dialSize + settings.margin * 2,
settings.dialSize + settings.margin * 2);
const glm::fvec2 centre = corner(margin + size * 0.5f, margin + size * 0.5f);
const GuiField cracks = makeVoronoiCrackField(canvas.width(), canvas.height(), 16, seed);
const float outerRadius = size * 0.47f;
paintRaised(canvas, circle(centre, outerRadius),
tinted(stoneStyle(StonePalette::Blue, seed), settings.faceTint), &cracks, 3.0f, 0.85f);
paintSunken(canvas, circle(centre, outerRadius * 0.70f),
tinted(stoneStyle(StonePalette::Navy, seed + 1u), settings.faceTint), &cracks, 2.6f, 0.9f);
paintRaised(canvas, circle(centre, outerRadius * 0.20f),
tinted(stoneStyle(StonePalette::Steel, seed + 2u), settings.faceTint), &cracks, 1.8f, 0.8f);
paintGold(canvas, outline(circle(centre, outerRadius), 2.0f, 0.0f), seed + 3u);
return canvas;
}

SurfaceCanvas paintSliderThumb(const GuiAtlasSettings& settings, std::uint32_t seed)
{
const float margin = static_cast<float>(settings.margin);
SurfaceCanvas canvas(settings.thumbWidth + settings.margin * 2,
settings.thumbHeight + settings.margin * 2);
paintGem(canvas,
corner(margin + static_cast<float>(settings.thumbWidth) * 0.5f,
margin + static_cast<float>(settings.thumbHeight) * 0.5f),
static_cast<float>(settings.thumbWidth) * 0.45f,
static_cast<float>(settings.thumbHeight) * 0.46f, seed);
return canvas;
}

/// @brief The volume fader's body: a square-cornered slab with the groove near its bottom edge.
///
/// The reference's `elWedge` bakes the gold wedge *and* the gem into the image, because it produces
/// one static sheet. A control cannot use a baked value, so the recipe is split: the slab and its
/// groove are here, the wedge is @ref paintWedgeFill, and the gem is the shared
/// @ref paintSliderThumb. The three line up because they are painted at the same size.
SurfaceCanvas paintWedgeTrack(const GuiAtlasSettings& settings, std::uint32_t seed)
{
const float margin = static_cast<float>(settings.margin);
const float width = static_cast<float>(settings.wedgeWidth);
const float height = static_cast<float>(settings.wedgeHeight);
SurfaceCanvas canvas(settings.wedgeWidth + settings.margin * 2,
settings.wedgeHeight + settings.margin * 2);
const GuiField cracks = makeVoronoiCrackField(canvas.width(), canvas.height(), 18, seed);
paintRaised(canvas,
roughen(roundedBox(corner(margin, margin), corner(margin + width, margin + height), 3.0f),
0.6f, 0.15f, seed),
tinted(stoneStyle(StonePalette::Deep, seed), settings.faceTint), &cracks, 3.0f, 0.8f);
const SdfFunction groove = roundedBox(corner(margin + 8.0f, margin + height * 0.58f),
corner(margin + width - 8.0f, margin + height * 0.86f), 2.0f);
paintSunken(canvas, groove,
tinted(stoneStyle(StonePalette::Void, seed + 1u), settings.faceTint), &cracks, 2.0f, 0.7f);
paintGold(canvas, outline(groove, 2.2f, 0.0f), seed + 2u);
return canvas;
}

/// @brief The gold wedge alone, on a transparent background, spanning its host's full width.
///
/// Drawn *over* a @ref paintWedgeTrack and revealed by cropping: the widget hands the renderer a
/// UV window that starts at the minimum end and stops at the current value, so the wedge fills up
/// instead of sliding. Transparent pixels elsewhere are what let one image be both the level and
/// the decoration.
SurfaceCanvas paintWedgeFill(const GuiAtlasSettings& settings, std::uint32_t seed)
{
const float margin = static_cast<float>(settings.margin);
const float width = static_cast<float>(settings.wedgeWidth);
const float height = static_cast<float>(settings.wedgeHeight);
SurfaceCanvas canvas(settings.wedgeWidth + settings.margin * 2,
settings.wedgeHeight + settings.margin * 2);
// The reference's quadrilateral, rising from the lower-left edge to the upper-right one.
const std::array<glm::fvec2, 4> wedge = {
corner(margin + 12.0f, margin + height * 0.55f),
corner(margin + width - 12.0f, margin + height * 0.12f),
corner(margin + width - 12.0f, margin + height * 0.36f),
corner(margin + 12.0f, margin + height * 0.58f)
};
paintGold(canvas, polygon(std::span<const glm::fvec2>(wedge)), seed);
return canvas;
}


SurfaceCanvas paintParchment(const GuiAtlasSettings& settings, std::uint32_t seed)
{
const float margin = static_cast<float>(settings.margin);
const float width = static_cast<float>(settings.parchmentWidth);
const float height = static_cast<float>(settings.parchmentHeight);
SurfaceCanvas canvas(settings.parchmentWidth + settings.margin * 2,
settings.parchmentHeight + settings.margin * 2);
const SdfFunction base = roundedBox(corner(margin + 3.0f, margin + 3.0f),
corner(margin + width - 3.0f, margin + height - 3.0f), 3.0f);
// Torn edge: gradient noise displaces the outline, which is what makes the silhouette
// irregular instead of a rectangle. The finest octave stays near 2 px so the edge reads
// as fibre rather than as aliasing.
const SdfFunction torn = [base, seed](glm::fvec2 position) {
const float macro = Euph::Util::Noise::latticeGradientFbm2D(position.x * 0.07f,
position.y * 0.07f, seed, 4) - 0.5f;
const float micro = Euph::Util::Noise::latticeGradientFbm2D(position.x * 0.22f,
position.y * 0.22f, seed + 3u, 2) - 0.5f;
return base(position) + macro * 11.0f + micro * 2.4f;
};
PaintOptions options;
options.bevel = 2.0f;
options.slope = 0.6f;
canvas.paint(torn, parchmentMaterial(seed), options);

const SdfFunction band = outline(roundedBox(corner(margin + 17.0f, margin + 17.0f),
corner(margin + width - 17.0f, margin + height - 17.0f), 2.0f),
7.0f, 0.0f);
const SurfaceMaterial rope = [](glm::fvec2 position, float distance) -> MaterialSample {
const float strand = position.x + position.y;
const float weave = (std::sin(strand * 0.82f) + 1.0f) * 0.25f + 0.5f;
MaterialSample sample;
sample.albedo = std::fabs(distance) > 2.3f
? glm::fvec3(0.290f, 0.173f, 0.078f)
: glm::mix(glm::fvec3(0.353f, 0.216f, 0.102f), glm::fvec3(0.753f, 0.557f, 0.337f),
weave);
return sample;
};
PaintOptions bandOptions;
bandOptions.bevel = 0.8f;
bandOptions.slope = 0.25f;
canvas.paint(band, rope, bandOptions);
return canvas;
}

SurfaceCanvas paintBar(const GuiAtlasSettings& settings, std::uint32_t seed)
{
const float margin = static_cast<float>(settings.margin);
const float width = static_cast<float>(settings.barWidth);
const float height = static_cast<float>(settings.barHeight);
SurfaceCanvas canvas(settings.barWidth + settings.margin * 2,
settings.barHeight + settings.margin * 2);
const GuiField cracks = makeVoronoiCrackField(canvas.width(), canvas.height(), 18, seed);
paintRaised(canvas,
roughen(roundedBox(corner(margin, margin), corner(margin + width, margin + height), 2.0f),
0.6f, 0.1f, seed),
tinted(stoneStyle(StonePalette::Blue, seed), settings.faceTint), &cracks, 3.0f, 0.85f);
paintSunken(canvas, roundedBox(corner(margin + 5.0f, margin + 5.0f),
corner(margin + width - 5.0f, margin + height - 5.0f), 1.0f),
tinted(stoneStyle(StonePalette::Void, seed + 1u), settings.faceTint), &cracks, 3.6f, 0.95f);
return canvas;
}

/// @brief Paints a gold glyph with a soft glow, the way every arrow and triangle here is made.
void paintGoldGlyph(SurfaceCanvas& canvas, const SdfFunction& glyph, std::uint32_t seed)
{
canvas.glow(glyph, glm::fvec3(1.0f, 0.760f, 0.240f), 4.0f, 0.30f);
paintGold(canvas, glyph, seed, false);
canvas.glow(glyph, glm::fvec3(1.0f, 0.878f, 0.502f), 1.2f, 0.30f);
}

/// @brief Radio glyph: a round stone bezel, a sunken well and a gem core when selected.
SurfaceCanvas paintRadio(const GuiAtlasSettings& settings, std::uint32_t seed, bool checked)
{
const float margin = static_cast<float>(settings.margin);
const float size = static_cast<float>(settings.radioSize);
SurfaceCanvas canvas(settings.radioSize + settings.margin * 2,
 settings.radioSize + settings.margin * 2);
const GuiField cracks = makeVoronoiCrackField(canvas.width(), canvas.height(), 12, seed);
const glm::fvec2 centre = corner(margin + size * 0.5f, margin + size * 0.5f);
const SdfFunction rim = circle(centre, size * 0.5f);
paintRaised(canvas, rim, tinted(stoneStyle(StonePalette::Steel, seed), settings.faceTint), &cracks, 2.6f, 0.8f);
paintSunken(canvas, circle(centre, size * 0.5f - 4.4f),
tinted(stoneStyle(StonePalette::Navy, seed + 1u), settings.faceTint), &cracks, 2.0f, 0.7f);
if (!checked) return canvas;
paintGold(canvas, outline(rim, 2.0f, -1.2f), seed + 2u);
const float coreRadius = size * 0.19f;
canvas.glow(circle(centre, coreRadius), glm::fvec3(1.0f, 0.659f, 0.125f), 6.0f, 0.55f);
PaintOptions options;
options.bevel = coreRadius * 0.7f;
options.slope = 1.0f;
canvas.paint(circle(centre, coreRadius),
 gemMaterial(glm::fvec3(0.557f, 0.0f, 0.078f), glm::fvec3(1.0f, 0.227f, 0.282f),
 coreRadius), options);
return canvas;
}

/// @brief Scroll/spin arrow: a stone button with a solid gold triangle on it.
SurfaceCanvas paintArrow(const GuiAtlasSettings& settings, std::uint32_t seed, bool up)
{
const float margin = static_cast<float>(settings.margin);
const float width = static_cast<float>(settings.arrowWidth);
const float height = static_cast<float>(settings.arrowHeight);
SurfaceCanvas canvas(settings.arrowWidth + settings.margin * 2,
 settings.arrowHeight + settings.margin * 2);
const GuiField cracks = makeVoronoiCrackField(canvas.width(), canvas.height(), 12, seed);
paintRaised(canvas, roundedBox(corner(margin, margin), corner(margin + width, margin + height), 3.0f),
tinted(stoneStyle(StonePalette::Steel, seed), settings.faceTint), &cracks, 3.0f, 0.85f);
// The triangle is inset so the stone bevel stays visible all the way round.
const float centreX = margin + width * 0.5f;
const float tip = margin + height * (up ? 0.28f : 0.72f);
const float base = margin + height * (up ? 0.70f : 0.30f);
const float halfWidth = width * 0.26f;
const std::array<glm::fvec2, 3> points = { corner(centreX, tip), corner(centreX + halfWidth, base),
  corner(centreX - halfWidth, base) };
paintGoldGlyph(canvas, polygon(std::span<const glm::fvec2>(points)), seed + 1u);
return canvas;
}

/// @brief Dropdown marker: the small button a combo box shows on its right, pointing @p up or down.
///
/// The tile is *all* button: no transparent margin. A marker is sized from the strip it has to fill,
/// and a margin spends a third of that strip on nothing - which is exactly what a viewer reports as
/// "the arrow is too small". `triangleSize` is therefore the whole tile, and the widget can keep the
/// aspect ratio from `ThemeSkin::sourceSize` and get the art it measured at the size it asked for.
SurfaceCanvas paintTriangle(const GuiAtlasSettings& settings, std::uint32_t seed, bool up)
{
const float size = static_cast<float>(settings.triangleSize);
SurfaceCanvas canvas(settings.triangleSize, settings.triangleSize);
const GuiField cracks = makeVoronoiCrackField(canvas.width(), canvas.height(), 10, seed);
paintRaised(canvas, roundedBox(corner(0.8f, 0.8f), corner(size - 0.8f, size - 0.8f), 3.0f),
tinted(stoneStyle(StonePalette::Steel, seed), settings.faceTint), &cracks, 1.8f, 0.85f);
// The glyph is the point of the tile, so it gets the room: a sunken field of its own would leave a
// two-pixel stone ring around an even smaller triangle, which is the bug this marker just had.
const float centreX = size * 0.5f;
const float tip = size * (up ? 0.20f : 0.80f);
const float base = size * (up ? 0.74f : 0.26f);
const float halfWidth = size * 0.30f;
const std::array<glm::fvec2, 3> points = { corner(centreX, tip), corner(centreX + halfWidth, base),
  corner(centreX - halfWidth, base) };
paintGoldGlyph(canvas, polygon(std::span<const glm::fvec2>(points)), seed + 2u);
return canvas;
}

/// @brief Vertical scroll groove: a stone column with a sunken, gold-trimmed channel.
SurfaceCanvas paintScrollTrack(const GuiAtlasSettings& settings, std::uint32_t seed)
{
const float margin = static_cast<float>(settings.margin);
const float width = static_cast<float>(settings.scrollTrackWidth);
const float height = static_cast<float>(settings.scrollTrackHeight);
SurfaceCanvas canvas(settings.scrollTrackWidth + settings.margin * 2,
 settings.scrollTrackHeight + settings.margin * 2);
const GuiField cracks = makeVoronoiCrackField(canvas.width(), canvas.height(), 16, seed);
paintRaised(canvas, roundedBox(corner(margin, margin), corner(margin + width, margin + height), 6.0f),
tinted(stoneStyle(StonePalette::Deep, seed), settings.faceTint), &cracks, 2.8f, 0.8f);
const float insetX = width * 0.32f;
const SdfFunction groove = roundedBox(corner(margin + insetX, margin + 10.0f),
 corner(margin + width - insetX, margin + height - 10.0f),
 insetX);
paintSunken(canvas, groove, tinted(stoneStyle(StonePalette::Void, seed + 1u), settings.faceTint), &cracks, 2.0f, 0.7f);
paintGold(canvas, outline(groove, 2.0f, 0.0f), seed + 2u);
return canvas;
}

/// @brief Vertical scroll handle: a stone pill with a gold band at each end.
SurfaceCanvas paintScrollThumb(const GuiAtlasSettings& settings, std::uint32_t seed)
{
const float margin = static_cast<float>(settings.margin);
const float width = static_cast<float>(settings.scrollThumbWidth);
const float height = static_cast<float>(settings.scrollThumbHeight);
SurfaceCanvas canvas(settings.scrollThumbWidth + settings.margin * 2,
 settings.scrollThumbHeight + settings.margin * 2);
const GuiField cracks = makeVoronoiCrackField(canvas.width(), canvas.height(), 10, seed);
const SdfFunction body = roundedBox(corner(margin, margin), corner(margin + width, margin + height),
width * 0.45f);
paintRaised(canvas, body, tinted(stoneStyle(StonePalette::Rim, seed), settings.faceTint), &cracks, 2.6f, 0.85f);
const float band = 4.0f;
paintGold(canvas, roundedBox(corner(margin + 3.0f, margin + band),
 corner(margin + width - 3.0f, margin + band + 1.8f), 1.0f),
  seed + 1u, false);
paintGold(canvas, roundedBox(corner(margin + 3.0f, margin + height - band - 1.8f),
 corner(margin + width - 3.0f, margin + height - band), 1.0f),
  seed + 2u, false);
return canvas;
}

/// @brief Tab face: a trapezoid that is wider at the bottom, so it reads as part of a strip.
SurfaceCanvas paintTab(const GuiAtlasSettings& settings, std::uint32_t seed, bool active)
{
const float margin = static_cast<float>(settings.margin);
const float width = static_cast<float>(settings.tabWidth);
const float height = static_cast<float>(settings.tabHeight);
SurfaceCanvas canvas(settings.tabWidth + settings.margin * 2,
 settings.tabHeight + settings.margin * 2);
const GuiField cracks = makeVoronoiCrackField(canvas.width(), canvas.height(), 14, seed);
const float slant = height * 0.42f;
const std::array<glm::fvec2, 4> outlinePoints = {
corner(margin, margin + height), corner(margin + slant, margin),
corner(margin + width - slant, margin), corner(margin + width, margin + height)
};
const SdfFunction body = roughen(polygon(std::span<const glm::fvec2>(outlinePoints)), 0.7f, 0.15f, seed);
const GuiStoneStyle style = active ? tinted(stoneStyle(StonePalette::Deep, seed), settings.faceTint)
   : dimStone(tinted(stoneStyle(StonePalette::Navy, seed), settings.faceTint), 0.85f);
paintRaised(canvas, body, style, &cracks, bevelWidth(settings, 3.2f), 0.85f);
if (active) {
// The selected tab carries the gold trim and a lit field; the others stay quiet.
paintGold(canvas, outline(body, 2.0f, -1.4f), seed + 1u);
PaintOptions options;
options.bevel = 1.2f;
options.slope = 0.4f;
canvas.paint(inset(body, 6.0f), flatMaterial(glm::fvec3(0.100f, 0.135f, 0.243f)), options);
}
return canvas;
}

/// @brief Wide frame with a deep recessed field: a portrait slot or a text area.
SurfaceCanvas paintFrameText(const GuiAtlasSettings& settings, std::uint32_t seed)
{
const float margin = static_cast<float>(settings.margin);
const float width = static_cast<float>(settings.frameWidth);
const float height = static_cast<float>(settings.frameHeight);
SurfaceCanvas canvas(settings.frameWidth + settings.margin * 2,
 settings.frameHeight + settings.margin * 2);
const GuiField cracks = makeVoronoiCrackField(canvas.width(), canvas.height(), 24, seed);
const SdfFunction body = roughen(
roundedBox(corner(margin, margin), corner(margin + width, margin + height), 5.0f), 1.1f,
0.12f, seed);
paintRaised(canvas, body, tinted(stoneStyle(StonePalette::Blue, seed), settings.faceTint), &cracks, bevelWidth(settings, 3.2f), 0.85f);
paintGold(canvas, outline(inset(body, 7.0f), 1.8f, 0.0f), seed + 1u);
const SdfFunction field = inset(body, 12.0f);
paintSunken(canvas, field, tinted(stoneStyle(StonePalette::Void, seed + 2u), settings.faceTint), &cracks, 3.0f, 0.9f);
paintGold(canvas, outline(field, 1.4f, -2.0f), seed + 3u, false);
return canvas;
}

/// @brief Inventory grid: a stone backing plate, a nameplate strip and a grid of wells.
SurfaceCanvas paintSlotGroup(const GuiAtlasSettings& settings, std::uint32_t seed)
{
const float margin = static_cast<float>(settings.margin);
const float well = static_cast<float>(settings.slotSize);
const float pad = 12.0f;
const float gap = 8.0f;
const float nameHeight = 22.0f;
const float columns = static_cast<float>(std::max(settings.slotGroupColumns, 1u));
const float rows = static_cast<float>(std::max(settings.slotGroupRows, 1u));
const float width = pad * 2.0f + columns * well + (columns - 1.0f) * gap;
const float height = pad * 2.0f + nameHeight + 10.0f + rows * well + (rows - 1.0f) * gap;
SurfaceCanvas canvas(static_cast<std::uint32_t>(width) + settings.margin * 2,
 static_cast<std::uint32_t>(height) + settings.margin * 2);
const GuiField cracks = makeVoronoiCrackField(canvas.width(), canvas.height(), 26, seed);
const SdfFunction body = roughen(
roundedBox(corner(margin, margin), corner(margin + width, margin + height), 6.0f), 1.2f,
0.12f, seed);
paintRaised(canvas, body, tinted(stoneStyle(StonePalette::Blue, seed), settings.faceTint), &cracks, bevelWidth(settings, 3.6f), 0.85f);

// Nameplate: the same recessed field a title plate uses, so a caption reads on it.
const SdfFunction name = roundedBox(corner(margin + pad, margin + pad),
corner(margin + width - pad, margin + pad + nameHeight), 2.0f);
paintSunken(canvas, name, dimStone(tinted(stoneStyle(StonePalette::Deep, seed + 1u), settings.faceTint), 0.6f), &cracks, 2.4f,
0.8f);
paintGold(canvas, outline(name, 1.4f, -1.6f), seed + 2u, false);

// Wells: a raised rim and a sunken face each, the same pair a loose slot uses.
const float wellsTop = margin + pad + nameHeight + 10.0f;
for (std::uint32_t row = 0; row < settings.slotGroupRows; ++row) {
for (std::uint32_t column = 0; column < settings.slotGroupColumns; ++column) {
const float left = margin + pad + static_cast<float>(column) * (well + gap);
const float top = wellsTop + static_cast<float>(row) * (well + gap);
paintRaised(canvas, roundedBox(corner(left, top), corner(left + well, top + well), 1.5f),
tinted(stoneStyle(StonePalette::Rim, seed), settings.faceTint), &cracks, 1.5f, 0.6f);
const float rim = 3.6f;
paintSunken(canvas, roundedBox(corner(left + rim, top + rim),
  corner(left + well - rim, top + well - rim), 1.0f),
tinted(stoneStyle(StonePalette::Slot, seed + 3u), settings.faceTint), &cracks, 3.2f, 0.9f);
}
}
return canvas;
}

/// @brief Nine-sliceable window edge: a beveled stone plank with a gold inlay.
SurfaceCanvas paintBorderStrip(const GuiAtlasSettings& settings, std::uint32_t seed)
{
const float margin = static_cast<float>(settings.margin);
const float length = static_cast<float>(settings.borderStripLength);
const float thickness = static_cast<float>(settings.borderStripThickness);
SurfaceCanvas canvas(settings.borderStripLength + settings.margin * 2,
 settings.borderStripThickness + settings.margin * 2);
const GuiField cracks = makeVoronoiCrackField(canvas.width(), canvas.height(), 14, seed);
const SdfFunction body = roughen(
roundedBox(corner(margin, margin), corner(margin + length, margin + thickness), 2.0f),
0.6f, 0.12f, seed);
paintRaised(canvas, body, tinted(stoneStyle(StonePalette::Deep, seed), settings.faceTint), &cracks, 2.6f, 0.8f);
paintGold(canvas, outline(inset(body, 3.5f), 1.6f, 0.0f), seed + 1u, false);
return canvas;
}

/// @brief Icon tile: a slot frame with a gem medallion in the middle.
SurfaceCanvas paintGemTile(const GuiAtlasSettings& settings, std::uint32_t seed)
{
const float margin = static_cast<float>(settings.margin);
const float size = static_cast<float>(settings.tileSize);
SurfaceCanvas canvas(settings.tileSize + settings.margin * 2,
 settings.tileSize + settings.margin * 2);
const GuiField cracks = makeVoronoiCrackField(canvas.width(), canvas.height(), 12, seed);
paintRaised(canvas, roundedBox(corner(margin, margin), corner(margin + size, margin + size), 2.0f),
tinted(stoneStyle(StonePalette::Rim, seed), settings.faceTint), &cracks, 2.0f, 0.7f);
const float border = 4.0f;
paintSunken(canvas, roundedBox(corner(margin + border, margin + border),
  corner(margin + size - border, margin + size - border), 1.0f),
tinted(stoneStyle(StonePalette::Slot, seed + 1u), settings.faceTint), &cracks, 2.6f, 0.9f);
paintGem(canvas, corner(margin + size * 0.5f, margin + size * 0.5f), size * 0.20f,
 size * 0.26f, seed + 2u);
return canvas;
}

/// @brief Window-corner ornament: a compact raised stone square with a gold inner rule.
SurfaceCanvas paintWindowCorner(const GuiAtlasSettings& settings, std::uint32_t seed)
{
const float margin = static_cast<float>(settings.margin);
const float size = static_cast<float>(std::max(settings.tileSize, 16u));
SurfaceCanvas canvas(static_cast<std::uint32_t>(size) + settings.margin * 2,
 static_cast<std::uint32_t>(size) + settings.margin * 2);
const GuiField cracks = makeVoronoiCrackField(canvas.width(), canvas.height(), 10, seed);
const SdfFunction body = roundedBox(corner(margin, margin), corner(margin + size, margin + size), 3.0f);
paintRaised(canvas, body, tinted(stoneStyle(StonePalette::Deep, seed), settings.faceTint), &cracks, 2.6f, 0.8f);
paintSunken(canvas, inset(body, 8.0f), dimStone(tinted(stoneStyle(StonePalette::Void, seed + 1u), settings.faceTint), 0.65f),
&cracks, 2.0f, 0.8f);
paintGold(canvas, outline(inset(body, 4.0f), 1.6f, 0.0f), seed + 2u, false);
return canvas;
}

/// @brief One generated element waiting to be packed.
struct PendingElement {
GuiAtlasPart part = GuiAtlasPart::Panel;
GuiAtlasSlice slice;
Gfx::Rgba8Image image;
int mirrorOf = -1;
bool flipHorizontal = false;
bool flipVertical = false;
};

/// @brief True when one image is an exact mirror of another on the requested axes.
bool isExactMirror(const Gfx::Rgba8Image& source, const Gfx::Rgba8Image& candidate,
		bool horizontal, bool vertical)
{
	const auto sourceDim = source.getDimensions();
	const auto candidateDim = candidate.getDimensions();
	if (sourceDim.width != candidateDim.width || sourceDim.height != candidateDim.height) return false;
	const auto a = source.getPixels();
	const auto b = candidate.getPixels();
	for (std::uint32_t y = 0; y < sourceDim.height; ++y) {
		const std::uint32_t cy = vertical ? sourceDim.height - 1u - y : y;
		for (std::uint32_t x = 0; x < sourceDim.width; ++x) {
			const std::uint32_t cx = horizontal ? sourceDim.width - 1u - x : x;
			const auto& left = a[std::size_t(y) * sourceDim.width + x];
			const auto& right = b[std::size_t(cy) * candidateDim.width + cx];
			if (left.r != right.r || left.g != right.g || left.b != right.b || left.a != right.a) return false;
		}
	}
	return true;
}


/// @brief Alpha-composites a shaded element into the atlas.
void blitImage(Gfx::Rgba8Image& atlas, const Gfx::Rgba8Image& source, std::uint32_t x, std::uint32_t y)
{
	// The blending rule and the 8-bit quantisation are the shared image helper's, so the
	// icon atlas and this one stamp elements the same way.
	Gfx::blitOver(atlas, source, glm::uvec2(x, y));
}

} // namespace

const char* guiAtlasPartName(GuiAtlasPart part) noexcept
{
const auto index = static_cast<std::size_t>(part);
return index < PartNames.size() ? PartNames[index] : "";
}

bool parseGuiAtlasPart(std::string_view name, GuiAtlasPart& part) noexcept
{
for (std::size_t index = 0; index < PartNames.size(); ++index) {
if (name == PartNames[index]) {
part = static_cast<GuiAtlasPart>(index);
return true;
}
}
return false;
}

const GuiAtlasRect* GuiAtlas::find(GuiAtlasPart part) const noexcept
{
for (const GuiAtlasRect& rectangle : parts) {
if (rectangle.part == part) return &rectangle;
}
return nullptr;
}

std::vector<std::string> validateGuiAtlas(const GuiAtlas& atlas)
{
std::vector<std::string> problems;
const Euph::Media::Image::ImageDimensions dimensions = atlas.image.getDimensions();
if (dimensions.width == 0 || dimensions.height == 0) {
problems.push_back("gui atlas: the image is empty");
return problems;
}
std::vector<GuiAtlasPart> seen;
for (const GuiAtlasRect& rectangle : atlas.parts) {
const std::string name = guiAtlasPartName(rectangle.part);
if (!rectangle.isValid()) {
problems.push_back("gui atlas: part '" + name + "' has an empty rectangle");
}
if (rectangle.x > dimensions.width || rectangle.y > dimensions.height
|| rectangle.width > dimensions.width - rectangle.x
|| rectangle.height > dimensions.height - rectangle.y) {
problems.push_back("gui atlas: part '" + name + "' lies outside the image");
}
if (!rectangle.slice.fits(rectangle.width, rectangle.height)) {
problems.push_back("gui atlas: part '" + name
+ "' has nine-slice bands larger than its rectangle");
}
if (std::find(seen.begin(), seen.end(), rectangle.part) != seen.end()) {
problems.push_back("gui atlas: duplicate part '" + name + "'");
}
seen.push_back(rectangle.part);
}
return problems;
}

namespace {

void applyStylePresetGrade(Gfx::Rgba8Image& image, GuiAtlasStylePreset preset) noexcept
{
	if (preset == GuiAtlasStylePreset::CrpgStone) {
		return;
	}
	const std::span<Euph::Media::Image::PixelRGBA_U8> pixels = image.getPixels();
	for (Euph::Media::Image::PixelRGBA_U8& p : pixels) {
		if (p.a == 0) continue;
		const float r = float(p.r) / 255.0f;
		const float g = float(p.g) / 255.0f;
		const float b = float(p.b) / 255.0f;
		const float lum = 0.299f * r + 0.587f * g + 0.114f * b;
		float nr = r;
		float ng = g;
		float nb = b;
		if (preset == GuiAtlasStylePreset::Parchment) {
			nr = std::clamp(0.28f + lum * 0.72f + r * 0.14f, 0.0f, 1.0f);
			ng = std::clamp(0.22f + lum * 0.64f + g * 0.10f, 0.0f, 1.0f);
			nb = std::clamp(0.10f + lum * 0.44f, 0.0f, 1.0f);
		} else if (preset == GuiAtlasStylePreset::TacticalMilitary) {
			nr = std::clamp(lum * 0.62f + r * 0.12f, 0.0f, 1.0f);
			ng = std::clamp(lum * 0.74f + g * 0.16f + 0.03f, 0.0f, 1.0f);
			nb = std::clamp(lum * 0.50f + b * 0.06f, 0.0f, 1.0f);
		} else if (preset == GuiAtlasStylePreset::SciFiHolo) {
			nr = std::clamp(lum * 0.24f + r * 0.10f, 0.0f, 1.0f);
			ng = std::clamp(lum * 0.78f + g * 0.22f + 0.04f, 0.0f, 1.0f);
			nb = std::clamp(lum * 0.96f + b * 0.30f + 0.08f, 0.0f, 1.0f);
		}
		p.r = static_cast<std::uint8_t>(std::round(nr * 255.0f));
		p.g = static_cast<std::uint8_t>(std::round(ng * 255.0f));
		p.b = static_cast<std::uint8_t>(std::round(nb * 255.0f));
	}
}

} // namespace

GuiAtlas buildGuiAtlas(const GuiAtlasSettings& rawSettings)
{
GuiAtlas atlas;
if (rawSettings.atlasWidth == 0) return atlas;

GuiAtlasSettings settings = rawSettings;
if (settings.stylePreset == GuiAtlasStylePreset::Parchment) {
	if (settings.bevelWidth <= 0.0f) settings.bevelWidth = 1.8f;
	if (settings.faceTint == glm::fvec3(1.0f)) settings.faceTint = glm::fvec3(1.42f, 1.30f, 0.96f);
} else if (settings.stylePreset == GuiAtlasStylePreset::TacticalMilitary) {
	if (settings.bevelWidth <= 0.0f) settings.bevelWidth = 1.5f;
	if (settings.faceTint == glm::fvec3(1.0f)) settings.faceTint = glm::fvec3(0.80f, 0.94f, 0.72f);
} else if (settings.stylePreset == GuiAtlasStylePreset::SciFiHolo) {
	if (settings.bevelWidth <= 0.0f) settings.bevelWidth = 1.2f;
	if (settings.faceTint == glm::fvec3(1.0f)) settings.faceTint = glm::fvec3(0.46f, 1.16f, 1.48f);
}

std::vector<PendingElement> elements;
elements.reserve(GuiAtlasPartCount);
const auto add = [&elements, &settings](GuiAtlasPart part, SurfaceCanvas&& canvas,
 GuiAtlasSlice slice = {}) {
// Emblems are part of the element: they are chased in before the canvas is shaded, so the
// inlay shares the element's bevel, gloss and drop shadow.
paintEmblems(canvas, part, settings);
PendingElement element;
element.part = part;
element.slice = fittedSlice(slice, canvas.width(), canvas.height());
element.image = canvas.shade();
elements.push_back(std::move(element));
};

// Every recipe seeds itself from the caller's seed plus a fixed offset, so the
// same @ref GuiAtlasSettings always produces the same atlas byte for byte.
const std::uint32_t seed = settings.seed;
add(GuiAtlasPart::Panel, paintPanel(settings, seed), GuiAtlasSlice{22,22,22,22});
add(GuiAtlasPart::ButtonIdle, paintButton(settings, seed + 1u, 0), GuiAtlasSlice{12,12,12,12});
add(GuiAtlasPart::ButtonHover, paintButton(settings, seed + 2u, 1), GuiAtlasSlice{12,12,12,12});
add(GuiAtlasPart::ButtonPressed, paintButton(settings, seed + 3u, 2), GuiAtlasSlice{12,12,12,12});
add(GuiAtlasPart::ButtonDisabled, paintButton(settings, seed + 4u, 3), GuiAtlasSlice{12,12,12,12});
add(GuiAtlasPart::Slot, paintSlot(settings, seed + 5u));
add(GuiAtlasPart::TitlePlate, paintTitlePlate(settings, seed + 6u), GuiAtlasSlice{30,14,30,14});
add(GuiAtlasPart::CheckboxEmpty, paintCheckbox(settings, seed + 7u, false));
add(GuiAtlasPart::CheckboxChecked, paintCheckbox(settings, seed + 8u, true));
add(GuiAtlasPart::SliderTrack, paintSliderTrack(settings, seed + 9u), GuiAtlasSlice{16,12,16,12});
add(GuiAtlasPart::SliderThumb, paintSliderThumb(settings, seed + 10u));
add(GuiAtlasPart::SliderTrackPlain, paintSliderTrackPlain(settings, seed + 9u), GuiAtlasSlice{16,12,16,12});
add(GuiAtlasPart::SliderTrackVertical, paintSliderTrackVertical(settings, seed + 29u), GuiAtlasSlice{12,16,12,16});
add(GuiAtlasPart::SliderTrackVerticalPlain, paintSliderTrackVerticalPlain(settings, seed + 30u), GuiAtlasSlice{12,16,12,16});
add(GuiAtlasPart::SliderDetentHorizontal, paintSliderDetent(settings, seed + 31u, false));
add(GuiAtlasPart::SliderDetentVertical, paintSliderDetent(settings, seed + 32u, true));
add(GuiAtlasPart::DialFace, paintDialFace(settings, seed + 33u));
add(GuiAtlasPart::DialTick, paintDialTick(settings, seed + 34u));
add(GuiAtlasPart::DialNeedle, paintDialNeedle(settings, seed + 35u));
add(GuiAtlasPart::SliderWedgeTrack, paintWedgeTrack(settings, seed + 26u));
add(GuiAtlasPart::SliderWedgeFill, paintWedgeFill(settings, seed + 27u));
add(GuiAtlasPart::Parchment, paintParchment(settings, seed + 11u));
add(GuiAtlasPart::Bar, paintBar(settings, seed + 12u), GuiAtlasSlice{10,10,10,10});
add(GuiAtlasPart::RadioEmpty, paintRadio(settings, seed + 13u, false));
add(GuiAtlasPart::RadioChecked, paintRadio(settings, seed + 14u, true));
add(GuiAtlasPart::ArrowUp, paintArrow(settings, seed + 15u, true));
add(GuiAtlasPart::ArrowDown, paintArrow(settings, seed + 16u, false));
add(GuiAtlasPart::TriDown, paintTriangle(settings, seed + 17u, false));
add(GuiAtlasPart::TriUp, paintTriangle(settings, seed + 28u, true));
add(GuiAtlasPart::ScrollTrack, paintScrollTrack(settings, seed + 18u), GuiAtlasSlice{8,8,8,8});
add(GuiAtlasPart::ScrollThumb, paintScrollThumb(settings, seed + 19u));
add(GuiAtlasPart::TabActive, paintTab(settings, seed + 20u, true));
add(GuiAtlasPart::TabInactive, paintTab(settings, seed + 21u, false));
add(GuiAtlasPart::FrameText, paintFrameText(settings, seed + 22u), GuiAtlasSlice{14,14,14,14});
add(GuiAtlasPart::SlotGroup, paintSlotGroup(settings, seed + 23u), GuiAtlasSlice{16,16,16,16});
add(GuiAtlasPart::BorderStrip, paintBorderStrip(settings, seed + 24u), GuiAtlasSlice{16,16,16,16});
add(GuiAtlasPart::GemTile, paintGemTile(settings, seed + 25u), GuiAtlasSlice{10,10,10,10});
	add(GuiAtlasPart::WindowCorner, paintWindowCorner(settings, seed + 41u));

	// Tallest first keeps the rows tight, and the builder grows the height instead of
	// requiring a hand-tuned sheet size. The layout rule itself is `packRectangles()` from
	// `LteRectPacking.hpp`, which also carries the other families and heuristics the survey
	// defines; `shelfPack()` is its next-fit shelf configuration.
	std::stable_sort(elements.begin(), elements.end(),
					 [](const PendingElement& left, const PendingElement& right) {
						 return left.image.getDimensions().height > right.image.getDimensions().height;
					 });
	// Deduplicate parts that are exact mirrors of an earlier part; the manifest entry keeps
	// its own name/rect and carries the flip, so only the canonical pixels are packed.
	for (std::size_t index = 0; index < elements.size(); ++index) {
		if (elements[index].mirrorOf >= 0) continue;
		for (std::size_t later = index + 1; later < elements.size(); ++later) {
			if (elements[later].mirrorOf >= 0) continue;
			if (isExactMirror(elements[index].image, elements[later].image, true, false)) {
				elements[later].mirrorOf = static_cast<int>(index);
				elements[later].flipHorizontal = true;
			} else if (isExactMirror(elements[index].image, elements[later].image, false, true)) {
				elements[later].mirrorOf = static_cast<int>(index);
				elements[later].flipVertical = true;
			} else if (isExactMirror(elements[index].image, elements[later].image, true, true)) {
				elements[later].mirrorOf = static_cast<int>(index);
				elements[later].flipHorizontal = true;
				elements[later].flipVertical = true;
			}
		}
	}
	std::vector<std::size_t> packedElements;
	for (std::size_t index = 0; index < elements.size(); ++index) {
		if (elements[index].mirrorOf < 0) packedElements.push_back(index);
	}
	std::vector<glm::uvec2> sizes(packedElements.size());
	for (std::size_t slot = 0; slot < packedElements.size(); ++slot) {
		const Euph::Media::Image::ImageDimensions& dimensions =
			elements[packedElements[slot]].image.getDimensions();
		sizes[slot] = glm::uvec2(dimensions.width, dimensions.height);
	}
	// The generic packer, configured from the settings. The default is the next-fit shelf the
	// builder always used, so an untouched settings struct reproduces the historical sheet; a
	// theme may ask for any other family/heuristic the survey defines.
	std::uint32_t sheetWidth = settings.atlasWidth;
	for (const glm::uvec2& size : sizes)
		sheetWidth = std::max(sheetWidth, size.x);
	RectPackSettings packing;
	packing.family = settings.packFamily;
	packing.heuristic = settings.packHeuristic;
	packing.split = settings.packSplit;
	packing.improvements = settings.packImprovements;
	packing.rotate = settings.packRotate;
	packing.gap = settings.gap;
	packing.binWidth = sheetWidth;
	packing.binHeight = 0;
	const RectPackResult packed = packRectangles(sizes, packing);
	if (!packed.complete) return atlas;
	const std::uint32_t atlasHeight = packed.height;
	if (atlasHeight == 0 || atlasHeight > 0xFFFFu) return atlas;

	std::vector<GuiAtlasRect> rectangles(elements.size());
	for (std::size_t slot = 0; slot < packedElements.size(); ++slot) {
		const std::size_t index = packedElements[slot];
		GuiAtlasRect& rectangle = rectangles[index];
		rectangle.part = elements[index].part;
		rectangle.x = packed.placements[slot].x;
		rectangle.y = packed.placements[slot].y;
		rectangle.width = packed.placements[slot].width;
		rectangle.height = packed.placements[slot].height;
		rectangle.slice = elements[index].slice;
	}
	for (std::size_t index = 0; index < elements.size(); ++index) {
		if (elements[index].mirrorOf < 0) continue;
		const GuiAtlasRect& canonical = rectangles[static_cast<std::size_t>(elements[index].mirrorOf)];
		GuiAtlasRect& rectangle = rectangles[index];
		rectangle = canonical;
		rectangle.part = elements[index].part;
		rectangle.slice = elements[index].slice;
		rectangle.flipHorizontal = elements[index].flipHorizontal;
		rectangle.flipVertical = elements[index].flipVertical;
	}

	atlas.image = Gfx::Rgba8Image(sheetWidth, atlasHeight);
	for (const std::size_t index : packedElements) {
		blitImage(atlas.image, elements[index].image, rectangles[index].x, rectangles[index].y);
	}
	if (settings.stylePreset != GuiAtlasStylePreset::CrpgStone) {
		applyStylePresetGrade(atlas.image, settings.stylePreset);
	}
	atlas.parts = std::move(rectangles);
	return atlas;
}

} // namespace Procedural
} // namespace Lotte
