#ifndef LTEPOPUPHOST_HPP
#define LTEPOPUPHOST_HPP
/**
 * @file LtePopupHost.hpp
 * @brief A surface for content that has to escape its owner's rectangle.
 *
 * A drop-down list is the reason this exists. Every other control in Lotte draws inside its own
 * rectangle: the scene routes a click to the rectangle the pointer is in, the render list sorts by
 * z-index, and a child is drawn where its parent put it. A list that hangs below a 30-pixel header
 * breaks all three assumptions at once - it is taller than its owner, it must be painted *over*
 * whatever is behind the owner, and a click on it must not also reach the control underneath.
 *
 * @section lte_popup_host_model The model
 *
 * The host owns a **stack** of content widgets, all positioned in window space by whoever opened
 * them. The scene owns exactly one host and adds it to the tree last with a high z-index, so:
 *
 * - painting is simply "draw every level, bottom to top" (`rendersOwnChildren()` is true, the host
 *   draws them);
 * - input goes through @ref Lotte::Gui::PopupHost::widgetAt first, which answers the *topmost* level
 *   under the point. A press inside any level goes only there - a press inside a drop-down cannot
 *   also press the button it covers;
 * - a press outside **every** level dismisses the whole stack
 *   (@ref Lotte::Gui::PopupHost::dismissed), which is the behaviour every menu and every combo box
 *   has;
 * - Escape closes the top level only, because a submenu is dismissed before its parent; Tab closes
 *   the whole stack and hands the key back.
 *
 * The stack is what makes a menu with submenus possible: the parent menu and the submenu are two
 * levels, both visible at once, and a press on the parent while the submenu is open still reaches
 * the parent. A single-content popup is simply a stack of one, which is why a combo box needed no
 * change beyond which method it calls.
 *
 * @section lte_popup_host_bounds Bounds
 *
 * @ref Lotte::Gui::PopupHost::setBounds is the area content may use - the window, in practice. It is
 * not a clip: it is the answer to "does the list fit below its header", which the opener has to ask
 * before it decides to open upwards instead.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <glm/glm.hpp>
#include <memory>

namespace Lotte {
namespace Gui {

/**
 * @brief Owns the widgets that are allowed to draw outside their parent, as a stack.
 *
 * The host does not position, size or style its content; it forwards input, draws it and reports a
 * dismissal. That keeps it reusable: a drop-down list, a context menu, a submenu and a tooltip
 * banner are all "some widget over everything else".
 */
class MH_LOTTE_API PopupHost : public Widget
{
public:
	/** @brief Creates an empty host. */
	PopupHost();

	/// @name Bounds and content
	///@{
	/**
	 * @brief Sets the area popup content may use.
	 * @param topLeft Top-left corner in window pixels.
	 * @param bottomRight Bottom-right corner in window pixels.
	 */
	void setBounds(const glm::fvec2& topLeft, const glm::fvec2& bottomRight);
	/** @brief The area popup content may use, as `[topLeft, bottomRight]`. */
	const glm::fvec2* bounds() const noexcept { return boundPair; }
	/**
	 * @brief Shows @p content as the only level, replacing whatever was shown.
	 * @param content Widget to display; its rectangle is already in window space.
	 *
	 * The host keeps a shared reference, so the opener can drop its own and the content stays alive
	 * for as long as it is on screen. Replacing a stack removes its levels but does not emit
	 * @ref dismissed - the caller is taking the surface over, not dismissing what was on it.
	 * @ref levelClosed still fires for each removed level, so a menu can reset its submenu state.
	 */
	void open(std::shared_ptr<Widget> content);
	/**
	 * @brief Shows @p content *on top of* the current stack.
	 * @param content Widget to display; its rectangle is already in window space.
	 *
	 * This is what a submenu calls. The parent stays visible underneath and keeps receiving the
	 * motion and presses that land on it.
	 */
	void push(std::shared_ptr<Widget> content);
	/** @brief Removes every level. */
	void close();
	/**
	 * @brief Removes the top level only.
	 * @return True when a level was removed.
	 *
	 * Emits @ref levelClosed for it, and @ref dismissed when that was the last level - which is
	 * what Escape does to a submenu without closing the menu it came from.
	 */
	bool closeTop();
	/**
	 * @brief Removes @p content and every level above it.
	 * @param content Level to remove; null or absent is ignored.
	 * @return True when the content was on the stack.
	 *
	 * A child cannot outlive its parent, which is why the levels above go with it.
	 */
	bool closeContent(Widget* content);
	/** @brief True while at least one level is shown. */
	bool isOpen() const noexcept { return !popups.empty(); }
	/** @brief Number of open levels; one for a combo box's list. */
	std::size_t depth() const noexcept { return popups.size(); }
	/** @brief The top level, or null. */
	Widget* content() const noexcept { return popups.empty() ? nullptr : popups.back().get(); }
	/** @brief The open levels, bottom first. */
	const std::vector<std::shared_ptr<Widget>>& contents() const noexcept { return popups; }
	/**
	 * @brief The topmost level under @p point, or null.
	 * @param point Position in window pixels.
	 */
	Widget* widgetAt(const glm::fvec2& point) const noexcept;
	///@}

