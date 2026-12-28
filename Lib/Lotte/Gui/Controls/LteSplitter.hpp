#ifndef LTESPLITTER_HPP
#define LTESPLITTER_HPP
/**
 * @file LteSplitter.hpp
 * @brief A two-pane container with a draggable divider.
 *
 * A scroll area makes *one* surface bigger than its viewport; a splitter divides one rectangle
 * into two independently sized panes and lets the user move the boundary. The two are different
 * jobs, which is why this is not a mode on `ScrollArea`:
 *
 * - the splitter owns two child widgets and **positions** them, so it is the first container whose
 *   children are not content placed in pixel coordinates by the caller;
 * - the divider is the only thing it paints, and the only thing it hit-tests itself - a press
 *   anywhere else belongs to the pane under the pointer and is forwarded there;
 * - the position is one number with two constraints (`minSize` and `minExtra`), not a scroll offset
 *   with a range.
 *
 * @section lte_splitter_layout Layout
 *
 * The widget's rectangle is the whole area. For a **vertical** divider the panes are left and right;
 * for a **horizontal** one they are top and bottom. `setSplitPosition()` is measured in pixels from
 * the start edge to the near edge of the divider. The divider itself takes
 * `dividerThickness` pixels, and the second pane starts after it. Both minimums are honoured until
 * the rectangle is too small to hold them; then the first pane keeps its minimum and the second is
 * squeezed, because a divider dragged past the end is worse than a pane that is narrower than
 * requested.
 *
 * `setSplitRatio()` positions the divider as a fraction of the *movable span* (the extent minus the
 * divider), which is what a proportional layout wants. The splitter stores pixels, not a ratio: a
 * ratio is a request, and a later resize keeps the pixel position (clamped) rather than silently
 * re-proportioning a pane the user chose.
 *
 * @section lte_splitter_input Input
 *
 * A press on the divider starts a drag; motion moves it live and the release ends the drag. The grab
 * offset is preserved, so grabbing the divider near one edge does not jump it under the pointer.
 * A press on a pane is forwarded to that pane (and its release follows the pointer, inside the pane
 * or not). The splitter is a Tab stop: the arrows along its axis nudge the divider by
 * `keyboardStep` pixels, Shift moves by four steps, and Home/End put it at the minimum/maximum.
 *
 * @section lte_splitter_theme Theme
 *
 * The divider is a **`Panel`** in the existing vocabulary, asked for `InMouseFocus` while hovered
 * and `Clicked` while dragged, with `Focused` available for a keyboard user. The grip is three
 * small quads in `SplitterStyle::grip`. No splitter-specific element was added: a divider is a
 * panel strip, exactly as a list body is a table view.
 *
 * @section lte_splitter_deferred Deferred
 *
 * - Docking (`DockStyle`) and a general layout engine: a splitter positions two named children, it
 *   does not re-flow a tree whose parent does not exist yet.
 * - Persisting a ratio across resizes (the caller can store `splitRatio()` and restore it).
 * - More than two panes; compose splitters for that, which is what the reference's nested
 *   `SplitContainer` amounts to.
 *
 * @section lte_splitter_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | child ownership and placement | `Widget` + `setPosition` | a layout engine |
 * | frame art | `ThemeElement::Panel` + `drawSkin`/`clampedBorders` | a splitter skin table |
 * | state bits | `WidgetStateFlag::InMouseFocus`/`Clicked`/`Focused` | a second hover flag |
 * | pixel rectangles | `Gfx::PixelRect` | a splitter-only rect type |
 * | keyboard step | `KeyEvent`/`KeyModifier` | a second key mapping |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/GFX/LteClipSpaceConventions.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Lotte/Gui/Core/LteKeyEvent.hpp>
#include <Lotte/Gui/Core/LteTheme.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <glm/glm.hpp>
#include <memory>

namespace Lotte {
namespace Gui {

/**
 * @brief The direction of the divider, and therefore the arrangement of the panes.
 *
 * `Vertical` means the divider is a vertical line: the first pane is on the left and the second on
 * the right. `Horizontal` means the divider is horizontal: the first pane is on top. Naming the
 * divider instead of the layout removes the usual ambiguity where `Orientation.Horizontal` splits
 * into top and bottom.
 */
enum class SplitOrientation : std::uint8_t {
	Vertical,  /**< Divider vertical; panes left/right. */
	Horizontal /**< Divider horizontal; panes top/bottom. */
};

