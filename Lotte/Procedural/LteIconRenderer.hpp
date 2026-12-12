#ifndef LTEICONRENDERER_HPP
#define LTEICONRENDERER_HPP
/**
 * @file LteIconRenderer.hpp
 * @brief Turns a stack of SDF/MSDFA layers into a stylised icon, and a set of them into an atlas.
 *
 * The five reference implementations are one pipeline with five sets of knobs, and this is that
 * pipeline with the union of the knobs:
 *
 * - **layers** (claude, gemini): a stack of `(payload, role, transform)` entries, where the role
 *   decides where the layer sits - the backing plate, an accent behind the glyph, the glyph
 *   itself, an overlay in front of it, a detail plate on top, or a `Cut` that is carved out of
 *   the accent/glyph/overlay silhouette;
 * - **materials** (gemini, grok, claude): a per-layer fill - solid, vertical or radial gradient,
 *   metallic bevel driven by the smooth field's normal, or an emissive core with a soft-knee
 *   highlight - plus outline, inner rim, outer glow, drop shadow, gloss and an extruded
 *   sidewall (chatgpt);
 * - **finish** (claude, chatgpt): plate ornaments (contours, diagonals, spokes), a whole-stack
 *   contact shadow and a directional bevel computed from a lightly blurred copy of the field;
 * - **styles** (everyone): `Flat` and `Mini` (claude's two presets), `Compact` (gemini's status
 *   icons and deepseek's grid icons), `Glyph` (chatgpt's transparent glyph) and `Cube` (the
 *   ray-cast stone cube with a glowing inlay that claude, gemini and deepseek all built).
 *
 * Two things are deliberately *not* here. There is no file writer: the result is a
 * `Gfx::Rgba8Image`, so `Lotte::Procedural::toDecodeTarget` hands it to any Euphemy encoder.
 * And there is no private image type: pixels, the channel encoding, the padding block, the
 * noise and the interpolation are the tree's.
 *
 * @section lte_icon_renderer_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the output surface | `Gfx::Rgba8Image` | a fourth "rendered icon" buffer |
 * | the 8-bit write | `PixelRGBA_U8::fromKernel` | per-channel `* 255 + 0.5` |
 * | the payload and its padding | `IconSdfView`, `IconSdfImage` | a second distance-texture type |
 * | analytic shapes | `LteSdf.hpp` | another shape vocabulary |
 * | the cube's stone noise | `Euph::Util::Noise` (`latticeGradientFbm2D`, `cellRandom2D`) | claude's private hash, gemini's `hash21` |
 * | interpolation | `Elv::Util::blerp`, `lerp`, `clamp01`, `smoothStep` | a per-file lerp ladder |
 * | atlas packing | `shelfPack` from `LteShelfPack.hpp` | a second shelf packer |
 * | an id per icon | the caller's name string; `IconGlyph`'s table for the stock ones | a string map of library vocabulary |
 *
 * **Why not `SurfaceCanvas`.** That canvas is a *deferred* painter: layers write albedo plus a
 * height delta and one `shade()` pass lights the whole sheet from a single key light. An icon
 * needs the other contract - per-layer forward compositing, because a layer carries its own
 * outline, glow, drop shadow, extrusion and blend mode, and a `Cut` layer removes geometry
 * instead of adding height. Those are different contracts over the same pixels, so this file
 * has a compositing surface of its own (REUSE section 3.3).
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/GFX/LteImageConvert.hpp>
#include <Lotte/Procedural/LteIconSdf.hpp>
#include <glm/glm.hpp>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace Lotte {
namespace Procedural {


/** @brief The named colour themes, the union of the reference palettes. */
enum class IconPaletteName : std::uint8_t {
	Crimson,  /**< Warm red with a magenta plate (claude's Red, gemini's CrimsonRed). */
	Cobalt,   /**< Cold blue with a cyan glyph (claude's Blue, gemini's IceCyan). */
	Verdant,  /**< Green with a pale core (claude's Green, gemini's EmeraldGreen). */
	Slate,    /**< Neutral steel (claude's Neutral, gemini's SteelSilver). */
	Teal,     /**< Dark teal plate with a warm accent (claude's TealMini). */
	Gold,     /**< Amber on near-black (gemini's SolarGold). */
	Amethyst, /**< Violet with a white core (gemini's ArcanePurple). */
	Count     /**< Number of palettes; not a valid palette. */
};

