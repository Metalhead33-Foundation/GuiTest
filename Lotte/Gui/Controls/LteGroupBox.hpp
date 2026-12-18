#ifndef LTEGROUPBOX_HPP
#define LTEGROUPBOX_HPP
/**
 * @file LteGroupBox.hpp
 * @brief A titled frame that owns child nodes: the container primitive.
 *
 * A group box is the first *container* in the control family and it exists to answer one
 * question: how does a composite control hold other controls without becoming an ownership
 * tangle? The answer is the one `RootNode` already gives - `std::shared_ptr`, insertion order,
 * no parent pointers - so children can be moved between containers and the render list stays a
 * flat, sorted vector (`Renderable::updateRenderList`).
 *
 * @section lte_groupbox_layout Layout
 *
 * Absolute placement remains the default: children keep the window-pixel rectangles they were
 * given. A caller that wants a form opts in with @ref Lotte::Gui::GroupBox::setGridLayout() or
 * @ref Lotte::Gui::GroupBox::setFormLayout(); @ref Lotte::Gui::GroupBox::layoutChildren() then
 * measures what each child asks for and places it in a column grid inside the frame. This is deliberately one small grid,
 * not a second layout engine: `LayoutPanel` owns dock/row arithmetic, the base `Widget` owns
 * `preferredSize()`, and a group box only needs the form case a dialog is built from.
 *
 * @section lte_groupbox_layout_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | child rectangles and preferred sizes | `Widget::setPosition` / `Widget::preferredSize` | a parallel bounds type |
 * | the frame and title | `GroupBoxStyle`, `Label`, `drawSkin` | another title painter |
 * | dock/row arithmetic | `LayoutPanel` (left there, not duplicated here) | a second general layout engine |
 *
 * @section lte_groupbox_visual What it draws
 *
 * A border (four thin quads, or a `ThemeElement::Panel` skin when the theme has one) and the
 * title, which is a composed @ref Lotte::Gui::Label above the top-left corner - so a group box is, like
 * every other control here, a label plus a face. The title takes the same @ref Lotte::Gui::TextPainter seam
 * the label uses; without a painter the frame still draws and the title simply has no glyphs.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Lotte/Gui/Controls/LteLabel.hpp>
#include <Lotte/Gui/Core/LteTheme.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <glm/glm.hpp>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief The look a group box falls back to when no theme skin covers it. */
struct GroupBoxStyle {
	/** @brief Frame line colour. */
	glm::fvec4 frame { 0.35f, 0.38f, 0.45f, 1.0f };
	/** @brief Inner fill, drawn only when `filled` is set. */
	glm::fvec4 background { 0.10f, 0.11f, 0.14f, 0.65f };
	/** @brief Frame line thickness in pixels. */
	float lineWidth = 1.0f;
	/** @brief Whether the inner area is filled. */
	bool filled = true;
	/** @brief Distance the title is inset from the frame's top-left corner, in pixels. */
	glm::fvec2 titleInset { 6.0f, 2.0f };
};

/** @brief The layout policy a group box applies when @ref GroupBox::layoutChildren() runs. */
enum class GroupBoxLayout : std::uint8_t {
	Absolute, ///< Children keep their rectangles; layout does nothing.
	Grid,     ///< Left-to-right cells with one common cell width per column.
	Form      ///< Two columns; the first is right-aligned for labels.
};

/** @brief Grid measurements, in pixels. */
struct GroupBoxLayoutOptions {
	/// @brief Whether to place children or leave their rectangles alone.
	GroupBoxLayout mode = GroupBoxLayout::Absolute;
	/// @brief Number of columns; Form forces two.
	int columns = 2;
	/// @brief Gap between columns.
	float columnGap = 8.0f;
	/// @brief Gap between rows.
	float rowGap = 6.0f;
	/// @brief Inset from the frame's inner edge.
	glm::fvec2 padding { 8.0f, 8.0f };
	/// @brief Height reserved below the title before the first row.
	float titleHeight = 18.0f;
};

/** @brief A titled frame owning child nodes. */
class MH_LOTTE_API GroupBox : public Widget {
public:
	/** @brief Shared ownership type used for children, matching @ref RootNode. */
	using ChildPtr = std::shared_ptr<Renderable>;