/** @brief The look a splitter falls back to when no theme covers its `Panel`. */
struct SplitterStyle {
	/** @brief Divider fill. */
	glm::fvec4 divider { 0.20f, 0.22f, 0.27f, 1.0f };
	/** @brief Divider fill while the pointer is over it. */
	glm::fvec4 dividerHover { 0.30f, 0.34f, 0.42f, 1.0f };
	/** @brief Divider fill while it is being dragged. */
	glm::fvec4 dividerActive { 0.42f, 0.48f, 0.58f, 1.0f };
	/** @brief Grip dots drawn on the divider. */
	glm::fvec4 grip { 0.72f, 0.76f, 0.84f, 1.0f };
	/** @brief Width of the divider band, in pixels. */
	float dividerThickness = 6.0f;
	/** @brief Smallest first pane, in pixels. */
	float minSize = 40.0f;
	/** @brief Smallest second pane, in pixels. */
	float minExtra = 40.0f;
	/** @brief Thickness of one grip dot, in pixels. */
	float gripThickness = 2.0f;
	/** @brief Distance between the outer grip dots, in pixels. */
	float gripSpread = 12.0f;
	/** @brief Pixels one arrow key moves the divider. */
	float keyboardStep = 8.0f;

	/** @brief Returns a copy with pixel dimensions scaled by @p uiScale. */
	[[nodiscard]] SplitterStyle scaled(float uiScale) const noexcept
	{
		const float k = uiScale > 0.0f ? uiScale : 1.0f;
		SplitterStyle out = *this;
		out.dividerThickness = std::max(1.0f, dividerThickness * k);
		out.minSize *= k;
		out.minExtra *= k;
		out.gripThickness = std::max(1.0f, gripThickness * k);
		out.gripSpread *= k;
		out.keyboardStep = std::max(1.0f, keyboardStep * k);
		return out;
	}
};

/**
 * @brief Two panes and the divider between them.
 *
 * The panes may be any widgets, including other splitters and scroll areas; the splitter only sets
 * their rectangles. It forwards presses that do not land on its own divider, and it yields both
 * panes to the child iterators, so the focus chain and the render list see them as usual.
 */
class MH_LOTTE_API Splitter : public Widget
{
public:
	/** @brief Creates a vertical splitter with no panes and a centred divider. */
	Splitter();

	/// @name Panes
	///@{
	/** @brief Replaces both panes; either may be null. */
	void setPanes(std::shared_ptr<Widget> first, std::shared_ptr<Widget> second);
	/** @brief The first pane (left/top), or null. */
	Widget* firstPane() const noexcept { return panes[0].get(); }
	/** @brief The second pane (right/bottom), or null. */
	Widget* secondPane() const noexcept { return panes[1].get(); }
	/** @brief One pane's rectangle in top-left pixels. */
	Gfx::PixelRect paneRect(int index) const;
	/** @brief The divider's rectangle in top-left pixels. */
	Gfx::PixelRect dividerRect() const;
	///@}

	/// @name Divider
	///@{
	/** @brief The divider direction; changing it relayouts. */
	void setOrientation(SplitOrientation value);
	/** @brief The divider direction. */
	SplitOrientation orientation() const noexcept { return split; }
	/** @brief A vertical divider resizes horizontally and vice versa. */
	PointerCursor pointerCursor() const noexcept override
	{
		return split == SplitOrientation::Vertical ? PointerCursor::ResizeHorizontal
												   : PointerCursor::ResizeVertical;
	}
	/** @brief Moves the divider to @p position pixels from the start edge, clamped. */
	void setSplitPosition(float position);
	/** @brief The clamped divider position in pixels from the start edge. */
	float splitPosition() const;
	/** @brief Positions the divider as a fraction of the movable span; @p ratio is clamped to 0..1. */
	void setSplitRatio(float ratio);
	/** @brief The divider position as a fraction of the movable span, in 0..1. */
	float splitRatio() const;
	/** @brief Smallest first pane, in pixels. */
	void setMinimumSize(float value);
	/** @brief Smallest first pane, in pixels. */
	float minimumSize() const noexcept { return style.minSize; }
	/** @brief Smallest second pane, in pixels. */
	void setMinimumExtra(float value);
	/** @brief Smallest second pane, in pixels. */
	float minimumExtra() const noexcept { return style.minExtra; }
	/** @brief Divider width, in pixels. */
	void setDividerThickness(float value);
	/** @brief Divider width, in pixels. */
	float dividerThickness() const noexcept { return style.dividerThickness; }
	/** @brief Repositions the divider and the panes; called by the setters and by @ref render. */
	void layout() override;
	///@}