/** @brief Number of @ref IconPaletteName values. */
inline constexpr std::size_t IconPaletteCount = static_cast<std::size_t>(IconPaletteName::Count);

/**
 * @brief Stable file/JSON name of a palette.
 * @param palette Palette to name.
 * @return A lower-case identifier (`"crimson"`, ...); never null.
 */
MH_LOTTE_API const char* iconPaletteName(IconPaletteName palette) noexcept;

/**
 * @brief Resolves a palette from its stable name.
 * @param name Identifier as returned by @ref iconPaletteName.
 * @param palette Receives the palette on success; untouched otherwise.
 * @return True when @p name named a palette.
 */
MH_LOTTE_API bool parseIconPaletteName(std::string_view name, IconPaletteName& palette) noexcept;

/**
 * @brief Every colour one icon can use, in linear RGB.
 *
 * The three groups are the three things an icon is made of: the stone cube (`stoneLight`,
 * `stoneDark`, `dish`), the plate (its gradient, edge, rim and ornament) and the glyph stack
 * (its gradient, edge and rim), plus the accent pair and the detail inlay.
 */
struct IconPalette {
	/** @brief Halo, aura and rim-light tint. */
	glm::fvec3 glow = glm::fvec3(0.95f, 0.16f, 0.11f);
	/** @brief Light stone tone of the cube faces. */
	glm::fvec3 stoneLight = glm::fvec3(0.94f, 0.92f, 0.93f);
	/** @brief Dark stone tone of the cube faces. */
	glm::fvec3 stoneDark = glm::fvec3(0.61f, 0.56f, 0.62f);
	/** @brief Recessed dish the emblem is inlaid into. */
	glm::fvec3 dish = glm::fvec3(0.29f, 0.19f, 0.26f);
	/** @brief Plate gradient, top. */
	glm::fvec3 plateHi = glm::fvec3(0.86f, 0.47f, 0.95f);
	/** @brief Plate gradient, bottom. */
	glm::fvec3 plateLo = glm::fvec3(0.71f, 0.27f, 0.84f);
	/** @brief Plate outline. */
	glm::fvec3 plateEdge = glm::fvec3(0.88f, 0.23f, 0.60f);
	/** @brief Plate inner rim highlight. */
	glm::fvec3 plateRim = glm::fvec3(0.96f, 0.71f, 1.0f);
	/** @brief Plate ornament (contours, diagonals, spokes). */
	glm::fvec3 platePattern = glm::fvec3(0.60f, 0.17f, 0.75f);
	/** @brief Glyph gradient, top. */
	glm::fvec3 glyphHi = glm::fvec3(1.0f, 0.54f, 0.47f);
	/** @brief Glyph gradient, bottom. */
	glm::fvec3 glyphLo = glm::fvec3(0.83f, 0.0f, 0.05f);
	/** @brief Glyph outline. */
	glm::fvec3 glyphEdge = glm::fvec3(0.15f, 0.0f, 0.04f);
	/** @brief Glyph rim highlight. */
	glm::fvec3 glyphRim = glm::fvec3(1.0f, 0.82f, 0.78f);
	/** @brief Accent gradient, top. */
	glm::fvec3 accentHi = glm::fvec3(1.0f, 0.85f, 0.78f);
	/** @brief Accent gradient, bottom. */
	glm::fvec3 accentLo = glm::fvec3(1.0f, 0.23f, 0.18f);
	/** @brief Accent outline. */
	glm::fvec3 accentEdge = glm::fvec3(0.19f, 0.0f, 0.05f);
	/** @brief Detail inlay (stripes, specks). */
	glm::fvec3 detail = glm::fvec3(1.0f, 0.96f, 0.94f);
};

/**
 * @brief Builds one of the named colour themes.
 * @param name Theme to build.
 * @return The palette; the crimson palette for an out-of-range name.
 */
MH_LOTTE_API IconPalette iconPalette(IconPaletteName name);

