#ifndef LTEFOCUSROUTER_HPP
#define LTEFOCUSROUTER_HPP
/**
 * @file LteFocusRouter.hpp
 * @brief Who has the keyboard, and what Tab does about it.
 *
 * @section lte_focus_why Why this is not a widget
 *
 * Focus is a property of the *form*, not of a control: two controls must never both believe they are
 * focused, and the order they are visited in is a property of the whole tree. Putting it in a widget
 * would mean every container re-implementing the walk, and putting it in the scene would mean the
 * rules (what is skippable, what happens at the end, which key activates) living in whatever
 * happened to be rendering. So it is its own object with one job: hold the current widget, walk the
 * chain, and answer the keys that move or use it.
 *
 * @section lte_focus_chain The chain
 *
 * The chain is rebuilt on demand from the roots, depth-first, children after their parent and in
 * (tab index, yielded order) within one container - the tie-break is what lets a caller drop a
 * widget into a page without renumbering the rest. A widget is in the chain when
 *
 * - @ref Lotte::Gui::Widget::selectable() says its *class* can take focus,
 * - it is enabled and visible, and so is every container above it, and
 * - @ref Lotte::Gui::Widget::tabStop() is still true - a widget can stay selectable and be stepped
 *   over, which is how a control that only wants programmatic focus is expressed.
 *
 * The walk is a pure function of the roots, so it cannot drift out of sync with the widgets and
 * needs no registration, no removal, and no dangling pointers when a scene rebuilds its page.
 *
 * @section lte_focus_keys The keys that are not the widget's
 *
 * @ref Lotte::Gui::FocusRouter::keyPress() takes Tab and Shift+Tab for itself before the focused
 * widget sees anything, because Tab is a *dialog* key: a widget that swallowed it would trap the
 * keyboard. Everything else is offered to the focused widget first, and only then to
 * @ref Lotte::Gui::Widget::activate() for Enter and Space - which is why a text field can type a
 * space while a button activates on one.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Lotte/Gui/Core/LteKeyEvent.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <functional>
#include <optional>
#include <utility>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief Spatial direction used by gamepad/D-pad focus navigation. */
enum class FocusDirection : std::uint8_t {
	Left,  /**< Towards smaller X. */
	Right, /**< Towards larger X. */
	Up,    /**< Towards smaller Y (UI top-left origin). */
	Down   /**< Towards larger Y (UI top-left origin). */
};

/** @brief High-level gamepad navigation action routed by @ref FocusRouter. */
enum class GamepadNavAction : std::uint8_t {
	Up,       /**< Move focus up. */
	Down,     /**< Move focus down. */
	Left,     /**< Move focus left. */
	Right,    /**< Move focus right. */
	Confirm,  /**< Activate the focused widget (or focus the first widget when none is focused). */
	Cancel,   /**< Offer Escape to the focused widget, then emit @ref FocusRouter::cancelRequested. */
	NextPage, /**< Move forward along the tab chain. */
	PrevPage  /**< Move backward along the tab chain. */
};

/**
 * @brief Converts a 2D analog stick vector into a cardinal @ref FocusDirection.
 *
 * Uses UI/screen coordinates where negative Y is `Up` and positive Y is `Down`.
 * @param stick Analog stick input vector in `[-1, 1]`.
 * @param deadzone Radial deadzone threshold; vectors shorter than this return `std::nullopt`.
 * @return Dominant cardinal direction outside the deadzone, or `std::nullopt`.
 */
MH_LOTTE_API std::optional<FocusDirection> directionFromAxis(
	glm::fvec2 stick, float deadzone = 0.5f) noexcept;

/**
 * @brief Turns the focus ring on or off for the whole process.
 * @param enabled New state.
 *
 * A focus ring is a *debugging* aid, not part of a game's art direction: it is drawn on top of
 * whatever a widget painted, in a colour the theme knows nothing about, and a skinned UI that shows
 * one everywhere looks like a tool rather than a game. It is therefore **off by default**, and a
 * build that wants it - a headless capture, a widget inspector, a test - says so once.
 *
 * Global rather than per-router because the answer is a property of the run, not of a scene: two
 * scenes in one process cannot reasonably disagree about whether the keyboard indicator is wanted.
 */
MH_LOTTE_API void setFocusRingEnabled(bool enabled) noexcept;
/** @brief Whether @ref drawFocusRing is drawn for the focused widget; off unless asked. */
MH_LOTTE_API bool focusRingEnabled() noexcept;

/**
 * @brief The focus chain of one scene: one focused widget, Tab order, and the activation keys.
 *
 * The router does not own the widgets. It holds the roots it was given, so the scene that owns them
 * decides when the chain is rebuilt - once, or after every page change.
 */
class MH_LOTTE_API FocusRouter {
public:
	/** @brief The widgets the walk starts from, in the order the scene added them. */
	using Roots = std::vector<Widget*>;

	/** @brief Replaces the roots; the chain is rebuilt on the next query. */
	void setRoots(Roots roots);
	/** @brief The roots in force. */
	const Roots& roots() const noexcept { return roots_; }
	/**
	 * @brief Restricts navigation to @p root and its descendants (e.g. a modal screen).
	 * @param root Scope subtree root, or null to restore navigation across all @ref roots().
	 */
	void setScopeRoot(Widget* root);
	/** @brief The active scope root, or null when unscoped. */
	Widget* scopeRoot() const noexcept { return scopeRoot_; }
	/** @brief Focuses the first selectable widget in the current chain. */
	bool focusFirst();

