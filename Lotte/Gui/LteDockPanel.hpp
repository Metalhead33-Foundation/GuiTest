#ifndef LTEDOCKPANEL_HPP
#define LTEDOCKPANEL_HPP
/**
 * @file LteDockPanel.hpp
 * @brief A container that fills its edges with an ordered list of children.
 *
 * Docking is usually a property of a *child*: a control says "dock to the top" and its parent lays
 * it out. That needs a parent pointer and an ordered child list, which the scene's flat render tree
 * does not have. This container owns both: it keeps its children in insertion order, gives each one
 * an edge, and lays them out itself. It is the same trade the splitter makes for two panes, extended
 * to N children.
 *
 * @section lte_dock_layout Layout
 *
 * The panel's rectangle is inset by @ref Lotte::Gui::DockPanelStyle::padding. Every child with an
 * edge style takes a strip from the remaining rectangle in insertion order: `Top` and `Bottom` take
 * the full remaining width and a height, `Left` and `Right` the full remaining height and a width.
 * A thickness of zero means "the child's current size along that axis", so a toolbar can arrive
 * already sized. `Fill` children are laid out **after** every edge child, whatever their insertion
 * order, and all get what is left - a Fill is the page, not a peer of the strips. `None` children
 * are left at their own rectangles; the panel does not position them.
 *
 * @section lte_dock_input Input
 *
 * The scene routes a press to a root widget, so the panel forwards a press to the topmost child
 * whose rectangle contains it, and the release to the same child even when the pointer has left the
 * panel. Motion reaches the children through the ordinary hover walk because the panel does **not**
 * claim `rendersOwnChildren()`: the render list still paints the children and the scene still walks
 * them for hover and focus.
 *
 * @section lte_dock_theme Theme
 *
 * The panel paints an optional background through `ThemeElement::Panel` (state `InMouseFocus` while
 * the pointer is over it), or a flat fill from @ref Lotte::Gui::DockPanelStyle when no theme
 * answers. It has no frame of its own: a dock panel is a layout, not a group box.
 *
 * @section lte_dock_deferred Deferred
 *
 * - A `Dock` property on **any** widget, which needs a parent pointer and an ordered child list in
 *   the tree - the engine this container exists to avoid for now.
 * - Dock guides, auto-hide, floating panes and drag-and-drop docking: window-management features
 *   over this layout, not another arithmetic.
 * - A splitter docking a child to a resizable edge; compose a `Splitter` inside a `Fill` child.
 *
 * @section lte_dock_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | child ownership and placement | `Gui::Widget` + `setPosition` | a scene-wide layout engine |
 * | the background art | `ThemeElement::Panel` + `drawSkin` | a dock-panel skin table |
 * | press forwarding and release tracking | the same pattern as `Splitter`/`ScrollArea` | a second input router |
 * | geometry | `Gfx::PixelRect` | a dock-only rectangle |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/GFX/LteClipSpaceConventions.hpp>
#include <Lotte/Gui/LteGuiRenderer.hpp>
#include <Lotte/Gui/LteTheme.hpp>
#include <Lotte/Gui/LteWidget.hpp>
#include <glm/glm.hpp>
#include <cstddef>
#include <memory>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief The edge a child is docked to. */
enum class DockStyle : std::uint8_t {
	None,   /**< Absolute: the panel does not position it. */
	Top,    /**< Full remaining width, from the top. */
	Bottom, /**< Full remaining width, from the bottom. */
	Left,   /**< Full remaining height, from the left. */
	Right,  /**< Full remaining height, from the right. */
	Fill    /**< Whatever is left after every edge child. */
};

/** @brief The look a dock panel falls back to. */
struct DockPanelStyle {
	/** @brief Flat fill when the theme has no `panel` skin. */
	glm::fvec4 background { 0.10f, 0.11f, 0.14f, 1.0f };
	/** @brief Whether the background is drawn at all. */
	bool drawBackground = false;
	/** @brief Inset from the panel's rectangle, in pixels. */
	glm::fvec2 padding { 0.0f };
};

/**
 * @brief An edge-docking container over an ordered child list.
 *
 * The panel is a layout owner, not a focus stop: its children are the controls. It yields them to
 * the child iterators, forwards presses to the topmost one under the pointer, and paints only an
 * optional background.
 */
class MH_LOTTE_API DockPanel : public Widget
{
public:
	/** @brief One docked child. */
	struct Child {
		/** @brief The widget; null entries are ignored and skipped. */
		std::shared_ptr<Widget> widget;
		/** @brief The edge it occupies. */
		DockStyle dock = DockStyle::Top;
		/** @brief Thickness in pixels; zero uses the widget's current axis size. */
		float size = 0.0f;
	};

	/** @brief Creates an empty panel. */
	DockPanel();

	/// @name Children
	///@{
	/**
	 * @brief Appends a child.
	 * @param widget Widget to place; null is ignored by @ref layout.
	 * @param dock Edge to dock it to.
	 * @param size Thickness; zero uses the widget's current size along the dock axis.
	 * @return Index of the child in @ref children.
	 */
	int addChild(std::shared_ptr<Widget> widget, DockStyle dock = DockStyle::Top,
				 float size = 0.0f);
	/** @brief Removes @p widget. */
	bool removeChild(const Widget* widget);
	/** @brief Removes every child. */
	void clear();
	/** @brief The children, in insertion order. */
	const std::vector<Child>& children() const noexcept { return childList; }
	/** @brief Changes one child's edge. */
	void setChildDock(int index, DockStyle dock);
	/** @brief Changes one child's thickness; zero means its current axis size. */
	void setChildSize(int index, float size);
	///@}

	/// @name Layout and appearance
	///@{
	/** @brief Inset from the panel's rectangle, in pixels. */
	void setPadding(glm::fvec2 padding);
	/** @brief Inset from the panel's rectangle, in pixels. */
	const glm::fvec2& padding() const noexcept { return style.padding; }
	/** @brief Recomputes every child's rectangle; called by the setters and by @ref render. */
	void layout();
	/** @brief The fallback background and padding. */
	const DockPanelStyle& dockPanelStyle() const noexcept { return style; }
	/** @brief Replaces the fallback background and padding. */
	void setDockPanelStyle(const DockPanelStyle& value);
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
	/** @brief Draws the optional background; the children are drawn by the render list. */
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
	/** @brief The topmost visible child under a window-space point, or null. */
	Widget* childAt(const glm::fvec2& point) const;
	/** @brief Places one child and only emits when its rectangle actually changed. */
	static void place(const std::shared_ptr<Widget>& widget, const glm::fvec2& near,
					  const glm::fvec2& far);
	/** @brief The state bits the background skin lookup uses. */
	WidgetState backgroundState() const noexcept;

	/** @brief The children, insertion order. */
	std::vector<Child> childList;
	/** @brief The child a press reached, for the release. */
	Widget* pressedChild = nullptr;
	/** @brief Fallback look. */
	DockPanelStyle style;
	/** @brief Theme the background draws through, or null. */
	const Theme* themedTheme = nullptr;
};

} // namespace Gui
} // namespace Lotte

#endif // LTEDOCKPANEL_HPP

