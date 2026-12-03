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
#include <Lotte/Gui/LteGuiRenderer.hpp>
#include <Lotte/Gui/LteTheme.hpp>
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

} // namespace Gui
} // namespace Lotte

#endif // LTESKINDRAW_HPP