/**
 * @brief Darkens a palette, the way the "mini" recipes need a plate darker than the glyph.
 * @param palette Palette to scale.
 * @param factor Multiplier on every tone; `1.0` returns the palette unchanged.
 * @return The scaled palette.
 */
MH_LOTTE_API IconPalette dimIconPalette(IconPalette palette, float factor);

/** @brief How a layer's interior is coloured. */
enum class IconFillMode : std::uint8_t {
	Solid,            /**< One colour. */
	VerticalGradient, /**< Top-to-bottom ramp between `hi` and `lo`. */
	RadialGradient,   /**< Centre-to-rim ramp between `hi` and `lo`. */
	MetallicBevel,    /**< Normal-mapped chrome ramp with a specular sweep. */
	EmissiveCore      /**< Hot core from the interior depth, `hi` at the centre. */
};

/** @brief How a layer is combined with what is under it. */
enum class IconBlendMode : std::uint8_t {
	Normal,   /**< Source-over. */
	Additive, /**< Adds energy, which is what a glow wants. */
	Screen    /**< Soft lighten, which is what an atmosphere wants. */
};

/** @brief Where a layer sits in the stack. */
enum class IconLayerRole : std::uint8_t {
	Plate,   /**< Backing shape: dish or badge. */
	Accent,  /**< Drawn behind the glyph: spikes, wings. */
	Glyph,   /**< The main symbol. */
	Overlay, /**< Drawn in front of the glyph, in the accent colours. */
	Detail,  /**< Light inlay painted on top of everything. */
	Cut      /**< Carved out of the accent, glyph and overlay silhouettes. */
};

/**
 * @brief The plate ornaments, as bit flags.
 *
 * A plate can carry more than one, which is why this is a flag set: the red reference theme
 * draws contours *and* diagonals on the same face.
 */
enum class IconPattern : std::uint8_t {
	None = 0,      /**< Plain face. */
	Contours = 1,  /**< Concentric offset curves of the plate's own field. */
	Diagonals = 2, /**< One diagonal cross. */
	Spokes = 4     /**< Radial spokes, the wheel look. */
};

/**
 * @brief Combines two ornament flags.
 * @param first First set.
 * @param second Second set.
 * @return The union of the flags.
 */
inline constexpr IconPattern operator|(IconPattern first, IconPattern second) noexcept
{
	return static_cast<IconPattern>(static_cast<std::uint8_t>(first) |
									static_cast<std::uint8_t>(second));
}

/**
 * @brief Tests one ornament flag.
 * @param value Set to test.
 * @param flag Flag to look for.
 * @return True when @p flag is in @p value.
 */
inline constexpr bool hasPattern(IconPattern value, IconPattern flag) noexcept
{
	return (static_cast<std::uint8_t>(value) & static_cast<std::uint8_t>(flag)) != 0;
}


/**
 * @brief One layer's look: fill, outline, bevel, glow, shadow, extrusion and ornament.
 *
 * Every length is in pixels of the render canvas, so a style scales with the settings it was
 * built for. A field left at zero switches its effect off instead of drawing a zero-width one,
 * which is what keeps a preset readable: `Flat` differs from `Compact` by which fields are
 * non-zero.
 */
