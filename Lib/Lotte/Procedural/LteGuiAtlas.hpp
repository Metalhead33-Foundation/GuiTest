#ifndef LTEGUIATLAS_HPP
#define LTEGUIATLAS_HPP
/**
 * @file LteGuiAtlas.hpp
 * @brief Builds a whole widget-skin atlas from one seed, with enum-keyed manifests.
 *
 * The element recipes of `Sandbox/slop_advice/gui_procedural_generation/claude/ui_forge.cpp`
 * plus the element types the four reference documents agree on (`grok.md`, `chatgpt.md`,
 * `gemini.md`: arrows, tabs, scroll bars, slot groups, frames), turned into an API a
 * theme can consume:
 * one call produces the atlas image and a manifest that says which rectangle holds
 * which part. Three deliberate differences from the original:
 *
 * - **The manifest is enum-keyed.** The original wrote `atlas.json` with string keys
 *   and a hard-coded layout; here a part is a `GuiAtlasPart`, and the string form
 *   exists only for the theme file that has to name one. That is the project's
 *   "enums over strings" rule applied to the data the GUI actually looks up.
 * - **No file output.** The atlas is an RGBA8 image
 *   (`Lotte::Gfx::Rgba`8Image); saving it is the caller's job and goes through
 *   Euphemy's encoders via `Lotte::Procedural::toDecodeTarget`.
 * - **Sizes are settings, not constants.** The original packed a 1106x826 sheet with
 *   hand-placed coordinates; this builder packs by shelf and takes the element sizes
 *   from `GuiAtlasSettings`, so a theme can ask for a different scale.
 * - **An element can wear an emblem.** `GuiAtlasEmblem` paints one distance payload - usually
 *   a FontPacker `WODI` stored vector image decoded by
 *   `Lotte::Procedural::iconSdfFromStoredVectorImage`, but any `IconSdfView` works - into the
 *   element's own recipe, with the atlas' gold/gem materials. The procedural element recipes
 *   and an artist-drawn vector asset therefore share one atlas and one manifest; the emblem is
 *   geometry the recipe paints, not a second element.
 *
 * @note GPU plan: the painter is the same per-pixel work a compute shader would do,
 *       and the packing is already a CPU-side layout step; only the shading loop moves.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/GFX/LteImageConvert.hpp>
#include <Lotte/Procedural/LteGuiAtlasParts.hpp>
#include <Lotte/Procedural/LteGuiMaterials.hpp>
#include <Lotte/Procedural/LteIconSdf.hpp>
#include <Lotte/Procedural/LteRectPacking.hpp>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace Lotte {
namespace Procedural {

/** @brief How a generated element carries an emblem. */
enum class GuiAtlasInlay : std::uint8_t {
	Gold, /**< Chased into the face as tarnished gold. */
	Gem   /**< A faceted gem set into the face. */
};

/**
 * @brief One distance payload painted into a generated element.
 *
 * The payload is a view, because the caller owns it - `iconSdfFromStoredVectorImage` returns
 * an `IconSdfImage` whose `view()` this holds, and the settings must not outlive it. Emblems
 * are painted *after* the element's own recipe ran, so the element keeps its stone body and
 * the emblem sits in it, engraved and shaded by the same canvas.
 */
struct GuiAtlasEmblem {
	/** @brief Generated element the emblem is painted onto. */
	GuiAtlasPart part = GuiAtlasPart::ButtonIdle;
	/** @brief The payload; the caller keeps it alive while the settings are in use. */
	IconSdfView field;
	/** @brief Centre offset from the element centre, as a fraction of its content box. */
	glm::fvec2 offset = glm::fvec2(0.0f);
	/** @brief Emblem extent as a fraction of the element's shorter content side. */
	float scale = 0.5f;
	/** @brief Inlay material. */
	GuiAtlasInlay inlay = GuiAtlasInlay::Gold;
	/** @brief Seed of the inlay's material; zero uses the atlas seed. */
	std::uint32_t seed = 0;
};

/** @brief A generated atlas image plus the manifest of its parts. */
struct GuiAtlas {
	/** @brief The packed RGBA8 image. */
	Gfx::Rgba8Image image;
	/** @brief One entry per generated part. */
	std::vector<GuiAtlasRect> parts;

	/**
	 * @brief Looks a part up in the manifest.
	 * @param part Part to find.
	 * @return The rectangle, or null when the part was not generated.
	 */
	const GuiAtlasRect* find(GuiAtlasPart part) const noexcept;
};

