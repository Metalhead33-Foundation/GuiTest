#ifndef LTEANCHORPANEL_HPP
#define LTEANCHORPANEL_HPP
/**
 * @file LteAnchorPanel.hpp
 * @brief A container whose children keep their distance from chosen edges.
 *
 * An anchor is a *relationship*: "stay 10 pixels from the left and stretch with the right edge".
 * Expressing it on an arbitrary widget needs a parent pointer, and the tree does not have one; a
 * container that owns an ordered child list has the same information and can apply the rule itself.
 * This is the layout companion to @ref Lotte::Gui::DockPanel - DockPanel gives an edge a strip,
 * AnchorPanel keeps a free rectangle tied to the edges the child names.
 *
 * @section lte_anchor_model The model
 *
 * Each child stores four margins, measured when it is added (or when its anchors are changed): the
 * distances from its rectangle to the panel's four edges. On every `layout()` call:
 *
 * - `Left` only: the left margin is preserved and the width stays as it is;
 * - `Right` only: the right margin is preserved and the width stays as it is;
 * - `Left | Right`: both margins are preserved, so the child stretches horizontally;
 * - neither: the x axis is left alone;
 * - `Top`, `Bottom`, `Top | Bottom` behave the same way vertically.
 *
 * Margins are remeasured from the child's current rectangle when the anchors change, which is what
 * makes "move the child, then anchor it there" the natural authoring order.
 *
 * @section lte_anchor_input Input
 *
 * Like `DockPanel`, the panel is a layout owner, not a focus stop: it forwards a press to the
 * topmost child under it, follows that child with the release, yields every child to the render and
 * focus walks, and optionally paints a `Panel`-themed background.
 *
 * @section lte_anchor_deferred Deferred
 *
 * - `Anchor` on **any** widget, which still needs the parent pointer/ordered child list in the tree.
 * - Proportional (percentage) anchors and per-axis `AnchorStyles` editing UIs; the margins are
 *   pixels, because that is what a resize actually preserves.
 *
 * @section lte_anchor_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | child ownership and placement | `Gui::Widget` + `setPosition` | a scene-wide layout engine |
 * | edge arithmetic | `Gfx::PixelRect` | a second rectangle type |
 * | the background | `ThemeElement::Panel` + `drawSkin` | an anchor-panel skin |
 * | press forwarding | the `DockPanel`/`Splitter` pattern | a second input router |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/GFX/LteClipSpaceConventions.hpp>
#include <Lotte/Gui/LteGuiRenderer.hpp>
#include <Lotte/Gui/LteTheme.hpp>
#include <Lotte/Gui/LteWidget.hpp>
#include <glm/glm.hpp>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief One edge a child may stay tied to. */
enum class Anchor : std::uint8_t {
	Left = 1u << 0,  /**< Preserve the left margin. */
	Top = 1u << 1,   /**< Preserve the top margin. */
	Right = 1u << 2, /**< Preserve the right margin. */
	Bottom = 1u << 3 /**< Preserve the bottom margin. */
};

/** @brief Bitmask of @ref Anchor values. */
using AnchorStyles = std::uint8_t;

/** @brief Combines two anchors into a mask. */
constexpr AnchorStyles operator|(Anchor left, Anchor right) noexcept
{
	return static_cast<AnchorStyles>(left) | static_cast<AnchorStyles>(right);
}

/** @brief Adds one anchor to a mask. */
constexpr AnchorStyles operator|(AnchorStyles left, Anchor right) noexcept
{
	return left | static_cast<AnchorStyles>(right);
}

/** @brief Tests one anchor bit. */
inline constexpr bool hasAnchor(AnchorStyles styles, Anchor anchor) noexcept
{
	return (styles & static_cast<AnchorStyles>(anchor)) != 0;
}

/** @brief The look an anchor panel falls back to. */
struct AnchorPanelStyle {
	/** @brief Flat fill when the theme has no `panel` skin. */
	glm::fvec4 background { 0.10f, 0.11f, 0.14f, 1.0f };
	/** @brief Whether the background is drawn at all. */
	bool drawBackground = false;
};



/**
 * @brief A container that preserves margins from the edges named by each child.
 *
 * The panel is a layout owner, not a focus stop. Children are placed by their anchors and their
 * margins; a child with no anchor is left at its own rectangle.
 */
class MH_LOTTE_API AnchorPanel : public Widget
{
public:
	/** @brief One anchored child. */
	struct Child {
		/** @brief The widget; null entries are ignored. */
		std::shared_ptr<Widget> widget;
		/** @brief The edges it is tied to. */
		AnchorStyles anchors = 0;
		/** @brief Distance from the widget to each panel edge, captured when it was anchored. */
		float left = 0.0f;
		float top = 0.0f;
		float right = 0.0f;
		float bottom = 0.0f;
	};

	/** @brief Creates an empty panel. */
	AnchorPanel();

	/// @name Children
	///@{
	/**
	 * @brief Appends a child and captures its current margins.
	 * @param widget Widget to place; null is skipped by @ref layout.
	 * @param anchors Edges to preserve.
	 * @return Index of the child in @ref children.
	 */
	int addChild(std::shared_ptr<Widget> widget, AnchorStyles anchors = 0);
	/** @brief Removes @p widget. */
	bool removeChild(const Widget* widget);
	/** @brief Removes every child. */
	void clear();
	/** @brief The children, in insertion order. */
	const std::vector<Child>& children() const noexcept { return childList; }
	/** @brief Changes one child's anchors after recapturing its margins from its current rect. */
	void setChildAnchors(int index, AnchorStyles anchors);
	/** @brief Recaptures one child's margins from its current rect without changing its anchors. */
	void recaptureMargins(int index);
	///@}

	/// @name Layout and appearance
	///@{
	/** @brief Recomputes every child's rectangle; called by the setters and by @ref render. */
	void layout();
	/** @brief The fallback background. */
	const AnchorPanelStyle& anchorPanelStyle() const noexcept { return style; }
	/** @brief Replaces the fallback background. */
	void setAnchorPanelStyle(const AnchorPanelStyle& value) noexcept { style = value; }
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
	/** @brief Captures one child's margins from its current rectangle. */
	void captureMargins(Child& child) const;
	/** @brief Places one child and only emits when its rectangle actually changed. */
	static void place(const std::shared_ptr<Widget>& widget, const glm::fvec2& near,
					  const glm::fvec2& far);

	/** @brief The children, insertion order. */
	std::vector<Child> childList;
	/** @brief The child a press reached, for the release. */
	Widget* pressedChild = nullptr;
	/** @brief Fallback look. */
	AnchorPanelStyle style;
	/** @brief Theme the background draws through, or null. */
	const Theme* themedTheme = nullptr;
};

} // namespace Gui
} // namespace Lotte

#endif // LTEANCHORPANEL_HPP