	///@name The current widget
	///@{
	/** @brief The focused widget, or null. */
	Widget* focused() const noexcept { return current; }
	/** @brief True when @p widget is the focused one. */
	bool hasFocus(const Widget* widget) const noexcept { return widget != nullptr && widget == current; }
	/**
	 * @brief Focuses @p widget.
	 * @return True when it is focused afterwards.
	 *
	 * False when the widget cannot take focus (not selectable, disabled, hidden, or not part of the
	 * chain at all), in which case the current focus is left alone: a caller that focuses a widget
	 * that has since been hidden must not also lose the keyboard.
	 */
	bool setFocus(Widget* widget);
	/** @brief Takes the focus away from everything on the chain. */
	void clearFocus();
	///@}

	///@name The focus guard
	///@{
	/**
	 * @brief Installs the veto a form's validation rules use before focus leaves a field.
	 * @param guard Called with the widget losing the focus and the one about to receive it;
	 *        return false to refuse the change. An empty function allows every change.
	 *
	 * One guard per router, because focus has one owner and one policy: a form validator installs
	 * itself here so `PreventFocusChange` can hold the keyboard on a field whose value fails its
	 * rule. `clearFocus()` and the prune `setRoots()` does are never guarded - a widget leaving
	 * the tree must never be able to trap the focus.
	 */
	void setFocusGuard(std::function<bool(Widget*, Widget*)> guard)
	{
		focusGuard_ = std::move(guard);
	}
	/** @brief The installed guard, empty when every change is allowed. */
	const std::function<bool(Widget*, Widget*)>& focusGuard() const noexcept
	{
		return focusGuard_;
	}
	///@}

	///@name Moving through the chain
	///@{
	/**
	 * @brief Moves to the next (or previous) widget.
	 * @param forward True for Tab, false for Shift+Tab.
	 * @param wrap True to continue from the other end; false to stop at the last widget.
	 * @return True when the focus moved.
	 *
	 * With nothing focused it lands on the first widget of the chain (or the last, backwards), which
	 * is what a form does when it first takes the keyboard.
	 */
	bool focusNext(bool forward = true, bool wrap = true);
	/**
	 * @brief Moves focus spatially to the nearest reachable widget in @p direction.
	 *
	 * Candidates on the target side are scored by primary distance along @p direction
	 * plus weighted perpendicular offset (overlapping orthogonal bands are strongly
	 * preferred). With @p wrap enabled and no forward candidate, wraps to the opposite
	 * edge of the same band.
	 * @param direction Cardinal direction in UI pixel space.
	 * @param wrap True to wrap around when reaching the edge in @p direction.
	 * @return True when focus moved or a focus guard vetoed the move.
	 */
	bool focusDirection(FocusDirection direction, bool wrap = false);
	/**
	 * @brief Routes a high-level gamepad navigation action through this router.
	 * @param action Directional, confirm, cancel or page action.
	 * @param wrap True to wrap directional navigation at edges.
	 * @return True when the action was consumed.
	 */
	bool gamepadAction(GamepadNavAction action, bool wrap = false);
	/** @brief The selectable widgets in tab order; rebuilt from the roots on every call. */
	Roots chain() const;
	///@}

	/**
	 * @brief Answers a key: Tab moves, everything else is the focused widget's, then activation.
	 * @param event Key press.
	 * @return True when the key was used.
	 */
	bool keyPress(const KeyEvent& event);

	///@name Focus ring
	///@{
	/**
	 * @brief Draws the ring around the focused widget, if it wants one and the ring is enabled.
	 *
	 * Both gates matter: @ref setFocusRingEnabled is the run-wide switch, and
	 * @ref Lotte::Gui::Widget::wantsFocusRing lets a widget opt out (a field with a caret shows its
	 * focus in a way a ring would only duplicate).
	 */
	void renderFocusRing(GuiRenderer& renderer) const;
	/** @brief Ring colour; the fallback look, like every widget's style struct. */
	glm::fvec4 ringColour { 0.98f, 0.94f, 0.78f, 0.92f };
	/** @brief Distance from the widget's edge to the ring, in pixels. */
	float ringInset = 3.0f;
	/** @brief Length of one dash and of the gap after it, in pixels. */
	float ringDash = 3.0f;
	///@}

	/** @brief Emitted with the previous and the new widget, either of which may be null. */
	Elv::Util::Signal<Widget*, Widget*> focusChanged;
	/** @brief Emitted when @ref gamepadAction receives `Cancel` and the focused widget does not consume Escape. */
	Elv::Util::Signal<> cancelRequested;

private:
	/** @brief What a focus request did. */
	enum class FocusOutcome {
		Changed,   /**< The focus moved. */
		Unchanged, /**< The widget already had the focus. */
		Denied     /**< Not in the chain, or the guard refused the change. */
	};
	/** @brief Runs the chain check and the guard, then moves the focus. */
	FocusOutcome requestFocus(Widget* widget);
	/** @brief Whether @p widget may hold the focus right now. */
	static bool selectable(const Widget& widget);
	/** @brief Depth-first collection of @p widget and its children, in tab order. */
	static void collect(const Widget& widget, Roots& out);

	/** @brief Place the walk starts from. */
	Roots roots_;
	/** @brief Optional subtree root limiting navigation to a modal or screen. */
	Widget* scopeRoot_ = nullptr;
	/** @brief The focused widget, or null. */
	Widget* current = nullptr;
	/** @brief Veto checked before a focus change; empty allows every change. */
	std::function<bool(Widget*, Widget*)> focusGuard_;
};

} // namespace Gui
} // namespace Lotte

#endif // LTEFOCUSROUTER_HPP
