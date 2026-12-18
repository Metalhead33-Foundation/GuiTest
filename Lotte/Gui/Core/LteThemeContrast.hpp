#ifndef LTETHEMECONTRAST_HPP
#define LTETHEMECONTRAST_HPP
/**
 * @file LteThemeContrast.hpp
 * @brief WCAG contrast arithmetic and the solver that repairs a foreground colour's legibility.
 *
 * A theme is authored as explicit colours, and an author cannot be expected to know the
 * luminance of every hex value they type against every surface it may land on. This header is the
 * one place that knows how to measure that, and the one place that knows how to repair it:
 *
 * - the WCAG 2.1 relative-luminance and contrast-ratio formulas, on the display-encoded sRGB
 *   values a theme's `#rrggbb` produces (alpha is ignored for luminance);
 * - the thresholds of WCAG 1.4.3 (normal and large text), 1.4.6 (high contrast) and 1.4.11
 *   (components), plus this tree's own floor for disabled text - WCAG exempts disabled controls,
 *   this GUI does not;
 * - a solver that moves a failing foreground toward black or white until it meets a ratio,
 *   keeping its hue and alpha where it can, and falling back to the better extreme when the
 *   background leaves no room;
 * - the disabled-state policy every widget shares (`disabledForeground`, `disabledTint`), so
 *   "dim it a bit" is a named rule with a test rather than a literal at each call site.
 *
 * @section lte_theme_contrast_space Colour space
 *
 * Theme colours are display-encoded sRGB floats: `parseMarkupColour` turns `#ffd166` into the
 * values a GUI shader receives unchanged. The luminance formula therefore linearises each channel
 * with the sRGB transfer function before weighting it; a colour already in linear light would be
 * measured wrongly, which is why the contract is written down here.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Text/LteTextAttributes.hpp>
#include <glm/glm.hpp>

namespace Lotte {
namespace Gui {

/** @brief WCAG 1.4.3 minimum contrast for normal-size text (4.5:1). */
inline constexpr float minimumNormalTextContrast = 4.5f;
/** @brief WCAG 1.4.3 minimum contrast for large text (3:1). */
inline constexpr float minimumLargeTextContrast = 3.0f;
/** @brief WCAG 1.4.6 minimum contrast for normal-size text in high contrast (7:1). */
inline constexpr float minimumHighContrastTextContrast = 7.0f;
/** @brief WCAG 1.4.6 minimum contrast for large text in high contrast (4.5:1). */
inline constexpr float minimumHighContrastLargeTextContrast = 4.5f;
/** @brief WCAG 1.4.11 minimum contrast for UI components and focus indicators (3:1). */
inline constexpr float minimumComponentContrast = 3.0f;
/**
 * @brief This tree's floor for disabled text (3:1).
 *
 * WCAG exempts disabled controls from its contrast criteria; a GUI that lets disabled text fall
 * to the background does not become usable by citing that exemption, so the project keeps a floor
 * of its own.
 */
inline constexpr float minimumDisabledTextContrast = 3.0f;
/** @brief Pixel size at or above which regular-weight text is "large" (18 pt at 96 dpi). */
inline constexpr float largeTextPixels = 24.0f;
/** @brief Pixel size at or above which bold text is "large" (14 pt at 96 dpi). */
inline constexpr float largeBoldTextPixels = 56.0f / 3.0f;

/**
 * @brief Linearises one sRGB channel with the standard transfer function.
 * @param channel Encoded channel in `[0, 1]`; clamped.
 * @return Linear-light channel in `[0, 1]`.
 */
MH_LOTTE_API float lineariseColourChannel(float channel) noexcept;

/**
 * @brief WCAG relative luminance of a display-encoded colour.
 * @param colour sRGB colour; alpha is ignored.
 * @return Luminance in `[0, 1]`, `0` black and `1` white.
 */
MH_LOTTE_API float relativeLuminance(const Text::Colour& colour) noexcept;

/**
 * @brief WCAG contrast ratio of two display-encoded colours.
 * @param a First colour.
 * @param b Second colour.
 * @return Ratio in `[1, 21]`; symmetric, `1` for equal luminance and `21` for black against white.
 */
MH_LOTTE_API float contrastRatio(const Text::Colour& a, const Text::Colour& b) noexcept;

/**
 * @brief Whether an attribute set counts as large text for WCAG.
 * @param attributes Styling whose size and effective weight decide the class.
 * @return True for 24 px or larger, or for bold text at 18.67 px or larger.
 */
MH_LOTTE_API bool isLargeText(const Text::TextAttributes& attributes) noexcept;

/**
 * @brief The contrast ratio an attribute set must meet.
 * @param attributes Styling that decides the size class.
 * @param highContrast Whether the high-contrast thresholds apply.
 * @return 4.5 or 3.0 normally, 7.0 or 4.5 in high contrast.
 */
MH_LOTTE_API float requiredTextContrast(const Text::TextAttributes& attributes,
	bool highContrast = false) noexcept;

/**
 * @brief Moves a foreground colour until it meets a contrast ratio against its background.
 * @param foreground Foreground colour to keep or repair; its alpha is preserved.
 * @param background Opaque background the foreground sits on.
 * @param minimumRatio Ratio the result should reach; a value at or below 1 changes nothing.
 * @return @p foreground unchanged when it already meets the ratio; otherwise a colour with the
 *         nearest luminance that does, the same hue where darkening or mixing toward white keeps
 *         it, and pure white or black when the background leaves no other choice.
 *
 * The solver never fails: if no luminance can reach the ratio (a mid-luminance background), it
 * returns whichever of white or black achieves the better ratio. A caller that needs to know
 * whether the requirement was met compares `contrastRatio()` of the result.
 */
MH_LOTTE_API Text::Colour ensureContrast(const Text::Colour& foreground,
	const Text::Colour& background, float minimumRatio) noexcept;

/**
 * @brief Interpolates two authored colours in the encoded sRGB space.
 * @param colour Starting colour.
 * @param target Colour to move toward.
 * @param amount Fraction in `[0, 1]`; clamped.
 * @return `colour` moved @p amount of the way toward @p target, alpha included.
 */
MH_LOTTE_API Text::Colour blendTowards(const Text::Colour& colour, const Text::Colour& target,
	float amount) noexcept;

/**
 * @brief The disabled-state foreground policy.
 * @param foreground The enabled foreground colour for this surface.
 * @param surface Opaque surface the text sits on.
 * @param floor Contrast floor the disabled colour keeps (see @ref minimumDisabledTextContrast).
 * @return @p foreground blended 45% toward @p surface, then repaired to @p floor.
 *
 * Dimming alone can drop text below legibility; repairing alone leaves it looking enabled. The
 * blend keeps the two states visually distinct, the solver keeps the dimmed state readable.
 */
MH_LOTTE_API Text::Colour disabledForeground(const Text::Colour& foreground,
	const Text::Colour& surface, float floor = minimumDisabledTextContrast) noexcept;

/**
 * @brief The disabled-state surface tint policy.
 * @param tint The enabled tint (usually white, sometimes a colour multiplier).
 * @return @p tint blended 45% toward black with its alpha at 75%, which is how a disabled skin
 *         has always been dimmed - now a named rule instead of a literal at the call site.
 */
MH_LOTTE_API Text::Colour disabledTint(const Text::Colour& tint) noexcept;

} // namespace Gui
} // namespace Lotte

#endif // LTETHEMECONTRAST_HPP

