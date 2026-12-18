#ifndef LTEDIALOG_HPP
#define LTEDIALOG_HPP
/**
 * @file LteDialog.hpp
 * @brief A modal-looking box: a title, a message and a row of result buttons.
 *
 * A dialog is a `GroupBox` frame (reused for its panel and its title, but *composed* rather than
 * inherited - a dialog is not a container you add children to) with a message `Label` and a row of
 * `Button`s. Each button carries an integer result; clicking one publishes `finished(this, result)`
 * and, by default, closes the dialog. Nothing here is modal: the scene decides what "open" means,
 * and `open()`/`close()` only flip the hidden flag.
 *
 * @section lte_dialog_results Results
 *
 * `Accepted` and `Rejected` are the two conventional values, and `defaultResult()` marks which one
 * a confirmed dialog would pick. The keyboard cannot pick anything yet - the dialog has no focus
 * and `Scene::handleKeyEvent` routes keys to text inputs only - so a `defaultResult` is currently a
 * declaration, not a binding. An Escape/Enter binding belongs to the focus router, not here.
 *
 * @section lte_dialog_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the frame and the title | `GroupBox` (drawn, not owned in the tree) | a dialog frame |
 * | the message | `Label` and its `TextPainter` seam | a text path |
 * | the buttons | `Button` + its `clicked` signal | a result list |
 * | visibility | `Widget::setHidden` | a window manager |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Controls/LteButton.hpp>
#include <Lotte/Gui/Controls/LteGroupBox.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Lotte/Gui/Controls/LteLabel.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief The geometry a dialog falls back to. */
struct DialogStyle {
	/** @brief Inner padding around the message and the buttons, in pixels. */
	float padding = 12.0f;
	/** @brief Height of the button row, in pixels. */
	float buttonHeight = 26.0f;
	/** @brief Preferred width of one button, in pixels. */
	float buttonWidth = 96.0f;
	/** @brief Gap between two buttons, in pixels. */
	float buttonGap = 8.0f;
};

/** @brief A titled box with a message and a row of result buttons. */
class MH_LOTTE_API Dialog : public Widget {
public:
	/** @brief The result a confirm button conventionally reports. */
	static constexpr int Accepted = 1;
	/** @brief The result a cancel button conventionally reports. */
	static constexpr int Rejected = 0;

	/** @brief Creates a closed dialog with an empty title and message. */
	Dialog();
	/**
	 * @brief Creates a closed dialog with a title and a message.
	 * @param title Frame title (UTF-8).
	 * @param messageText Message text (UTF-8).
	 */
	Dialog(std::string title, std::string messageText);

	/// @name Text
	///@{
	/** @brief The frame title. */
	const std::string& title() const noexcept { return frameBox.title(); }
	/** @brief Replaces the frame title. */
	void setTitle(std::string value);
	/** @brief The message text. */
	const std::string& message() const noexcept { return messageLabel_.text(); }
	/** @brief Replaces the message text. */
	void setMessage(std::string value);
	/** @brief The message label, for its colour, alignment and painter. */
	Label& messageLabel() noexcept { return messageLabel_; }
	/** @brief The message label. */
	const Label& messageLabel() const noexcept { return messageLabel_; }
	/** @brief Installs the painter both the title and the message use. */
	void setTextPainter(TextPainter painter);
	///@}

	/// @name Buttons
	///@{
	/**
	 * @brief Appends a button.
	 * @param caption Button caption (UTF-8).
	 * @param buttonResult Result reported when it is clicked.
	 * @return Index of the new button.
	 */
	int addButton(std::string caption, int buttonResult);
	/** @brief Removes every button. */
	void clearButtons();
	/** @brief Number of buttons. */
	std::size_t buttonCount() const noexcept { return buttons.size(); }
	/** @brief One button, or null. */
	Button* button(int index) noexcept;
	///@}

	/// @name Results
	///@{
	/** @brief The result of the last clicked button, or `Rejected` before one is clicked. */
	int lastResult() const noexcept { return result; }
	/** @brief Marks which result a confirmation would report; see the class notes. */
	void setDefaultResult(int value) noexcept { defaultResult_ = value; }
	/** @brief The result a confirmation would report. */
	int defaultResult() const noexcept { return defaultResult_; }
	/** @brief When true (the default) a clicked button closes the dialog. */
	void setClosesOnResult(bool value) noexcept { closesOnResult = value; }
	/** @brief Whether a clicked button closes the dialog. */
	bool closesOnResultNow() const noexcept { return closesOnResult; }
	///@}