	/** @brief Creates an empty group with no title. */
	explicit GroupBox(std::string title = {});

	/// @name Title
	///@{
	/** @brief The title text. */
	const std::string& title() const noexcept { return titleLabel_.text(); }
	/** @brief Replaces the title text. */
	void setTitle(std::string value);
	/** @brief The title as a real label, for its attributes, colour and painter. */
	Label& titleLabel() noexcept { return titleLabel_; }
	/** @brief The title as a real label. */
	const Label& titleLabel() const noexcept { return titleLabel_; }
	///@}

	/// @name Children
	///@{
	/** @brief Adds a child if it is non-null and not already present. */
	void addChild(ChildPtr child);
	/**
	 * @brief Removes a child by pointer identity.
	 * @param child Child to remove.
	 * @return True when a child was removed.
	 */
	bool removeChild(const Renderable* child);
	/** @brief Removes every child. */
	void clearChildren();
	/** @brief Children in insertion order. */
	const std::vector<ChildPtr>& children() const noexcept { return children_; }
	/** @brief Number of direct children. */
	std::size_t childCount() const noexcept { return children_.size(); }
	///@}

	/// @name Layout
	///@{
	/** @brief The current layout policy and measurements. */
	const GroupBoxLayoutOptions& layoutOptions() const noexcept { return layout; }
	/** @brief Replaces the layout policy and measures the children immediately. */
	void setLayoutOptions(const GroupBoxLayoutOptions& value);
	/** @brief Places children in @p columns columns with the current gaps. */
	void setGridLayout(int columns = 2, float columnGap = 8.0f, float rowGap = 6.0f);
	/** @brief Places children in a two-column label/field form. */
	void setFormLayout();
	/** @brief Returns to absolute placement without moving children. */
	void setAbsoluteLayout();
	/**
	 * @brief Measures and places every direct `Widget` child according to the policy.
	 *
	 * A non-`Widget` `Renderable` cannot be measured and is left where it is. A child that asks for
	 * a zero preferred size keeps its current size, which is what a manually sized canvas wants.
	 */
	void layoutChildren();
	///@}

	/// @name Appearance
	///@{
	/** @brief The fallback look. */
	const GroupBoxStyle& groupBoxStyle() const noexcept { return style; }
	/** @brief Replaces the fallback look. */
	void setGroupBoxStyle(const GroupBoxStyle& value) noexcept { style = value; }
	/** @brief The theme the frame draws through, or null. */
	const Theme* themedBy() const noexcept { return themedTheme; }
	/** @brief Draws the frame through a `Panel` skin; null restores @ref groupBoxStyle. */
	void setTheme(const Theme* theme) noexcept { themedTheme = theme; }
	///@}

	/// @name Accessibility
	///@{
	/** @brief GroupBox role. */
	AccessibleRole accessibleRole() const noexcept override;
	/** @brief Title as name. */
	AccessibleInfo accessibleInfo() const override;
	///@}

	/// @name Widget
	///@{
	/** @brief Containers do not consume clicks; the hit test belongs to the children. */
	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
				 std::uint8_t clicks) override;
	/** @brief Draws the frame and the title. */
	void render(GuiRenderer& renderer) override;
	/** @brief Invokes @p iterator for every direct child, in insertion order. */
	void iterateOverChildren(const ChildIterator& iterator) override;
	/** @brief Invokes @p iterator for every direct child, in insertion order. */
	void iterateOverChildren(const ConstChildIterator& iterator) const override;
	///@}

protected:
	/** @brief No animation. */
	void timedUpdate(float deltaSeconds) override;

private:
	/** @brief Owned children, in insertion order. */
	std::vector<ChildPtr> children_;
	/** @brief The title, a composed label. */
	Label titleLabel_;
	/** @brief Fallback look. */
	GroupBoxStyle style;
	/** @brief Theme the frame draws through, or null. */
	const Theme* themedTheme = nullptr;
	/** @brief Grid/form policy; absolute by default. */
	GroupBoxLayoutOptions layout;
};

} // namespace Gui
} // namespace Lotte

#endif // LTEGROUPBOX_HPP
