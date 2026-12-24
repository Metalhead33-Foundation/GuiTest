#ifndef LTECONTROLPAINT_HPP
#define LTECONTROLPAINT_HPP
/**
 * @file LteControlPaint.hpp
 * @brief Small drawing primitives a control is built from, rather than a widget of its own.
 *
 * @section lte_control_paint_why Why a separate header
 *
 * A widget draws its skin through @ref Lotte::Gui::Theme and its text through a painter, but the
 * marks that belong to *no* skin are neither: a focus ring has to be drawn on top of whatever a
 * widget painted, by something that is not the widget, and a dashed or hatched fill has the same
 * problem. Keeping them here means a control that needs one does not grow a copy of it, and the
 * geometry stays testable without a window - every function emits plain quads and lines into a
 * @ref Lotte::Gui::GuiRenderer, which a test can record.
 *
 * The vocabulary is deliberately small. A primitive earns its place when at least two controls want
 * it and neither owns it; anything that is one widget's idea of itself belongs in that widget.
 *
 * @section lte_control_paint_ring The focus ring
 *
 * @ref Lotte::Gui::drawFocusRing() is a one-pixel dotted rectangle, inset from the outer rectangle so
 * it does not sit on the frame art. Dotted, not solid, for the reason every toolkit since Windows 3
 * has used it: a solid ring is a border and reads as part of the decoration, while a dotted one reads
 * as "the keyboard is here" and survives a background whose colours the ring knows nothing about.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <glm/glm.hpp>

namespace Lotte {
namespace Gui {

/**
 * @brief Draws a dotted one-pixel focus ring inside a rectangle.
 * @param renderer Target renderer.
 * @param topLeft Outer rectangle's top-left corner, in pixels.
 * @param bottomRight Outer rectangle's bottom-right corner, in pixels.
 * @param colour Colour of the dots.
 * @param inset Distance from the outer rectangle to the ring, in pixels; clamped to a half-pixel.
 * @param dash Length of one dash and of the gap after it, in pixels.
 *
 * The dashes are emitted as quads, so the ring lands in the same batch as the widget it belongs to
 * and needs no line primitive, no shader state and no blending mode of its own. A ring whose
 * rectangle is smaller than the inset collapses to nothing rather than drawing outside the widget.
 */
MH_LOTTE_API void drawFocusRing(GuiRenderer& renderer, const glm::fvec2& topLeft,
								const glm::fvec2& bottomRight, const glm::fvec4& colour,
								float inset = 3.0f, float dash = 3.0f);

} // namespace Gui
} // namespace Lotte

#endif // LTECONTROLPAINT_HPP
