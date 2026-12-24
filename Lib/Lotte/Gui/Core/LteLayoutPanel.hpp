#ifndef LTELAYOUTPANEL_HPP
#define LTELAYOUTPANEL_HPP
/**
 * @file LteLayoutPanel.hpp
 * @brief The general layout container: one ordered child list, properties read from the widgets.
 *
 * `DockPanel` and `AnchorPanel` each own the per-child rule they apply. This panel is the general
 * form the deferred "parent/ordered-child" work needed: the child carries `Widget::dock()`,
 * `Widget::dockSize()` and `Widget::anchors()`, and the panel reads those properties on every
 * layout. A widget therefore says how it wants to be treated; the container supplies the rectangle
 * and the order. The panel also sets `Widget::parent()` on add and clears it on remove, so a child
 * can answer "who owns me" without a scene-wide search.
 *
 * @section lte_layoutpanel_order Order
 *
 * Edge children (`Top`/`Bottom`/`Left`/`Right`) consume the remaining rectangle in insertion order;
 * `Fill` children then get what is left; anchor/manual children are placed against the **full** panel
 * rectangle, not the leftover strip. A dock wins over anchors when both are set, because a widget
 * cannot simultaneously consume an edge and keep a margin from it.
 *
 * @section lte_layoutpanel_anchors Anchor capture
 *
 * The panel stores each child's four margins and the anchor mask they were captured for. When the
 * child's `anchors()` changes, the next layout recaptures the margins from the rectangle the child
 * currently has; otherwise a resize preserves the original margins. This is the same
 * "move it, then anchor it" rule `AnchorPanel` documents, now driven by the child's property.
 *
 * @section lte_layoutpanel_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | edge vocabulary | `LteLayout.hpp` (`DockStyle`, `Anchor`) | a second enum |
 * | child ownership | `Widget::parent()` | a separate parent map |
 * | placement | `Widget::setPosition` | a scene-wide layout engine |
 * | background/press | `DockPanel`/`AnchorPanel` pattern | another input router |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/GFX/LteClipSpaceConventions.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Lotte/Gui/Core/LteLayout.hpp>
#include <Lotte/Gui/Core/LteTheme.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <glm/glm.hpp>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief The look a layout panel falls back to. */
struct LayoutPanelStyle {
	/** @brief Flat fill when the theme has no `panel` skin. */
	glm::fvec4 background { 0.10f, 0.11f, 0.14f, 1.0f };
	/** @brief Whether the background is drawn at all. */
	bool drawBackground = false;
};

/**
 * @brief A container that applies the layout properties carried by its children.
 *
 * Children are identified by `Widget::dock()` / `Widget::anchors()` / `Widget::dockSize()`; the
 * panel keeps only the captured anchor margins and the press target it needs.
 */
class MH_LOTTE_API LayoutPanel : public Widget
{
public:
	/** @brief One child and the margins its anchors were captured with. */
	struct Child {
		/** @brief The widget; null entries are ignored. */
		std::shared_ptr<Widget> widget;
		/** @brief Margins captured for @ref capturedAnchors. */
		float left = 0.0f;
		float top = 0.0f;
		float right = 0.0f;
		float bottom = 0.0f;
		/** @brief The mask in force when those margins were captured. */
		AnchorStyles capturedAnchors = 0;
	};

	/** @brief Creates an empty panel. */
	LayoutPanel();

	/** @brief Panel role for the accessible tree; a container with no semantics of its own. */
	AccessibleRole accessibleRole() const noexcept override { return AccessibleRole::Panel; }

	/// @name Children
	///@{
	/** @brief Appends a child, sets its parent and captures its current anchor margins. */
	int addChild(std::shared_ptr<Widget> widget);
	/** @brief Removes @p widget and clears its parent when this panel owned it. */
	bool removeChild(const Widget* widget);
	/** @brief Removes every child and clears their parents. */
	void clear();
	/** @brief The children, insertion order. */
	const std::vector<Child>& children() const noexcept { return childList; }
	/** @brief Recaptures one child's anchor margins from its current rectangle. */
	void recaptureMargins(int index);
	///@}

	/// @name Layout and appearance
	///@{
	/** @brief Applies every child's dock/anchor properties. */
	void layout() override;
	/** @brief The size the docked children need, in their insertion order. */
	glm::fvec2 preferredSize() const override;
	/** @brief The fallback background. */
	const LayoutPanelStyle& layoutPanelStyle() const noexcept { return style; }
	/** @brief Replaces the fallback background. */
	void setLayoutPanelStyle(const LayoutPanelStyle& value) noexcept { style = value; }
	/** @brief Paints the background through a theme's `Panel` element. */
	void setTheme(const Theme* theme) noexcept { themedTheme = theme; }
	/** @brief The theme in force, or null. */
	const Theme* themedBy() const noexcept { return themedTheme; }
	///@}

	/// @name Widget
	///@{
	/** @brief Forwards a press to the topmost child under the pointer. */
	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
				 std::uint8_t clicks) override;
	/** @brief Draws the optional background; children are drawn by the render list. */
	void render(GuiRenderer& renderer) override;
	/** @brief A panel is a layout, not a focus stop. */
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
	/** @brief Captures a child's margins from its current rectangle. */
	void captureMargins(Child& child) const;
	/** @brief The topmost visible child under a window-space point. */
	Widget* childAt(const glm::fvec2& point) const;
	/** @brief Places a child only when its rectangle changed. */
	static void place(const std::shared_ptr<Widget>& widget, const glm::fvec2& near,
					  const glm::fvec2& far);

	/** @brief The children, insertion order. */
	std::vector<Child> childList;
	/** @brief The child a press reached. */
	Widget* pressedChild = nullptr;
	/** @brief Fallback look. */
	LayoutPanelStyle style;
	/** @brief Theme the background draws through, or null. */
	const Theme* themedTheme = nullptr;
};

} // namespace Gui
} // namespace Lotte

#endif // LTELAYOUTPANEL_HPP

