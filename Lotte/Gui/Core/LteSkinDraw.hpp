#ifndef LTESKINDRAW_HPP
#define LTESKINDRAW_HPP
/**
 * @file LteSkinDraw.hpp
 * @brief Drawing a themed skin that keeps its borders at any size.
 *
 * @section lte_skin_why Why one quad is wrong
 *
 * A themed part is authored once, at the size the atlas packed it: a button face is 128x48 with a
 * 12-pixel bevel, a field frame is 256x40 with an 8-pixel rim. Drawing that part as a *single*
 * stretched quad scales everything with the destination - the bevel of a 48-pixel face drawn into a
 * 300-pixel field becomes a 75-pixel border, and a part whose art is a grid shows its holes. That is
 * not a theming bug, it is a drawing bug: a nine-slice has to be drawn as nine quads, so that the
 * four corners keep their size, the four edges stretch along one axis only, and the middle stretches
 * along both.
 *
 * @section lte_skin_contract The contract
 *
 * @ref Lotte::Gui::drawSkin() is that drawing, and it is the only place the nine quads are computed.
 * A skin with no `slice` - a gem, an icon, a flat region - falls back to one quad, so a caller never
 * has to ask which kind it is holding. @ref Lotte::Gui::clampedBorders() answers the same geometry
 * *without* drawing, which is what a widget needs before it places a caption, a row or an icon
 * inside the frame: the border it must stay clear of is exactly the number reported there.
 *
 * @section lte_skin_source The source rectangle
 *
 * `ThemeSkin::sourceSize` is the part's pixel size in the atlas; when it is zero the skin is treated
 * as a single region (one quad) because the bands cannot be expressed as fractions of nothing. The
 * theme loader fills it from the manifest, so a procedural atlas gets nine-slicing for free.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Lotte/Gui/Core/LteTheme.hpp>
#include <glm/glm.hpp>

namespace Lotte {
namespace Gui {

/**
 * @brief The border the four corners occupy when @p skin is drawn at @p destination, in pixels.
 * @param skin Skin to measure.
 * @param destination Size the skin will be drawn at.
 * @return `(left, top, right, bottom)`, clamped so the bands always fit the destination.
 *
 * Clamping matters: a 40-pixel-wide skin with 30-pixel side bands drawn into a 20-pixel button would
 * otherwise produce inverted quads. When the bands do not fit they are scaled down proportionally,
 * which keeps the *look* of the frame rather than collapsing it.
 */
MH_LOTTE_API glm::fvec4 clampedBorders(const ThemeSkin& skin, const glm::fvec2& destination) noexcept;

/**
 * @brief The border @p skin may occupy when the middle has to be at least @p centralMinimum big.
 * @param skin Skin to measure.
 * @param destination Size the skin will be drawn at.
 * @param centralMinimum Smallest central slice the content needs, in pixels (a line of text, a row).
 * @return `(left, top, right, bottom)`, never larger than @ref clampedBorders returns.
 *
 * @ref clampedBorders guards the frame: the bands must fit the destination. This guards the
 * *content*, and it is the other half of the same contract. A 14-pixel-band frame drawn on a
 * 35-pixel-tall field leaves a 7-pixel strip in the middle, and a centred 22-pixel line of text in that
 * strip hangs over both bands - "the text is on the border" is what a nine-slice looks like when the
 * middle is smaller than what it is asked to hold. The bands yield here, proportionally and on the
 * axis that is short, so the content keeps its space and the art keeps its shape as far as it can.
 *
 * When the destination cannot hold @p centralMinimum on an axis at all the bands collapse to zero:
 * the content wins, because clipping the text is worse than a frame without a rim.
 */
MH_LOTTE_API glm::fvec4 fittedBorders(const ThemeSkin& skin, const glm::fvec2& destination,
									  const glm::fvec2& centralMinimum) noexcept;

/**
 * @brief Draws @p skin into a rectangle, nine-sliced when it has bands.
 * @param renderer Target renderer.
 * @param skin Skin to draw; a zero texture is skipped.
 * @param topLeft Destination top-left corner in pixels.
 * @param bottomRight Destination bottom-right corner in pixels.
 * @param tint Multiplied into the skin's own tint, for hover and disabled states.
 *
 * Nine quads at most, one when the skin carries no slice. Corners keep their authored size, the
 * edges stretch along one axis and the middle along both - which is the whole point of the
 * nine-slice contract in @ref Lotte::Gui::ThemeSkin.
 */
MH_LOTTE_API void drawSkin(GuiRenderer& renderer, const ThemeSkin& skin, const glm::fvec2& topLeft,
						   const glm::fvec2& bottomRight,
						   const glm::fvec4& tint = glm::fvec4(1.0f));

/**
 * @brief Draws @p skin with border bands the caller has already fitted.
 * @param renderer Target renderer.
 * @param skin Skin to draw; a zero texture is skipped.
 * @param topLeft Destination top-left corner in pixels.
 * @param bottomRight Destination bottom-right corner in pixels.
 * @param tint Multiplied into the skin's own tint.
 * @param borders Destination bands, as @ref fittedBorders would return them.
 *
 * The widget that has to fit a caption inside the frame computes the bands *before* drawing, because
 * it needs them for the text box as well. This overload is how it draws with exactly the numbers it
 * laid the text out with, so the two cannot drift: the UVs still come from the authored slice, only
 * the destination rectangles shrink.
 */
MH_LOTTE_API void drawSkin(GuiRenderer& renderer, const ThemeSkin& skin, const glm::fvec2& topLeft,
						   const glm::fvec2& bottomRight, const glm::fvec4& tint,
						   const glm::fvec4& borders);

} // namespace Gui
} // namespace Lotte

#endif // LTESKINDRAW_HPP
