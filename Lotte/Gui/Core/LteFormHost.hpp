#ifndef LTEFORMHOST_HPP
#define LTEFORMHOST_HPP
/**
 * @file LteFormHost.hpp
 * @brief The scene's form host: a modal stack, nested modal loops and the message filter chain.
 *
 * Modality is a property of the *form*, not of a widget (the same reasoning `FocusRouter` follows
 * for focus). A dialog shown over a page is modal until it closes: while it is open, keys are not
 * routed to a focused widget outside its subtree, and a nested loop (`runModal`) keeps the host
 * pumping while the caller waits for the result - which is what lets a file-picker-style dialog or
 * an async confirmation return a value from the call site. Several modals may be stacked: an
 * inner dialog opened from the outer one's pump runs its own loop and unwinds independently.
 *
 * @section lte_form_host_message_filters Message filters
 *
 * The host also owns a `MessageFilterChain`. `routeKey()` offers a key to the filters before
 * the router sees it, so a shortcut manager can consume it; a host that receives other event kinds
 * calls `preFilter()` itself before dispatching them.
 *
 * @section lte_form_host_loop The modal loop
 *
 * `runModal(dialog, pump)` pushes the dialog, opens it, and loops while it is open: each iteration
 * calls the host's `pump()` (drain the window, forward input; returning false aborts the loop) and
 * drains the `UiDispatcher`, so a task posted from another thread can close the dialog. A
 * dialog with no pump and no dispatcher runs one iteration and returns. The modal stack is
 * restored on every exit path, and the return value is `Dialog::lastResult()`.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Core/LteFocusRouter.hpp>
#include <Lotte/Gui/Core/LteMessageFilter.hpp>
#include <Lotte/Gui/Core/LteUiDispatcher.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <cstddef>
#include <functional>
#include <vector>

namespace Lotte {
namespace Gui {

class Dialog;

/**
 * @brief The modal / filter host one scene owns.
 */
class MH_LOTTE_API FormHost {
public:
	/**
	 * @brief Creates a host over an optional dispatcher.
	 * @param dispatcher Queue drained in every modal-loop iteration; borrowed, not owned.
	 */
	explicit FormHost(UiDispatcher* dispatcher = nullptr);

	///@name Dispatcher and filters
	///@{
	/** @brief Replaces the dispatcher; null means the modal loop has none to drain. */
	void setDispatcher(UiDispatcher* dispatcher) noexcept { dispatcher_ = dispatcher; }
	/** @brief The dispatcher in force, or null. */
	UiDispatcher* dispatcher() const noexcept { return dispatcher_; }
	/** @brief The message filter chain, for registering and removing filters. */
	MessageFilterChain& messageFilters() noexcept { return filters; }
	/** @brief The message filter chain, read-only. */
	const MessageFilterChain& messageFilters() const noexcept { return filters; }
	/**
	 * @brief Runs the filter chain over @p message.
	 * @return True when a filter consumed it; the host must then not deliver it further.
	 */
	bool preFilter(const HostMessage& message) const { return filters.filter(message); }
	///@}

	///@name The modal stack
	///@{
	/**
	 * @brief Pushes @p dialog as the current modal.
	 * @return False when @p dialog is already on the stack; the stack is unchanged.
	 */
	bool pushModal(Widget& dialog);
	/** @brief Removes @p dialog from the stack wherever it sits; false when it was not on it. */
	bool popModal(Widget& dialog);
	/** @brief Forgets the whole modal stack (a page teardown; the widgets are not touched). */
	void clearModals() noexcept;
	/** @brief The top of the modal stack, or null. */
	Widget* topModal() const noexcept;
	/** @brief True when any modal is active. */
	bool hasModal() const noexcept { return !modals.empty(); }
	/** @brief Number of stacked modals. */
	std::size_t modalDepth() const noexcept { return modals.size(); }
	/** @brief True when @p widget is on the modal stack. */
	bool isModal(const Widget& widget) const noexcept;
	/**
	 * @brief True when @p widget is the top modal or one of its descendants.
	 *
	 * Walks `Widget::parent()` from @p widget upwards; false when no modal is active.
	 */
	bool modalOwns(const Widget& widget) const noexcept;
	///@}

	///@name Routing and the nested loop
	///@{
	/**
	 * @brief Routes a key press: filters first, then the router when a modal allows it.
	 * @return True when the key was consumed (by a filter or by the router).
	 *
	 * With a modal active, the key reaches the router only when the focused widget is the top
	 * modal or inside its subtree; otherwise nothing happens and false is returned.
	 */
	bool routeKey(const KeyEvent& event, FocusRouter& router);
	/**
	 * @brief Opens @p dialog and runs the modal loop until it closes.
	 * @param dialog Dialog to run; it is pushed on the modal stack and popped on exit.
	 * @param pump Optional host pump called each iteration; return false to abort (the dialog is
	 *        closed and the loop ends). May be empty for a loop driven purely by the dispatcher.
	 * @return `dialog.lastResult()`.
	 */
	int runModal(Dialog& dialog, const std::function<bool()>& pump = {});
	///@}

private:
	/** @brief Queue drained each modal-loop iteration, or null. */
	UiDispatcher* dispatcher_ = nullptr;
	/** @brief Installed message filters. */
	MessageFilterChain filters;
	/** @brief The modal stack, bottom first. */
	std::vector<Widget*> modals;
};

} // namespace Gui
} // namespace Lotte

#endif // LTEFORMHOST_HPP
