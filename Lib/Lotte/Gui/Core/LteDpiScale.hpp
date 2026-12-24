#ifndef LTEDPISCALE_HPP
#define LTEDPISCALE_HPP
/**
 * @file LteDpiScale.hpp
 * @brief The GUI's display and text scale: logical pixels at 96 dpi, and how they round.
 *
 * A canvas layout is resolution independent (see `LteGuiViewport.hpp`), so the display scale
 * does not move it. What the scale is *for* is the other half of the same problem: the places
 * where the GUI still names a pixel size - theme padding, a cursor, a rasterised font - need to
 * know how many physical pixels a logical pixel is worth, and a user's accessibility text
 * setting needs to grow text without growing the layout around it.
 *
 * @section lte_dpi_scale_two_factors Two factors
 *
 * - **device** is physical pixels per logical pixel, `1.0` at 96 dpi. A 4K panel at 200%
 *   reports `2.0`.
 * - **text** is the accessibility multiplier, `1.0` to `2.25` (100%-225%). It scales font sizes
 *   and nothing else.
 *
 * @section lte_dpi_scale_rounding Rounding
 *
 * `dpiLogicalToPixels()` rounds halves up and never returns zero for a positive length: a
 * one-unit border at 1.25x is 1 pixel, not 0. Going the other way, `dpiPixelsToLogical()` keeps
 * the fraction, so `logical -> pixels -> logical` round-trips and a fractional layout position
 * does not drift.
 *
 * @section lte_dpi_scale_sepha What this duplicates, and why
 *
 * Sepha's window contract carries the same pair as `Sph::WindowScale`. Lotte sits above Kaldi
 * and Sepha sits below every consumer, so neither module may include the other
 * (`docs/REUSE.md` §3 case 2). These are not two policies: they are one arithmetic in two
 * vocabularies, and a host converts one to the other by copying two floats - the same
 * arrangement `Sepha/SphWindow.hpp` documents for the key vocabularies.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Text/LteTextAttributes.hpp>
#include <cstdint>

namespace Lotte {
namespace Gui {

/** @brief Logical dots per inch at a device factor of `1.0`. */
inline constexpr float logicalDpi = 96.0f;
/** @brief Largest text multiplier accepted (225%). */
inline constexpr float maxDpiTextScale = 2.25f;
/** @brief Smallest device factor accepted; guards against a broken platform reading. */
inline constexpr float minDpiDeviceScale = 0.25f;
/** @brief Largest device factor accepted (1536 dpi). */
inline constexpr float maxDpiDeviceScale = 16.0f;

/**
 * @brief Display and text scale the GUI is currently drawn at.
 *
 * The default is `{1.0, 1.0}`, which is the same behaviour as a 96-dpi display with no text
 * scaling, so a host that never reports a scale sees no change at all.
 */
struct DpiScale {
	/** @brief Physical pixels per logical pixel; `1.0` is 96 dpi. */
	float device = 1.0f;
	/** @brief Accessibility text multiplier in `[1.0, maxDpiTextScale]`. */
	float text = 1.0f;
};

/**
 * @brief Clamps a scale into the valid range.
 * @param scale Value to normalise.
 * @return @p scale with non-finite or non-positive fields replaced by `1.0`, and both fields
 *         clamped to their ranges.
 */
MH_LOTTE_API DpiScale normaliseDpiScale(DpiScale scale) noexcept;

/**
 * @brief Converts a logical length to physical pixels.
 * @param length Logical length; zero or negative converts to zero.
 * @param device Device factor.
 * @return Rounded pixel count with halves rounded up; a positive length is at least one pixel.
 */
MH_LOTTE_API int dpiLogicalToPixels(float length, float device = 1.0f) noexcept;

/**
 * @brief Converts a physical pixel count back to logical pixels.
 * @param pixels Pixel count.
 * @param device Device factor.
 * @return Fractional logical length.
 */
MH_LOTTE_API float dpiPixelsToLogical(int pixels, float device = 1.0f) noexcept;

/**
 * @brief Applies the text factor to a logical font size.
 * @param size Font size in logical pixels.
 * @param scale Scale in force.
 * @return Size in logical pixels to lay the text out at; zero for a non-positive input.
 */
MH_LOTTE_API float dpiScaledTextSize(float size, const DpiScale& scale) noexcept;

/**
 * @brief Returns @p attributes with its pixel size scaled by the text factor.
 * @param attributes Styling to scale.
 * @param scale Scale in force.
 * @return A copy whose @ref Lotte::Text::TextAttributes::size is multiplied by
 *         @ref DpiScale::text; every other field is unchanged.
 *
 * This is the one place text scale is applied, so a measurer and a painter that hand text
 * attributes around always agree on the size they are working with.
 */
MH_LOTTE_API Text::TextAttributes dpiScaledAttributes(const Text::TextAttributes& attributes,
	const DpiScale& scale);

} // namespace Gui
} // namespace Lotte

#endif // LTEDPISCALE_HPP