/** @brief Visual style preset applied by @ref Lotte::Procedural::buildGuiAtlas(). */
enum class GuiAtlasStylePreset : std::uint8_t {
	CrpgStone,        /**< Original blue chiselled stone and gilded trim (byte-identical default). */
	Parchment,        /**< Warm cream vellum and sepia/gold tones. */
	TacticalMilitary, /**< Matte olive-drab and charcoal tactical look. */
	SciFiHolo         /**< Cool obsidian-cyan holographic sci-fi aesthetic. */
};

/** @brief Everything the atlas builder needs to know. */
struct GuiAtlasSettings {
	/** @brief Procedural palette/bevel preset; default keeps historical `CrpgStone` output. */
	GuiAtlasStylePreset stylePreset = GuiAtlasStylePreset::CrpgStone;
	/** @brief Seed of every material and every placement. */
	std::uint32_t seed = 1337;
	/** @brief Transparent margin around every element, in pixels (room for shadows). */
	std::uint32_t margin = 8;
	/** @brief Gap between packed elements, in pixels. */
	std::uint32_t gap = 2;
	/** @brief Atlas width in pixels; the builder grows the height as needed. */
	std::uint32_t atlasWidth = 1024;
	/** @brief Panel face size in pixels. */
	std::uint32_t panelWidth = 256;
	/** @brief Panel face height in pixels. */
	std::uint32_t panelHeight = 128;
	/** @brief Button size in pixels. */
	std::uint32_t buttonWidth = 128;
	/** @brief Button height in pixels. */
	std::uint32_t buttonHeight = 48;
	/** @brief Inventory slot size in pixels. */
	std::uint32_t slotSize = 64;
	/** @brief Title plate size in pixels. */
	std::uint32_t titleWidth = 256;
	/** @brief Title plate height in pixels. */
	std::uint32_t titleHeight = 48;
	/** @brief Checkbox size in pixels. */
	std::uint32_t checkboxSize = 32;
	/** @brief Slider track size in pixels. */
	std::uint32_t sliderWidth = 192;
	/** @brief Slider track height in pixels. */
	std::uint32_t sliderHeight = 32;
	/** @brief Slider thumb size in pixels. */
	std::uint32_t thumbWidth = 20;
	/** @brief Slider thumb height in pixels. */
	std::uint32_t thumbHeight = 26;
	/** @brief Volume-fader slab width in pixels. */
	std::uint32_t wedgeWidth = 168;
	/** @brief Volume-fader slab height in pixels. */
	std::uint32_t wedgeHeight = 55;
	/** @brief Parchment sheet size in pixels. */
	std::uint32_t parchmentWidth = 192;
	/** @brief Parchment sheet height in pixels. */
	std::uint32_t parchmentHeight = 256;
	/** @brief Bar size in pixels. */
	std::uint32_t barWidth = 256;
	/** @brief Bar height in pixels. */
	std::uint32_t barHeight = 40;
	/** @brief Radio glyph size in pixels. */
	std::uint32_t radioSize = 32;
	/** @brief Arrow button width in pixels. */
	std::uint32_t arrowWidth = 28;
	/** @brief Arrow button height in pixels. */
	std::uint32_t arrowHeight = 32;
	/** @brief Side of the square dropdown marker tile in pixels; the art fills it, margin and all. */
	std::uint32_t triangleSize = 24;
	/** @brief Scroll track width in pixels. */
	std::uint32_t scrollTrackWidth = 24;
	/** @brief Scroll track height in pixels. */
	std::uint32_t scrollTrackHeight = 160;
	/** @brief Scroll thumb width in pixels. */
	std::uint32_t scrollThumbWidth = 20;
	/** @brief Scroll thumb height in pixels. */
	std::uint32_t scrollThumbHeight = 48;
	/** @brief Tab width in pixels. */
	std::uint32_t tabWidth = 128;
	/** @brief Tab height in pixels. */
	std::uint32_t tabHeight = 40;
	/** @brief Text/portrait frame width in pixels. */
	std::uint32_t frameWidth = 320;
	/** @brief Text/portrait frame height in pixels. */
	std::uint32_t frameHeight = 160;
	/** @brief Columns of the generated slot group. */
	std::uint32_t slotGroupColumns = 4;
	/** @brief Rows of the generated slot group. */
	std::uint32_t slotGroupRows = 2;
	/** @brief Length of the nine-sliceable border strip in pixels. */
	std::uint32_t borderStripLength = 256;
	/** @brief Thickness of the border strip in pixels. */
	std::uint32_t borderStripThickness = 16;
	/** @brief Side of a decorated icon tile in pixels. */
	std::uint32_t tileSize = 48;
	/** @brief Side of the generated stone dial face in pixels. */
	std::uint32_t dialSize = 96;
	/** @brief Width of the generated dial tick sprite in pixels. */
	std::uint32_t dialTickWidth = 10;
	/** @brief Height of the generated dial tick sprite in pixels. */
	std::uint32_t dialTickHeight = 18;
	/** @brief Width of the generated dial needle sprite in pixels. */
	std::uint32_t dialNeedleWidth = 16;
	/** @brief Height of the generated dial needle sprite in pixels. */
	std::uint32_t dialNeedleHeight = 64;
	/** @brief Thickness of a generated slider tooth in pixels. */
	std::uint32_t detentThickness = 8;
	/**
	 * @brief Bevel the recipes carve, in pixels; zero keeps each recipe's own default.
	 *
	 * A theme's CSS `border-width` lands here, so the generated skin and the widget
	 * metrics agree on how thick a stroke is.
	 */
	float bevelWidth = 0.0f;
	/**
	 * @brief Multiplier for the stone palette, `(1, 1, 1)` for the recipe's own colours.
	 *
	 * A theme's CSS `background-color` lands here: the recipes multiply their dark/mid/
	 * light/frost tones by it, so the same panel can be navy stone or warm sandstone
	 * without a second palette.
	 */
	glm::fvec3 faceTint = glm::fvec3(1.0f);
	/**
	 * @brief Which rectangle packer places the elements (`LteRectPacking.hpp`).
	 *
	 * The default is the next-fit shelf the builder always used, so a settings struct that
	 * names nothing reproduces the historical sheet byte for byte. The other families are the
	 * survey's better packers: `Skyline` with `BottomLeft` is the fastest, `MaxRects` with
	 * `BestShortSideFit` the tightest, and `Guillotine` sits between them.
	 */
	RectPackFamily packFamily = RectPackFamily::Shelf;
	/** @brief Selection rule for @ref packFamily; `NextFit` is the shelf default. */
	RectPackHeuristic packHeuristic = RectPackHeuristic::NextFit;
	/** @brief Guillotine split rule; ignored by the other families. */
	RectPackSplitRule packSplit = RectPackSplitRule::ShorterLeftoverAxis;
	/** @brief Improvements layered on the packer (`-WM`, `-RM`, `-GLOBAL`). */
	RectPackImprovements packImprovements = 0;
	/** @brief Let the packer turn an element by 90 degrees when it fits better. */
	bool packRotate = false;
	/**
	 * @brief Emblems painted onto the generated elements, in order.
	 *
	 * Each emblem names the element it belongs to. A payload usually comes from a stored
	 * vector image (`readStoredVectorImage` + `iconSdfFromStoredVectorImage`), which is how a
	 * theme ships an artist-drawn emblem next to the procedural elements without a second
	 * atlas; a glyph payload (`iconSdfFromStoredCharacter`) or a rasterised
	 * `rasteriseIconShape` result works the same way.
	 */
	std::vector<GuiAtlasEmblem> emblems;
};

/**
 * @brief Generates and packs the whole atlas.
 * @param settings Element sizes, seed and packing parameters.
 * @return The atlas image and its manifest; empty when the settings have zero sizes.
 */
MH_LOTTE_API GuiAtlas buildGuiAtlas(const GuiAtlasSettings& settings = {});

/**
 * @brief Verifies an atlas image and manifest in the same vocabulary the builder uses.
 * @param atlas Image and parts to check.
 * @return Problems in document order; empty when the manifest is consistent.
 *
 * Used by export/import and artist-authored manifests: every rectangle must be non-empty,
 * inside the image, unique by @ref GuiAtlasPart, the image must have pixels, and every
 * non-zero GUI-atlas slice hint must fit its rectangle.
 */
MH_LOTTE_API std::vector<std::string> validateGuiAtlas(const GuiAtlas& atlas);

} // namespace Procedural
} // namespace Lotte

#endif // LTEGUIATLAS_HPP
