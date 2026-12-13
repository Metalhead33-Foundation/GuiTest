#ifndef LTEICONGLYPHS_HPP
#define LTEICONGLYPHS_HPP
/**
 * @file LteIconGlyphs.hpp
 * @brief The stock symbol library an icon layer can be cut from.
 *
 * The reference generators each carried their own shape builders in their demo code:
 * `forceicons2/claude/demo_main.cpp` had `Cross()`, `Bolt()`, `Spire()`, `Star4()`, `Eye()`,
 * `Flower()`, `Claw()`, `Pinwheel()`, `Gear()`, `Spikes()`, `Chevrons()`, `Wedge()` and
 * `Bust()`; `forceicons2/grok/sdf_procedural.hpp` had `makePlus`, `makeCircle`,
 * `makeDiamond`, `makeEye` and `makeBolt` as normalised distance functions. Both sets are
 * the *content* of an icon, not its pipeline, so they belong in one library instead of in
 * whichever renderer happened to need them.
 *
 * A glyph is an `IconShape` - closed polygons in a `[0, 1]` box with y down, holes as
 * separate contours - which is what `rasteriseIconShape` turns into a payload and
 * `shapeSdf` turns into an analytic distance field. One representation, two consumers:
 * geometry is never written twice for the two halves.
 *
 * @section lte_icon_glyphs_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the polygon shape type | `IconShape`/`IconContour` from `LteIconSdf.hpp` | a glyph struct with its own contours |
 * | a stable name per glyph | one name table here, like every other enum in the tree | a `std::map<std::string, shape>` |
 * | the analytic form | `shapeSdf` over `LteSdf::polygon`/`unite`/`subtract` | a second parity/winding implementation |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Procedural/LteIconSdf.hpp>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace Lotte {
namespace Procedural {

/** @brief The stock symbols, in the order their names are listed. */
enum class IconGlyph : std::uint8_t {
	None,     /**< Empty shape: no glyph. */
	Circle,   /**< Filled disc. */
	Ring,     /**< Disc with a concentric hole. */
	Diamond,  /**< Four-sided rhombus. */
	Octagon,  /**< Eight-sided plate. */
	Cross,    /**< Plus sign with square arms. */
	Bolt,     /**< Lightning zigzag. */
	Spire,    /**< Upright triangle. */
	Wedge,    /**< Triangle pointing right. */
	Star4,    /**< Four-pointed star. */
	Star5,    /**< Five-pointed star. */
	Eye,      /**< Lens with an iris hole and a pupil. */
	Flower,   /**< Five-lobed bloom with a centre hole. */
	Gear,     /**< Eight-tooth cog with a hub hole. */
	Burst,    /**< Eight spikes around a small core. */
	Chevrons, /**< Two stacked chevrons. */
	Claw,     /**< Curved claw with three talons. */
	Count     /**< Number of glyphs; not a valid glyph. */
};

/** @brief Number of @ref IconGlyph values that name a shape. */
inline constexpr std::size_t IconGlyphCount = static_cast<std::size_t>(IconGlyph::Count);

/**
 * @brief Stable file/JSON name of a glyph.
 * @param glyph Glyph to name.
 * @return A lower-case identifier (`"star5"`, ...); never null.
 */
MH_LOTTE_API const char* iconGlyphName(IconGlyph glyph) noexcept;

/**
 * @brief Resolves a glyph from its stable name.
 * @param name Identifier as returned by @ref iconGlyphName.
 * @param glyph Receives the glyph on success; untouched otherwise.
 * @return True when @p name named a glyph.
 */
MH_LOTTE_API bool parseIconGlyph(std::string_view name, IconGlyph& glyph) noexcept;

/**
 * @brief The contours of a stock glyph.
 * @param glyph Glyph to build.
 * @param scale Multiplier on the glyph's own extents, about the box centre.
 * @param offset Translation in box units.
 * @return Closed contours in a `[0, 1]` box with y down; empty for
 *         @ref IconGlyph::None.
 */
MH_LOTTE_API IconShape iconGlyphShape(IconGlyph glyph, float scale = 1.0f,
									  glm::fvec2 offset = glm::fvec2(0.0f));

} // namespace Procedural
} // namespace Lotte

#endif // LTEICONGLYPHS_HPP
