#ifndef LTESCROLLAREA_HPP
#define LTESCROLLAREA_HPP
/**
 * @file LteScrollArea.hpp
 * @brief A viewport over a larger canvas: clipped children plus two scroll bars.
 *
 * This is the control the clip primitive was added for. A scroll area owns a **content extent**
 * (bigger than the widget), a **scroll offset** inside it, and a list of children placed in
 * content space; it positions them at `area + origin - offset` and paints them between
 * `GuiRenderer::pushClip(viewport)` and `popClip()`, so a child that hangs past the viewport is
 * cut off instead of spilling over its neighbours.
 *
 * @section lte_scroll_area_own_children Why it renders its own children
 *
 * The render list is flat: a container is recorded, then its children, and there is no hook
 * between them. A clip has to *bracket* the children's draws, so a scroll area answers
 * `rendersOwnChildren() == true` (`LteGuiRenderable.hpp`), which stops the list from recursing
 * and makes this class responsible for its subtree's order and visibility. The trade is stated
 * where the hook is defined: the area's children are ordered by the area, not by the global
 * z-sort.
 *
 * @section lte_scroll_area_children Children are widgets, in pixels
 *
 * A child is a `Widget` (so a nested group box, tabber or another scroll area composes) placed
 * with a content-space origin and a size in **pixels**. The sandbox converts canvas units before
 * it calls @ref Lotte::Gui::ScrollArea::addChild; the control itself has no notion of a virtual canvas, which is what
 * keeps it usable outside the sandbox.
 *
 * @section lte_scroll_area_bars The bars are ordinary scroll bars
 *
 * `LteScrollBar` is a `Slider` with a page gesture; the area binds each visible bar's range to the
 * scrollable extent, its value to the offset, and its page fraction to `viewport / content`. The
 * two bands are taken out of the viewport (the classic layout), so the content is not hidden
 * under a bar, and a bar that is not needed is hidden rather than disabled.
 *
 * @section lte_scroll_area_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | clipping | `GuiRenderer::pushClip`/`popClip`/`supportsClipping` | a second scissor path |
 * | the bars | `ScrollBar` (`LteScrollBar.hpp`) | a second scrollbar |
 * | the clamp | `std::clamp`, `RangeValue` inside the bar | another range rule |
 * | child ownership and placement | `Gui::Widget` + pixel rectangles | a layout engine |
 *
 * @section lte_scroll_area_todos Deferred
 *
 * Wheel scrolling (`scrollBy` exists; the scene has to forward `SDL_MOUSEWHEEL` and hit-test the
 * area first), smooth/animated scrolling, auto-hide fade, and a rail that shrinks the thumb for
 * very long content (the thumb is `SliderStyle::thumbExtent` of the short axis today). All are
 * quality tiers over this structure.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Lotte/Gui/Controls/LteScrollBar.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <glm/glm.hpp>
#include <cstddef>
#include <memory>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief The look a scroll area falls back to. */
struct ScrollAreaStyle {
	/** @brief Fill of the whole widget when @ref drawBackground is set. */
	glm::fvec4 background { 0.08f, 0.09f, 0.11f, 1.0f };
	/** @brief Whether the background is drawn at all. */
	bool drawBackground = false;
	/** @brief Width of a bar band in pixels. */
	float barThickness = 12.0f;
	/** @brief Gap between the content and a bar band, in pixels. */
	float barGap = 0.0f;
};

/**
 * @brief The clip hook's first real user, and the container the combo box waits for.
 */
class MH_LOTTE_API ScrollArea : public Widget {
public:
	/** @brief One child, its content-space origin and its size, all in pixels. */
	struct ChildPlacement {
		/** @brief The placed widget; the caller owns it. */
		std::shared_ptr<Widget> widget;
		/** @brief Top-left corner in content space. */
		glm::fvec2 origin { 0.0f };
		/** @brief Size of the child. */
		glm::fvec2 size { 0.0f };
	};

	/** @brief Creates an empty area with no content extent. */
	ScrollArea();

	/// @name Content and offset
	///@{
	/** @brief Replaces the content extent (pixels) and re-clamps the offset. */
	void setContentSize(glm::fvec2 size);
	/** @brief The content extent in pixels. */
	glm::fvec2 contentSize() const noexcept { return content; }
	/** @brief The current offset, `0..maximumScrollOffset()`. */
	glm::fvec2 scrollOffset() const noexcept { return offset; }
	/** @brief Scrolls to @p newOffset, clamped, and repositions the children. */
	void setScrollOffset(glm::fvec2 newOffset);
	/** @brief Adds to the offset, clamped. */
	void scrollBy(glm::fvec2 delta);
	/** @brief The largest offset the content allows. */
	glm::fvec2 maximumScrollOffset() const noexcept;
	///@}