struct IconLayerStyle {
	/** @brief Interior fill model. */
	IconFillMode fill = IconFillMode::VerticalGradient;
	/** @brief How the layer composites. */
	IconBlendMode blend = IconBlendMode::Normal;
	/** @brief Gradient top, or the hot core of an emissive fill. */
	glm::fvec3 hi = glm::fvec3(1.0f);
	/** @brief Gradient bottom, or the cool rim of an emissive fill. */
	glm::fvec3 lo = glm::fvec3(0.7f);
	/** @brief Metallic ramp shadow tone. */
	glm::fvec3 shadowColour = glm::fvec3(0.16f, 0.18f, 0.22f);
	/** @brief Outline colour, drawn under the fill. */
	glm::fvec3 edge = glm::fvec3(0.1f);
	/** @brief Inner rim highlight colour. */
	glm::fvec3 rim = glm::fvec3(1.0f);
	/** @brief Outline width in pixels; zero disables it. */
	float outlineWidth = 0.0f;
	/** @brief Inner rim width in pixels; zero disables it. */
	float rimWidth = 0.0f;
	/** @brief Chamfer band width in pixels. */
	float bevelWidth = 3.0f;
	/** @brief Strength of the directional bevel in `[0, 1]`. */
	float bevelStrength = 0.5f;
	/** @brief Metallic response in `[0, 1]`, mixed over the diffuse fill. */
	float metalness = 0.0f;
	/** @brief Specular amount in `[0, 1]`. */
	float specular = 0.4f;
	/** @brief Blinn-Phong exponent of the specular term. */
	float glossExponent = 20.0f;
	/** @brief Glossy top highlight strength in `[0, 1]`. */
	float gloss = 0.0f;
	/** @brief Inner glow width in pixels; zero disables it. */
	float innerGlowWidth = 0.0f;
	/** @brief Inner glow strength. */
	float innerGlowStrength = 0.0f;
	/** @brief Inner glow colour. */
	glm::fvec3 innerGlowColour = glm::fvec3(1.0f);
	/** @brief Outer glow width in pixels; zero disables it. */
	float glowWidth = 0.0f;
	/** @brief Outer glow strength. */
	float glowStrength = 0.0f;
	/** @brief Outer glow falloff exponent; higher is tighter. */
	float glowFalloff = 2.0f;
	/** @brief Outer glow colour. */
	glm::fvec3 glowColour = glm::fvec3(0.2f, 0.7f, 1.0f);
	/** @brief Drop shadow offset in pixels. */
	glm::fvec2 shadowOffset = glm::fvec2(0.0f);
	/** @brief Drop shadow edge softness in pixels. */
	float shadowSoftness = 0.0f;
	/** @brief Drop shadow opacity in `[0, 1]`; zero disables it. */
	float shadowOpacity = 0.0f;
	/** @brief Extruded sidewall depth in pixels; zero disables it. */
	float extrusionDepth = 0.0f;
	/** @brief Direction the sidewall is extruded towards; `(0.8, 1)` is down-right. */
	glm::fvec2 extrusionDirection = glm::fvec2(0.8f, 1.0f);
	/** @brief Sidewall colour. */
	glm::fvec3 extrusionColour = glm::fvec3(0.02f, 0.09f, 0.12f);
	/** @brief Vertical light modulation in `[-1, 1]`, the flat-badge lighting term. */
	float verticalGradient = 0.0f;
	/** @brief Extra opacity in `[0, 1]`. */
	float opacity = 1.0f;
	/** @brief Treat the payload as inverted (inside is below 0.5). */
	bool invert = false;
	/** @brief Plate ornaments, only read for @ref IconLayerRole::Plate. */
	IconPattern pattern = IconPattern::None;
	/** @brief Number of ornament lines. */
	int patternLines = 2;
	/** @brief Ornament colour. */
	glm::fvec3 patternColour = glm::fvec3(0.6f, 0.2f, 0.75f);
};

/** @brief One layer of an icon: a payload, a role, a placement and a look. */
struct IconLayerSpec {
	/** @brief The distance payload the layer is cut from. */
	IconSdfView field;
	/** @brief Where the layer sits in the stack. */
	IconLayerRole role = IconLayerRole::Glyph;
	/** @brief Translation in icon-space units; `1` is the icon's half extent. */
	glm::fvec2 offset = glm::fvec2(0.0f);
	/**
	 * @brief Scale; `1` makes the *payload* span the whole icon space.
	 *
	 * The payload includes its padding runway, so at scale `1` the glyph's content box covers
	 * `IconSdfMetrics::contentFraction()` of the icon space - the same rule a glyph quad
	 * follows. Painting does not add padding of its own.
	 */
	float scale = 1.0f;
	/** @brief Clockwise rotation in radians. */
	float rotation = 0.0f;
	/** @brief Mirror the payload horizontally. */
	bool flipX = false;
	/** @brief Mirror the payload vertically. */
	bool flipY = false;
	/** @brief Distance-field offset in icon-space units; positive fattens the shape. */
	float grow = 0.0f;
	/** @brief The layer's look. */
	IconLayerStyle style;
};

