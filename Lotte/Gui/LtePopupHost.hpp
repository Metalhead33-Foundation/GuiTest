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
 * The host is a single widget with **one** content child, positioned in window space by whoever
 * opened it. The scene owns exactly one host and adds it to the tree last with a high z-index, so:
 *
 * - painting is simply "draw the content" (`rendersOwnChildren()` is true, the host draws it);
 * - input goes through @ref Lotte::Gui::PopupHost::widgetAt first and, when the pointer is inside
 *   the content, **only** to the content - a press inside a drop-down cannot also press the button
 *   it covers;
 * - a press outside the content dismisses the host (@ref Lotte::Gui::PopupHost::dismissed), which
 *   is the behaviour every menu and every combo box has.
 *
 * @section lte_popup_host_bounds Bounds
 *
 * @ref Lotte::Gui::PopupHost::setBounds is the area content may use - the window, in practice. It is
 * not a clip: it is the answer to "does the list fit below its header", which the opener has to ask
 * before it decides to open upwards instead.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/LteWidget.hpp>
#include <Elvavena/Util/ElvSignal.hpp>
#include <glm/glm.hpp>
#include <memory>

namespace Lotte {
namespace Gui {

/**
 * @brief Owns at most one widget that is allowed to draw outside its parent.
 *
 * The host does not position, size or style its content; it forwards input, draws it and reports a
 * dismissal. That keeps it reusable: a drop-down list, a context menu and a tooltip banner are all
 * "some widget over everything else".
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
	 * @brief Shows @p content, replacing whatever was shown.
	 * @param content Widget to display; its rectangle is already in window space.
	 *
	 * The host keeps a shared reference, so the opener can drop its own and the content stays alive
	 * for as long as it is on screen.
	 */
	void open(std::shared_ptr<Widget> content);
	/** @brief Removes the content, if any. */
	void close();
	/** @brief True while content is shown. */
	bool isOpen() const noexcept { return contentWidget != nullptr; }
	/** @brief The content widget, or null. */
	Widget* content() const noexcept { return contentWidget.get(); }
	/**
	 * @brief The content widget under @p point, or null.
	 * @param point Position in window pixels.
	 */
	Widget* widgetAt(const glm::fvec2& point) const noexcept;
	///@}

	/// @name Widget
	///@{
	/** @brief A press inside the content goes to it; one outside dismisses the host. */
	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
				 std::uint8_t clicks) override;
	/** @brief Forwards motion to the content. */
	void onPointerMove(const glm::fvec2& offset) override;
	/** @brief Forwards a wheel notch to the content. */
	bool onWheel(float notches, const glm::fvec2& offset) override;
	/** @brief Forwards a key to the content. */
	bool keyPress(const KeyEvent& event) override;
	/** @brief Draws the content. */
	void render(GuiRenderer& renderer) override;
	/** @brief Yields the content. */
	void iterateOverChildren(const ChildIterator& iterator) override;
	/** @brief Yields the content. */
	void iterateOverChildren(const ConstChildIterator& iterator) const override;
	/** @brief The host paints the content itself, on top of everything else. */
	bool rendersOwnChildren() const noexcept override { return true; }
	/** @brief An empty host takes no part in rendering. */
	bool visible() const noexcept override { return contentWidget != nullptr; }
	///@}

	/** @brief Emitted when a press landed outside the content, after it was closed. */
	Elv::Util::Signal<> dismissed;

protected:
	/** @brief No animation; a popup repaints on input only. */
	void timedUpdate(float deltaSeconds) override { (void)deltaSeconds; }

private:
	/** @brief The shown widget, or null. */
	std::shared_ptr<Widget> contentWidget;
	/** @brief The usable area, as `[topLeft, bottomRight]`. */
	glm::fvec2 boundPair[2] = { glm::fvec2(0.0f), glm::fvec2(0.0f) };
};

} // namespace Gui
} // namespace Lotte

#endif // LTEPOPUPHOST_HPP