	/// @name Children
	///@{
	/**
	 * @brief Places a child in content space.
	 * @param widget Child to own; null is ignored.
	 * @param origin Top-left corner in content space, pixels.
	 * @param size Child size in pixels.
	 */
	void addChild(std::shared_ptr<Widget> widget, glm::fvec2 origin, glm::fvec2 size);
	/**
	 * @brief Removes a child by pointer identity.
	 * @param widget Child to remove.
	 * @return True when it was a child.
	 */
	bool removeChild(const Widget* widget);
	/**
	 * @brief Resizes a placed child, keeping its content origin.
	 * @param widget Child to resize.
	 * @param size New size in pixels.
	 * @return True when it was a child.
	 *
	 * A list inside a scroll area usually wants the viewport's width rather than a width known when
	 * it was added (the combo box's rows are exactly that case).
	 */
	bool setChildSize(const Widget* widget, const glm::fvec2& size);
	/** @brief Removes every child. */
	void clearChildren();
	/** @brief The children in the order they were added. */
	const std::vector<ChildPlacement>& children() const noexcept { return placements; }
	///@}

	/// @name Bars and look
	///@{
	/** @brief The vertical scroll bar, whether or not it is visible. */
	ScrollBar& verticalBar() noexcept { return verticalBar_; }
	/** @brief The horizontal scroll bar, whether or not it is visible. */
	ScrollBar& horizontalBar() noexcept { return horizontalBar_; }
	/** @brief Whether the vertical bar is currently shown. */
	bool verticalBarVisible() const noexcept { return showVertical; }
	/** @brief Whether the horizontal bar is currently shown. */
	bool horizontalBarVisible() const noexcept { return showHorizontal; }
	/** @brief Replaces the bar band width and relayouts. */
	void setBarThickness(float thickness);
	/** @brief The bar band width in pixels. */
	float barThickness() const noexcept { return style.barThickness; }
	/** @brief The fallback look. */
	const ScrollAreaStyle& scrollAreaStyle() const noexcept { return style; }
	/** @brief Replaces the fallback look and relayouts. */
	void setScrollAreaStyle(const ScrollAreaStyle& value);
	/** @brief Draws the bars through a theme (their own `ScrollTrack`/`ScrollThumb` parts). */
	void setTheme(const Theme* theme) noexcept;
	///@}

	/**
	 * @brief The viewport rectangle children are clipped to, in top-left pixels.
	 *
	 * Smaller than the widget when a bar is visible: the bands are taken out of the viewport, so
	 * the content is not hidden under the bars.
	 */
	[[nodiscard]] Gfx::PixelRect viewportRect() const noexcept { return clip; }

	/** @brief A scroll area is a Panel container. */
	AccessibleRole accessibleRole() const noexcept override { return AccessibleRole::Panel; }
	/** @brief Repositions the children and the bars; called by @ref render and the setters. */
	void layout() override;

	/// @name Widget
	///@{
	/** @brief Forwards the click to a bar or the topmost child under @p offset. */
	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
				 std::uint8_t clicks) override;
	/** @brief Forwards motion to the bars and the children. */
	void onPointerMove(const glm::fvec2& offset) override;
	/**
	 * @brief Scrolls the content by whole notches.
	 * @param notches Positive when the wheel turns away from the user.
	 * @param offset Pointer position relative to @ref topLeft().
	 * @return True; a notch over the area is always consumed, even at a limit.
	 *
	 * One notch is a tenth of the viewport, which is the same rule a text editor uses and needs
	 * no per-widget configuration.
	 */
	bool onWheel(float notches, const glm::fvec2& offset) override;
	/** @brief Draws the background, the clipped children and the bars. */
	void render(GuiRenderer& renderer) override;
	/** @brief Yields the children and both bars, so key focus and updates can reach them. */
	void iterateOverChildren(const ChildIterator& iterator) override;
	/** @brief Yields the children and both bars. */
	void iterateOverChildren(const ConstChildIterator& iterator) const override;
	/** @brief A scroll area brackets its children with a clip, so it paints them itself. */
	bool rendersOwnChildren() const noexcept override { return true; }
	///@}

protected:
	/** @brief No animation yet; smooth scrolling is a quality tier. */
	void timedUpdate(float deltaSeconds) override;

private:
	/** @brief Clamps the offset, places the children and syncs the bars. */
	void applyScroll();
	/** @brief Forwards a click to the child under a window-space point. */
	bool forwardClick(const glm::fvec2& point, std::uint8_t button, std::uint8_t state,
					  std::uint8_t clicks);

	/** @brief The scrollable content extent in pixels. */
	glm::fvec2 content { 0.0f };
	/** @brief The clamped scroll offset. */
	glm::fvec2 offset { 0.0f };
	/** @brief Largest offset the content allows, as of the last @ref layout. */
	glm::fvec2 maxOffset { 0.0f };
	/** @brief The clip rectangle children are drawn inside. */
	Gfx::PixelRect clip { 0.0f, 0.0f, 0.0f, 0.0f };
	/** @brief Whether the vertical band is shown. */
	bool showVertical = false;
	/** @brief Whether the horizontal band is shown. */
	bool showHorizontal = false;
	/** @brief Set while the bars are being synced, so their signals cannot re-enter. */
	bool updatingBars = false;
	/** @brief Placed children, in insertion order. */
	std::vector<ChildPlacement> placements;
	/** @brief The vertical scroll bar. */
	ScrollBar verticalBar_;
	/** @brief The horizontal scroll bar. */
	ScrollBar horizontalBar_;
	/** @brief The fallback look. */
	ScrollAreaStyle style;
};

} // namespace Gui
} // namespace Lotte

#endif // LTESCROLLAREA_HPP