/** @brief An icon: the layer stack plus the palette its presets read. */
struct IconSpec {
	/** @brief Layers, painted back to front. */
	std::vector<IconLayerSpec> layers;
	/** @brief Palette the styles were (or will be) built from. */
	IconPalette palette;
};


/** @brief The five looks the references built, as one switch. */
enum class IconStyle : std::uint8_t {
	Flat,    /**< Badge: plate, ornaments, glyph stack, contact shadow (claude's Large). */
	Mini,    /**< The same pipeline at 24-48 px: thicker outlines, no shadow (claude's Mini). */
	Compact, /**< Status icon: vertical gradient, strong dark outline, tight glow. */
	Glyph,   /**< Transparent glyph with a glow and nothing behind it (chatgpt's Glyph). */
	Cube     /**< Ray-cast stone cube with a glowing inlay (claude/gemini/deepseek). */
};

/** @brief Everything a render needs: canvas, style, proportions, light and the cube camera. */
struct IconRenderSettings {
	/** @brief Canvas side in pixels. */
	std::uint32_t size = 128;
	/** @brief Which look to build. */
	IconStyle style = IconStyle::Flat;
	/** @brief Empty border as a fraction of the canvas. */
	float margin = 0.07f;
	/** @brief Plate outline width as a fraction of the canvas. */
	float plateOutline = 0.030f;
	/** @brief Plate rim width as a fraction of the canvas. */
	float plateRim = 0.014f;
	/** @brief Glyph outline width as a fraction of the canvas. */
	float glyphOutline = 0.022f;
	/** @brief Glyph rim width as a fraction of the canvas. */
	float glyphRim = 0.010f;
	/** @brief Lower bound of any outline, in pixels; keeps a small icon readable. */
	float minOutlinePixels = 1.0f;
	/** @brief Chamfer band as a fraction of the canvas. */
	float bevelWidth = 0.040f;
	/** @brief Directional bevel strength in `[0, 1]`. */
	float bevelStrength = 0.50f;
	/** @brief Glossy top highlight strength in `[0, 1]`. */
	float gloss = 0.40f;
	/** @brief Drop shadow offset as a fraction of the canvas. */
	float shadowOffset = 0.022f;
	/** @brief Drop shadow blur as a fraction of the canvas. */
	float shadowBlur = 0.016f;
	/** @brief Whole-stack shadow opacity in `[0, 1]`. */
	float shadowStrength = 0.35f;
	/** @brief Whether the whole-stack shadow and the plate contact shadow are drawn. */
	bool dropShadow = true;
	/** @brief Plate ornaments. */
	IconPattern platePattern = IconPattern::None;
	/** @brief Number of ornament lines. */
	int patternLines = 2;
	/** @brief Direction towards the key light; normalized on use. The `z` part is the normal. */
	glm::fvec3 lightDirection = glm::fvec3(-0.55f, -0.835f, 0.75f);
	/** @brief Fraction of light that reaches a surface facing away from the key light. */
	float ambient = 0.30f;
	/** @brief Metalness the plate recipe asks for. */
	float plateMetalness = 0.15f;
	/** @brief Extra aura width as a fraction of the canvas; zero disables it. */
	float glowWidth = 0.0f;
	/** @brief Aura strength. */
	float glowStrength = 0.0f;
	/** @brief Cube yaw in degrees; negative turns the right side face into view. */
	float cubeYawDegrees = -24.0f;
	/** @brief Cube pitch in degrees; positive lifts the top face into view. */
	float cubePitchDegrees = 21.0f;
	/** @brief Cube bounding box as a fraction of the canvas. */
	float cubeFill = 0.76f;
	/** @brief Fraction of the front face the inlay occupies. */
	float cubeContentScale = 0.74f;
	/** @brief Chamfer size of the cube's edges, in cube half-extents. */
	float cubeBevel = 0.11f;
	/** @brief Halo width as a fraction of the canvas. */
	float cubeGlowRadius = 0.050f;
	/** @brief Halo strength. */
	float cubeGlowStrength = 1.35f;
	/** @brief Cube drop shadow opacity. */
	float cubeShadowStrength = 0.30f;
	/** @brief Working resolution of one cube face. */
	std::uint32_t faceResolution = 128;
	/** @brief Rays per axis per output pixel (the cube's only supersampling). */
	std::uint32_t supersample = 2;
	/** @brief Stone texture seed. */
	std::uint32_t seed = 1;
};