	/// @name Appearance
	///@{
	/** @brief The fallback look. */
	const SplitterStyle& splitterStyle() const noexcept { return style; }
	/** @brief Replaces the fallback look and relayouts. */
	void setSplitterStyle(const SplitterStyle& value);
	/** @brief Draws the divider through a theme's `Panel` element; null restores the style. */
	void setTheme(const Theme* theme) noexcept { themedTheme = theme; }
	/** @brief The theme in force, or null. */
	const Theme* themedBy() const noexcept { return themedTheme; }
	///@}

	/// @name Widget
	///@{
	/** @brief Presses on the divider start a drag; presses elsewhere go to the pane under them. */
	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
				 std::uint8_t clicks) override;
	/** @brief Moves the divider while dragged, and tracks its hover state. */
	void onPointerMove(const glm::fvec2& offset) override;
	/** @brief Arrows along the axis move the divider; Home/End jump to the limits. */
	bool keyPress(const KeyEvent& event) override;
	/** @brief Draws the divider and its grip; the panes are drawn by the render list. */
	void render(GuiRenderer& renderer) override;
	/** @brief A splitter can take focus: its keyboard is the divider. */
	bool selectable() const noexcept override { return true; }
	/** @brief The divider's own highlight is the focus cue; a ring around both panes is noise. */
	bool wantsFocusRing() const noexcept override { return false; }
	/** @brief Yields the two panes. */
	void iterateOverChildren(const ChildIterator& iterator) override;
	/** @brief Yields the two panes. */
	void iterateOverChildren(const ConstChildIterator& iterator) const override;
	///@}

	/** @brief A splitter reports the splitter role, its ratio and increment/decrement actions. */
	AccessibleRole accessibleRole() const noexcept override;
	/** @brief Role, ratio value and Increment/Decrement actions. */
	AccessibleInfo accessibleInfo() const override;
	/** @brief Increment/Decrement move the divider by the style's keyboard step. */
	bool performAccessibleAction(AccessibleAction action, int row = -1, int column = -1) override;

	/** @brief Emitted with the clamped position whenever the divider moves. */
	Elv::Util::Signal<Splitter*, float> splitPositionChanged;


protected:
	/** @brief No animation; the splitter repaints on input only. */
	void timedUpdate(float deltaSeconds) override { (void)deltaSeconds; }

private:
	/** @brief The three numbers the divider's geometry is derived from. */
	struct Geometry {
		float total = 0.0f;
		float thickness = 0.0f;
		float position = 0.0f;
	};
	/** @brief Computes the clamped geometry without changing the stored position. */
	Geometry geometry() const;
	/** @brief The pointer's coordinate along the split axis, in window pixels. */
	float axisOf(const glm::fvec2& point) const noexcept;
	/** @brief Applies @p value, relayouts and emits when the effective position moved. */
	void applyPosition(float value, bool notify);
	/** @brief The pane under a window-space point, or null. */
	Widget* paneAt(const glm::fvec2& point) const;
	/** @brief Sets the divider state bits from the local hover/drag flags. */
	WidgetState dividerState() const noexcept;

	/** @brief The panes; either may be null. */
	std::shared_ptr<Widget> panes[2];
	/** @brief The divider direction. */
	SplitOrientation split = SplitOrientation::Vertical;
	/** @brief Pixel position, before the clamp. */
	float position = 0.0f;
	/** @brief True once a position or ratio was set, or the first layout centred the divider. */
	bool positionSet = false;
	/** @brief True while the divider is being dragged. */
	bool dragging = false;
	/** @brief True while the pointer is over the divider. */
	bool dividerHover = false;
	/** @brief Pointer coordinate when the drag started. */
	float dragStartAxis = 0.0f;
	/** @brief Divider position when the drag started. */
	float dragStartPosition = 0.0f;
	/** @brief The pane a press started in, or null. */
	Widget* pressedPane = nullptr;
	/** @brief Fallback look. */
	SplitterStyle style;
	/** @brief Theme the divider draws through, or null. */
	const Theme* themedTheme = nullptr;
};

} // namespace Gui
} // namespace Lotte

#endif // LTESPLITTER_HPP