	/// @name Visibility
	///@{
	/** @brief Shows the dialog and lays it out. */
	void open();
	/** @brief Hides the dialog. */
	void close();
	/** @brief True while the dialog is shown. */
	bool isOpen() const noexcept { return !hidden(); }
	///@}

	/// @name Appearance
	///@{
	/** @brief The fallback geometry. */
	const DialogStyle& dialogStyle() const noexcept { return style; }
	/** @brief Replaces the fallback geometry and relayouts. */
	void setDialogStyle(const DialogStyle& value);
	/** @brief Draws the buttons through a theme. */
	void setTheme(const Theme* theme);
	/** @brief The frame, for its style, its skins and its title colour. */
	GroupBox& frame() noexcept { return frameBox; }
	///@}

	/// @name Accessibility and focus scope
	///@{
	/** @brief Dialog role. */
	AccessibleRole accessibleRole() const noexcept override;
	/** @brief Dialog role, title as name, message as description, Modal while open. */
	AccessibleInfo accessibleInfo() const override;
	/**
	 * @brief Installs the router that owns focus, for the open/close scope.
	 * @param router Router to move focus through; null detaches.
	 *
	 * With a router installed, @ref open remembers who had focus and moves it to the first button,
	 * and @ref close restores the remembered widget. Without one the dialog still opens and
	 * closes, it just does not move focus.
	 */
	void setFocusRouter(FocusRouter* router) noexcept { focusRouter_ = router; }
	/** @brief The router the focus scope uses, or null. */
	FocusRouter* focusRouter() const noexcept { return focusRouter_; }
	///@}

	/// @name Widget
	///@{
	/** @brief Routes a click to the buttons. */
	bool onClick(const glm::fvec2& offset, std::uint8_t buttonIndex, std::uint8_t state,
				 std::uint8_t clicks) override;
	/** @brief Forwards motion to the buttons. */
	void onPointerMove(const glm::fvec2& offset) override;
	/** @brief Draws the frame and the message and lays the buttons out. */
	void render(GuiRenderer& renderer) override;
	/** @brief Yields the buttons. */
	void iterateOverChildren(const ChildIterator& iterator) override;
	/** @brief Yields the buttons. */
	void iterateOverChildren(const ConstChildIterator& iterator) const override;
	///@}

	/** @brief Emitted with the clicked button's result. */
	Elv::Util::Signal<Dialog*, int> finished;

protected:
	/** @brief No animation. */
	void timedUpdate(float deltaSeconds) override;

private:
	/** @brief One result button. */
	struct Entry {
		/** @brief The button; heap-owned so its address outlives a vector move. */
		std::unique_ptr<Button> button;
		/** @brief The value it reports. */
		int result = Rejected;
	};

	/** @brief Positions the message and the buttons from the dialog's own rectangle. */
	void layout();
	/** @brief Called by every button's `clicked` slot. */
	void buttonClicked(std::size_t index);

	/** @brief The frame, drawn over the dialog rectangle; it is not in the render tree. */
	GroupBox frameBox;
	/** @brief The message. */
	Label messageLabel_;
	/** @brief The result buttons in row order. */
	std::vector<Entry> buttons;
	/** @brief The last reported result. */
	int result = Rejected;
	/** @brief The result a confirmation would report. */
	int defaultResult_ = Accepted;
	/** @brief Whether a click closes the dialog. */
	bool closesOnResult = true;
	/** @brief Fallback geometry. */
	DialogStyle style;
	/** @brief Router that owns focus, or null. */
	FocusRouter* focusRouter_ = nullptr;
	/** @brief Who had focus when @ref open ran; restored by @ref close. */
	Widget* previousFocus = nullptr;
	/** @brief Theme applied to the button row, or null. */
	const Theme* themedTheme = nullptr;
};

} // namespace Gui
} // namespace Lotte

#endif // LTEDIALOG_HPP