/**
 * @brief The proportions of one of the five looks.
 * @param style Style to configure.
 * @return Settings whose geometry and effect strengths match that style; the canvas is 128 px.
 */
MH_LOTTE_API IconRenderSettings iconRenderSettings(IconStyle style);

/**
 * @brief The recipe a role paints with, in one palette.
 * @param role Layer role to dress.
 * @param palette Colours to use.
 * @param settings Proportions to scale the effect widths by.
 * @return The layer style; @ref IconLayerRole::Cut gets an unused style, because it is geometry.
 */
MH_LOTTE_API IconLayerStyle iconLayerStyle(IconLayerRole role, const IconPalette& palette,
										   const IconRenderSettings& settings);

/**
 * @brief Renders one icon.
 * @param spec Layer stack and palette.
 * @param settings Canvas, style, proportions and the cube camera.
 * @return The shaded RGBA8 image; empty when the settings or the layers describe nothing.
 */
MH_LOTTE_API Gfx::Rgba8Image renderIcon(const IconSpec& spec, const IconRenderSettings& settings);


/** @brief One icon of an atlas: the caller's name and the icon itself. */
struct IconAtlasEntry {
	/** @brief Stable name the manifest is keyed by; the application owns this vocabulary. */
	std::string name;
	/** @brief The icon to render. */
	IconSpec spec;
};

/** @brief Where one named icon landed in the atlas, in pixels. */
struct IconAtlasRect {
	/** @brief Name the entry was added under. */
	std::string name;
	/** @brief Left edge. */
	std::uint32_t x = 0;
	/** @brief Top edge. */
	std::uint32_t y = 0;
	/** @brief Width, including the transparent margin the icon was rendered with. */
	std::uint32_t width = 0;
	/** @brief Height, including the transparent margin. */
	std::uint32_t height = 0;
};

/** @brief A generated icon atlas and its name-keyed manifest. */
struct IconAtlas {
	/** @brief The packed RGBA8 image. */
	Gfx::Rgba8Image image;
	/** @brief One rectangle per rendered icon. */
	std::vector<IconAtlasRect> parts;

	/**
	 * @brief Looks an icon up by name.
	 * @param name Name the entry was added under.
	 * @return The rectangle, or null when no such icon was rendered.
	 */
	const IconAtlasRect* find(std::string_view name) const noexcept;
};

/** @brief How an icon atlas is packed. */
struct IconAtlasSettings {
	/** @brief Side of every icon in pixels. */
	std::uint32_t size = 48;
	/** @brief Atlas width in pixels; the builder grows the height as needed. */
	std::uint32_t atlasWidth = 512;
	/** @brief Gap between packed icons, in pixels. */
	std::uint32_t gap = 2;
	/**
	 * @brief Settings every entry is rendered with.
	 *
	 * @ref IconAtlasSettings::size overrides its `size`, because every cell of a shelf has to
	 * be the same square. The layer *styles* are the caller's: an entry's look is built with
	 * @ref iconLayerStyle when the entry is made, so a palette change means re-making the
	 * layers, not re-rendering them.
	 */
	IconRenderSettings render;
};

/**
 * @brief Renders every entry and packs them into one atlas.
 * @param entries Icons to render, with the names the manifest will carry.
 * @param settings Icon size, sheet width, gap and the render settings.
 * @return The atlas image and its manifest; empty when there is nothing to render.
 *
 * The manifest is keyed by the caller's names because an application's icon set is *its*
 * vocabulary, not the library's - unlike the widget atlas, whose parts are a closed enum
 * (`GuiAtlasPart`). The look is still enum-keyed: every entry renders through
 * @ref IconRenderSettings and @ref IconLayerStyle, and `settings.size` makes every cell the
 * same square.
 */
MH_LOTTE_API IconAtlas buildIconAtlas(std::span<const IconAtlasEntry> entries,
									  const IconAtlasSettings& settings = {});

} // namespace Procedural
} // namespace Lotte

#endif // LTEICONRENDERER_HPP