	/// @name Widget
	///@{
	/** @brief A press inside a level goes to it; one outside every level dismisses the stack. */
	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
				 std::uint8_t clicks) override;
	/** @brief Forwards motion to every level, so a parent menu can clear its own highlight. */
	void onPointerMove(const glm::fvec2& offset) override;
	/** @brief Forwards a wheel notch to the topmost level under the pointer. */
	bool onWheel(float notches, const glm::fvec2& offset) override;
	/** @brief Offers the key to the top level, then handles Escape and Tab. */
	bool keyPress(const KeyEvent& event) override;
	/** @brief Draws every level, bottom to top. */
	void render(GuiRenderer& renderer) override;
	/** @brief Yields every level, bottom first. */
	void iterateOverChildren(const ChildIterator& iterator) override;
	/** @brief Yields every level, bottom first. */
	void iterateOverChildren(const ConstChildIterator& iterator) const override;
	/** @brief The host paints the stack itself, on top of everything else. */
	bool rendersOwnChildren() const noexcept override { return true; }
	/** @brief An empty host takes no part in rendering. */
	bool visible() const noexcept override { return !popups.empty(); }
	///@}

	/**
	 * @brief Emitted when the whole stack has been dismissed and is now empty.
	 *
	 * A press outside every level, Escape on the last level, Tab, or @ref close. Listeners use it to
	 * drop their own "open" bookkeeping; they must not assume *which* level caused it.
	 */
	Elv::Util::Signal<> dismissed;
	/** @brief Emitted for every level that leaves the stack, top first. */
	Elv::Util::Signal<Widget*> levelClosed;
	/**
	 * @brief Emitted with the window-space point of the press that dismissed the stack.
	 *
	 * A menu bar needs it: the press that closed its menu landed on one of its own titles, and the
	 * bar has to be able to switch to that menu even though the host consumed the click. Emitted
	 * before @ref dismissed, so a listener that wants to reopen can still see the point.
	 */
	Elv::Util::Signal<glm::fvec2> dismissedAt;

protected:
	/** @brief No animation; a popup repaints on input only. */
	void timedUpdate(float deltaSeconds) override { (void)deltaSeconds; }

private:
	/** @brief Removes the levels in @p closing and reports them, top first. */
	void reportClosed(const std::vector<std::shared_ptr<Widget>>& closing);
	/** @brief The open levels, bottom first. */
	std::vector<std::shared_ptr<Widget>> popups;
	/**
	 * @brief The level a press was delivered to, or null.
	 *
	 * The release belongs to the same level even when the pointer left it - a drag inside a list
	 * ends only when the list hears the release - and a popup that was *opened* by a press must not
	 * be dismissed by that gesture's release. Keeping the pressed level is what makes both true
	 * without the host having to remember when the stack changed.
	 */
	Widget* pressedLevel = nullptr;
	/** @brief The usable area, as `[topLeft, bottomRight]`. */
	glm::fvec2 boundPair[2] = { glm::fvec2(0.0f), glm::fvec2(0.0f) };
};

} // namespace Gui
} // namespace Lotte

#endif // LTEPOPUPHOST_HPP
