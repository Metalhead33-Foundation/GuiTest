#ifndef LTEFLOWLAYOUT_HPP
#define LTEFLOWLAYOUT_HPP
/**
 * @file LteFlowLayout.hpp
 * @brief A container that places its children left to right and wraps them into rows.
 *
 * `LayoutPanel` consumes edges and anchors; `GroupBox` has its opt-in grid/form. Neither is the
 * strip a toolbar, a tag list or a button row is built from: children of different widths that
 * simply follow each other, and start a new row when the next one does not fit. `FlowLayout` is
 * that container.
 *
 * @section lte_flow_layout_rules The rules
 *
 * - Every visible child is measured through `preferredSize()`; an axis that answers zero or less
 *   keeps the child's current size on that axis, which is the same fallback `GroupBox` uses.
 * - Children are placed left to right at that preferred size. When wrapping is on and the next
 *   child would pass the inner right edge - and the current row already has a child - a new row
 *   starts at the inner left edge.
 * - A row is as tall as its tallest child; children keep their preferred height.
 * - `rowAlignment` (Leading, Center, Trailing) offsets each row's content inside the inner width;
 *   children are never stretched to it, and a row that is wider than the inner width stays at the
 *   leading edge.
 * - Padding insets the inner rectangle. A child wider than the inner width is clamped to it.
 * - Hidden children take no space.
 * - `preferredSize()` answers the single-row strip: padding plus the children's widths and gaps
 *   wide, padding plus the tallest child tall.
 *
 * The container draws nothing of its own; put it inside whichever panel should paint behind it.
 * A click is forwarded to the topmost visible child under the pointer with the same press/release
 * pairing `LayoutPanel` uses.
 *
 * @section lte_flow_layout_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | child size | `Widget::preferredSize()` | a per-child size property |
 * | placement | `Widget::setPosition()` (guarded, like `LayoutPanel::place`) | a second rectangle type |
 * | child ownership | `std::shared_ptr<Widget>` + `Widget::parent()` | another ownership model |
 * | layout pass | `Widget::layout()` via `layoutTree()` | a second pass |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <glm/glm.hpp>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief Horizontal placement of a flow row inside the container's inner width. */
enum class FlowAlignment : std::uint8_t {
	Leading,  /**< Rows start at the inner left edge. */
	Center,   /**< Rows are centred in the inner width. */
	Trailing  /**< Rows end at the inner right edge. */
};

/**
 * @brief A container that flows its children left to right and wraps them into rows.
 */
class MH_LOTTE_API FlowLayout final : public Widget {
public:
	/** @brief Creates an empty flow with the default gaps and wrapping on. */
	FlowLayout();

	/// @name Children
	///@{
	/** @brief Appends a child, sets its parent, lays out and returns its index. */
	int addChild(std::shared_ptr<Widget> widget);
	/** @brief Removes @p widget and clears its parent when this flow owned it. */
	bool removeChild(const Widget* widget);
	/** @brief Removes every child and clears their parents. */
	void clear();
	/** @brief The children in insertion order; null entries never get in. */
	const std::vector<std::shared_ptr<Widget>>& children() const noexcept { return childList; }
	///@}

	/// @name Flow rules
	///@{
	/** @brief Sets the horizontal and vertical gap between children and rows, in pixels. */
	void setGaps(float horizontal, float vertical) noexcept;
	/** @brief Horizontal gap between children in one row. */
	float horizontalGap() const noexcept { return gap.x; }
	/** @brief Vertical gap between rows. */
	float verticalGap() const noexcept { return gap.y; }
	/** @brief Sets the inset between the container's rectangle and its rows. */
	void setPadding(const glm::fvec2& value) noexcept;
	/** @brief Inset between the container's rectangle and its rows. */
	const glm::fvec2& padding() const noexcept { return inset; }
	/** @brief Turns wrapping on or off; with wrapping off everything stays in one row. */
	void setWrap(bool value) noexcept { wrapChildren = value; }
	/** @brief Whether a child that does not fit starts a new row. */
	bool wrap() const noexcept { return wrapChildren; }
	/** @brief Sets how each row is aligned inside the inner width. */
	void setRowAlignment(FlowAlignment value) noexcept { rowAlign = value; }
	/** @brief How each row is aligned inside the inner width. */
	FlowAlignment rowAlignment() const noexcept { return rowAlign; }
	///@}

	/// @name Layout and Widget
	///@{
	/** @brief Places every visible child, wrapping rows where needed. */
	void layout() override;
	/** @brief The single-row size the children ask for, including padding and gaps. */
	glm::fvec2 preferredSize() const override;
	/** @brief Forwards the press or release to the topmost visible child under the pointer. */
	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
				 std::uint8_t clicks) override;
	/** @brief Draws nothing; the children are drawn by the render list. */
	void render(GuiRenderer& renderer) override;
	/** @brief A flow is a layout, not a focus stop. */
	bool selectable() const noexcept override { return false; }
	/** @brief Yields the children, insertion order. */
	void iterateOverChildren(const ChildIterator& iterator) override;
	/** @brief Yields the children, insertion order. */
	void iterateOverChildren(const ConstChildIterator& iterator) const override;
	///@}

protected:
	/** @brief No animation. */
	void timedUpdate(float deltaSeconds) override { (void)deltaSeconds; }

private:
	/** @brief The topmost visible child under a window-space point. */
	Widget* childAt(const glm::fvec2& point) const;

	/** @brief The children, insertion order. */
	std::vector<std::shared_ptr<Widget>> childList;
	/** @brief Horizontal and vertical gap. */
	glm::fvec2 gap { 8.0f, 4.0f };
	/** @brief Inset from the container's rectangle. */
	glm::fvec2 inset { 0.0f, 0.0f };
	/** @brief How each row is aligned inside the inner width. */
	FlowAlignment rowAlign = FlowAlignment::Leading;
	/** @brief Whether a child that does not fit wraps to the next row. */
	bool wrapChildren = true;
	/** @brief The child a press reached. */
	Widget* pressedChild = nullptr;
};

} // namespace Gui
} // namespace Lotte

#endif // LTEFLOWLAYOUT_HPP

