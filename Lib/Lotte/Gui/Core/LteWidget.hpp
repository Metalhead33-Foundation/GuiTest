#ifndef LTEWIDGET_HPP
#define LTEWIDGET_HPP
/**
 * @file LteWidget.hpp
 * @brief Abstract widget base: state flags, geometry, visibility and signals.
 *
 * The class has four responsibilities - a bitmask of interaction states, a
 * rectangle, a hidden flag and two change notifications - and its implementation
 * fixes three problems the earlier one had:
 *
 * - `sigslot::signal` was used for the notifications. Lotte already has
 *   @ref Elv::Util::Signal, so the dependency is gone and listeners can use
 *   @ref Elv::Util::ScopedConnection for lifetime safety.
 * - The legacy signal passed raw pointers to `topLeft`/`bottomRight` in an
 *   inconsistent order, and passed `this` where `sigslot` expected a shared
 *   pointer. The new signals deliver the widget pointer plus both rectangle
 *   corners **by value**, in `(topLeft, bottomRight)` order.
 * - `hidden`, `topLeft` and `bottomRight` were uninitialized. They now default to
 *   false and zero.
 *
 * The state is a bitmask, not an enum: `Enabled | Clicked | InMouseFocus` is a
 * valid combination and is what `TexturedWidget` uses to index its per-state
 * texture coordinates. `WidgetStateCount` is the number of possible
 * combinations (32), the replacement for the legacy `FULL_STATE` enumerator.
 *
 * Input is intentionally backend-neutral. The `onClick()` signature keeps the
 * legacy `(offset, button, state, clicks)` shape, but Lotte does not include SDL;
 * a future input router will fill those bytes from the active backend and call
 * `Widget::contains()` first. Hit testing and event routing are not in this
 * class.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Access/LteAccessible.hpp>
#include <Lotte/Gui/Core/LteDataObject.hpp>
#include <Lotte/Gui/Core/LteGuiRenderable.hpp>
#include <Lotte/Gui/Core/LteGuiTransform.hpp>
#include <Lotte/Gui/Core/LteKeyEvent.hpp>
#include <Lotte/Gui/Core/LteLayout.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <glm/glm.hpp>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief One interaction-state bit. */
enum class WidgetStateFlag : std::uint32_t {
	Enabled = 1u << 0,      /**< The widget accepts input and is drawn normally. */
	Clicked = 1u << 1,      /**< The primary button is held / the widget is toggled. */
	InMouseFocus = 1u << 2, /**< The pointer is over the widget. */
	/**
	 * @brief The widget has unfolded something of its own.
	 *
	 * A combo box sets it while its list is down, which is the only way a theme can learn that the
	 * header should point its marker up: the alternative - asking a widget-specific "is it open" - is
	 * exactly what a state bit exists to avoid. Nothing else sets it yet; a tree row, an accordion and
	 * a menu would all mean the same thing by it.
	 */
	Expanded = 1u << 3,
	/**
	 * @brief The widget has the keyboard focus.
	 *
	 * Set by @ref Lotte::Gui::FocusRouter and by nothing else, so "who is focused" has one owner. A
	 * theme may style it like any other state; the focus *ring* is drawn by the router, because it is
	 * the one visual that has to survive a widget that does not know it can be focused.
	 */
	Focused = 1u << 4
};

/** @brief Bitmask of @ref WidgetStateFlag values. */
using WidgetState = std::uint32_t;

/** @brief Bits that are meaningful inside a @ref WidgetState. */
inline constexpr WidgetState WidgetStateMask = 0x1fu;
/** @brief Number of possible state combinations, including the empty state. */
inline constexpr std::size_t WidgetStateCount = std::size_t(WidgetStateMask) + 1u;

/** @brief Which edges of a bounds assignment a setter should touch. */
enum class BoundsSpecified : std::uint8_t {
	NoBounds = 0,                 /**< Keep every edge. */
	X = 1u << 0,              /**< Replace the left edge. */
	Y = 1u << 1,              /**< Replace the top edge. */
	Width = 1u << 2,          /**< Replace the width, keeping the left edge. */
	Height = 1u << 3,         /**< Replace the height, keeping the top edge. */
	All = 0x0f               /**< Replace the whole rectangle. */
};

/** @brief Combines two bounds flags. */
constexpr BoundsSpecified operator|(BoundsSpecified left, BoundsSpecified right) noexcept
{
	return static_cast<BoundsSpecified>(static_cast<std::uint8_t>(left)
		| static_cast<std::uint8_t>(right));
}

/** @brief Tests whether one bounds edge is selected. */
constexpr bool hasBoundsFlag(BoundsSpecified flags, BoundsSpecified flag) noexcept
{
	return (static_cast<std::uint8_t>(flags) & static_cast<std::uint8_t>(flag)) != 0;
}

/** @brief The small mark a tooltip can show beside its title. */
enum class ToolTipIcon : std::uint8_t {
	NoIcon,  /**< No icon column. */
	Info,    /**< A blue "i". */
	Warning, /**< A yellow "!". */
	Error    /**< A red "!". */
};

/** @brief The pointer shape a widget asks the host to show while it is under the mouse. */
enum class PointerCursor : std::uint8_t {
	Arrow,            /**< The normal arrow. */
	Text,             /**< An I-beam over editable text. */
	Hand,             /**< A link/action hand. */
	ResizeHorizontal, /**< A horizontal splitter or left/right window edge. */
	ResizeVertical,   /**< A vertical splitter or top/bottom window edge. */
	ResizeNwSe,       /**< A top-left or bottom-right diagonal resize corner. */
	ResizeNeSw,       /**< A top-right or bottom-left diagonal resize corner. */
	ResizeAll,        /**< A move/drag cursor. */
	NotAllowed        /**< The action is unavailable. */
};

/**
 * @brief Abstract base of every interactive GUI element.
 *
 * A concrete widget has to implement `onClick()`, `timedUpdate()`, `render()` and
 * the two child-iteration methods. Containers override the child iterators;
 * leaves implement them as no-ops.
 */
class MH_LOTTE_API Widget : public Renderable {
public:
	/** @brief State-change notification: widget, old state, new state. */
	using StateSignal = Elv::Util::Signal<Widget*, WidgetState, WidgetState>;
	/** @brief Geometry notification: widget, top-left, bottom-right. */
	using PositionSignal = Elv::Util::Signal<Widget*, glm::fvec2, glm::fvec2>;

	/** @brief Creates an enabled-neutral widget at `(0, 0)` with zero size. */
	Widget();

	/** @brief Current state bitmask. */
	WidgetState state() const noexcept { return state_; }
	/** @brief True when every bit in @p flag is set. */
	bool getFlag(WidgetStateFlag flag) const noexcept;
	/**
	 * @brief Sets or clears one state bit.
	 * @param enabled New value of the bit.
	 * @param flag Bit to change.
	 *
	 * Emits @ref stateChanged only when the resulting bitmask differs.
	 */
	void setFlag(bool enabled, WidgetStateFlag flag);
	/** @brief Convenience overload: `widget.getFlag<WidgetStateFlag::Enabled>()`. */
	template <WidgetStateFlag flag>
	bool getFlag() const noexcept
	{
		return getFlag(flag);
	}
	/** @brief Convenience overload: `widget.setFlag<WidgetStateFlag::Enabled>(true)`. */
	template <WidgetStateFlag flag>
	void setFlag(bool enabled)
	{
		setFlag(enabled, flag);
	}

	/** @brief Index in `[0, WidgetStateCount)` used by per-state assets. */
	std::size_t stateIndex() const noexcept { return std::size_t(state_ & WidgetStateMask); }

	/** @brief Top-left corner in pixels. */
	const glm::fvec2& topLeft() const noexcept { return topLeft_; }
	/** @brief Bottom-right corner in pixels. */
	const glm::fvec2& bottomRight() const noexcept { return bottomRight_; }
	/** @brief `bottomRight - topLeft`, not forced positive. */
	glm::fvec2 size() const noexcept { return bottomRight_ - topLeft_; }

	/**
	 * @brief Lays out this widget's direct children with their layout properties.
	 *
	 * The base applies `dock()`/`dockSize()` edges, then `Fill`, then `anchors()` margins; it is
	 * what makes an arbitrary container understand the per-widget properties without a
	 * `LayoutPanel`. A specialised container overrides it (a splitter positions two panes, a scroll
	 * area offsets its content). A scene calls `layoutTree(root)` to run the pass recursively.
	 */
	virtual void layout();

	/** @brief Suspends this widget's own layout calls; balanced by @ref resumeLayout. */
	void suspendLayout() noexcept { ++layoutSuspensions; }
	/**
	 * @brief Ends one suspension and lays out when the count reaches zero.
	 * @param layoutNow When true, a final resume triggers @ref layout.
	 */
	void resumeLayout(bool layoutNow = true)
	{
		if (layoutSuspensions > 0) {
			--layoutSuspensions;
		}
		if (layoutSuspensions == 0 && layoutNow) {
			layout();
		}
	}
	/** @brief True while at least one @ref suspendLayout is outstanding. */
	bool layoutSuspended() const noexcept { return layoutSuspensions > 0; }

	/**
	 * @brief The container that added this widget, or null.
	 *
	 * A widget has at most one parent. A container sets it when the widget is added and clears it
	 * when the widget leaves; it is what lets a layout read its children without a scene-wide
	 * search, and what makes "whose edge am I anchored to" answerable from the child.
	 */
	Widget* parent() const noexcept { return parent_; }
	/** @brief Sets the owner; containers call this on add/remove and it captures anchor margins. */
	void setParent(Widget* parent) noexcept;

	/// @name Layout properties
	///@{
	/** @brief The edge a generic `LayoutPanel` should dock this widget to. */
	DockStyle dock() const noexcept { return dockStyle; }
	/** @brief Sets the edge; @ref Lotte::Gui::LayoutPanel reads it on its next layout. */
	void setDock(DockStyle value) noexcept { dockStyle = value; }
	/** @brief Thickness of a docked strip; zero uses the widget's current axis size. */
	float dockSize() const noexcept { return dockThickness; }
	/** @brief Sets the dock thickness; negative values clamp to zero. */
	void setDockSize(float value) noexcept { dockThickness = value > 0.0f ? value : 0.0f; }
	/** @brief The edges a generic `LayoutPanel` should preserve. */
	AnchorStyles anchors() const noexcept { return anchorStyles; }
	/** @brief Sets the anchor mask; a dock takes precedence when both are set. */
	void setAnchors(AnchorStyles value) noexcept;
	/** @brief Recaptures the four margins from the parent's current rectangle. */
	void captureAnchorMargins();
	///@}

	/**
	 * @brief Replaces the top-left corner and emits @ref positionChanged.
	 * @param newTopLeft New top-left corner in pixels.
	 */
	void setTopLeft(const glm::fvec2& newTopLeft);
	/**
	 * @brief Replaces the bottom-right corner and emits @ref positionChanged.
	 * @param newBottomRight New bottom-right corner in pixels.
	 */
	void setBottomRight(const glm::fvec2& newBottomRight);
	/**
	 * @brief Replaces both corners and emits @ref positionChanged once.
	 * @param newTopLeft New top-left corner in pixels.
	 * @param newBottomRight New bottom-right corner in pixels.
	 */
	void setPosition(const glm::fvec2& newTopLeft, const glm::fvec2& newBottomRight);
	/**
	 * @brief Replaces only the selected edges of the rectangle.
	 * @param position Requested top-left corner; its axes are read only for `X`/`Y`.
	 * @param extent Requested size; its axes are read only for `Width`/`Height`.
	 * @param specified Edges to replace; unselected edges keep their current value.
	 */
	void setBounds(const glm::fvec2& position, const glm::fvec2& extent,
				   BoundsSpecified specified);

	/// @name Auto size
	///@{
	/**
	 * @brief The size this widget wants for its content.
	 *
	 * The default is the current size when the widget has no children, and the union of its
	 * children's extents otherwise. A leaf with a measurable caption overrides it (Label and
	 * Button do), and a composite with a layout contract overrides it with that contract's answer.
	 */
	virtual glm::fvec2 preferredSize() const;
	/** @brief True when the widget follows @ref preferredSize. */
	virtual bool autoSize() const noexcept { return autoSizeEnabled; }
	/** @brief Enables auto sizing and, when enabled, applies @ref adjustSize immediately. */
	virtual void setAutoSize(bool value);
	/** @brief Resizes to @ref preferredSize while keeping the top-left corner. */
	virtual void adjustSize();
	///@}

	/**
	 * @brief True when @p point lies inside the rectangle.
	 *
	 * The rectangle is normalized component-wise, so a caller may set the corners
	 * in either order. The edges are inclusive.
	 */
	bool contains(const glm::fvec2& point) const noexcept;

	/** @brief True when @ref render() should not draw the widget. */
	bool hidden() const noexcept { return hidden_; }
	/** @brief Enables or disables drawing. */
	void setHidden(bool newHidden) noexcept { hidden_ = newHidden; }
	/** @brief A hidden widget takes its whole subtree out of the render list. */
	bool visible() const noexcept override { return !hidden_; }

	///@name Focus and tab order
	///@{
	/**
	 * @brief Whether the focus chain may stop here at all.
	 *
	 * The class-level answer, and the only thing a focus router needs to know about a type: a label
	 * and a progress bar say no, a button and a field say yes. Being *able* to take focus is not the
	 * same as being *in* the chain - see @ref tabStop - and the base says no so that a new widget has
	 * to opt in, the way a new control does when it is not given the selectable style.
	 */
	virtual bool selectable() const noexcept { return false; }
	/**
	 * @brief The widget that should receive focus for a press at @p point (widget-local).
	 *
	 * A leaf returns itself when it is selectable. A composite overrides this to find the deepest
	 * focusable child under the pointer, which is what lets a `TextInput` inside a script-composed
	 * widget take a mouse click without the scene knowing the composition.
	 */
	virtual Widget* focusTargetAt(const glm::fvec2& point)
	{
		(void)point;
		return selectable() ? this : nullptr;
	}
	/** @brief Whether Tab stops here. A non-stop widget stays selectable, it is just stepped over. */
	bool tabStop() const noexcept { return tabStop_; }
	/** @brief Sets whether Tab stops here. */
	void setTabStop(bool value) noexcept { tabStop_ = value; }
	/**
	 * @brief Order key among the children of one container.
	 *
	 * Ties fall back to the order the container yielded the children in, so two widgets may share an
	 * index and still have a defined order - which is what makes "just add it" the common case.
	 */
	int tabIndex() const noexcept { return tabIndex_; }
	/** @brief Sets the order key; see @ref tabIndex. */
	void setTabIndex(int value) noexcept { tabIndex_ = value; }
	/** @brief True while this widget has the keyboard focus. */
	virtual bool hasFocus() const noexcept { return getFlag(WidgetStateFlag::Focused); }
	/**
	 * @brief Sets the short hint a tooltip shows while the pointer rests on this widget.
	 * @param text Hint text; an empty string removes it.
	 *
	 * The text lives on the widget because that is where the author of the control knows what it
	 * means; the timer and the pop-up geometry are the scene's (or a host's) job. A widget that
	 * never sets one costs a string that is empty, and a container that does not forward hover does
	 * not grow a special case.
	 */
	void setToolTip(std::string text) { toolTipText = std::move(text); }
	/** @brief The hint a tooltip shows for this widget, or an empty string. */
	const std::string& toolTip() const noexcept { return toolTipText; }
	/**
	 * @brief Sets the title line drawn above the hint, in the tooltip's stronger style.
	 * @param title Title text; empty means a body-only hint.
	 */
	void setToolTipTitle(std::string title) { toolTipTitleText = std::move(title); }
	/** @brief The title line of the hint, or an empty string. */
	const std::string& toolTipTitle() const noexcept { return toolTipTitleText; }
	///@name Validation state
	///@{
	/**
	 * @brief Sets the validation error message this widget carries, or clears it with empty text.
	 *
	 * The widget owns the message because three consumers read the same fact: the error
	 * decoration an `ErrorProvider` draws, the tooltip that replaces the hint while the widget is
	 * invalid, and the accessibility tree (`Invalid` state plus `errorText`). Writing it here
	 * keeps one copy that cannot disagree with itself. A message set by a widget's own editing
	 * rules (a grid's refused commit) is reported the same way.
	 */
	void setErrorText(std::string text) { errorTextValue = std::move(text); }
	/** @brief Clears the validation error message. */
	void clearErrorText() { errorTextValue.clear(); }
	/** @brief The current validation error message, or an empty string. */
	const std::string& errorText() const noexcept { return errorTextValue; }
	/** @brief True when the widget currently holds a validation error. */
	bool hasError() const noexcept { return !errorTextValue.empty(); }
	///@}
	/**
	 * @brief Keeps the hint on screen while the pointer rests, ignoring the auto-pop timer.
	 * @param value True for a hint that never fades on its own.
	 *
	 * The reference's `ShowAlways` is about a hint outliving its usual lifetime; a scene that is
	 * always active has no "inactive window" to bypass, so the flag is exactly this policy.
	 */
	void setShowToolTipAlways(bool value) noexcept { toolTipAlways = value; }
	/** @brief True when the hint ignores @ref ToolTipStyle::autoPopDelay. */
	bool showToolTipAlways() const noexcept { return toolTipAlways; }
	/** @brief The small mark drawn beside the hint's title. */
	ToolTipIcon toolTipIcon() const noexcept { return toolTipIconValue; }
	/** @brief Sets the hint's mark; @ref ToolTipIcon::NoIcon removes the column. */
	void setToolTipIcon(ToolTipIcon value) noexcept { toolTipIconValue = value; }
	/**
	 * @brief Per-widget overrides for the tooltip clock.
	 * @param initial Seconds before the hint appears; negative keeps the shared style.
	 * @param reshow Seconds before a returned hint reappears; negative keeps the style.
	 * @param autoPop Seconds the hint stays; negative keeps the style.
	 */
	void setToolTipDelays(float initial, float reshow, float autoPop) noexcept
	{
		toolTipInitialDelayValue = initial >= 0.0f ? initial : -1.0f;
		toolTipReshowDelayValue = reshow >= 0.0f ? reshow : -1.0f;
		toolTipAutoPopDelayValue = autoPop >= 0.0f ? autoPop : -1.0f;
	}
	/** @brief Per-widget initial delay, or a negative value when the style applies. */
	float toolTipInitialDelay() const noexcept { return toolTipInitialDelayValue; }
	/** @brief Per-widget reshow delay, or a negative value when the style applies. */
	float toolTipReshowDelay() const noexcept { return toolTipReshowDelayValue; }
	/** @brief Per-widget auto-pop delay, or a negative value when the style applies. */
	float toolTipAutoPopDelay() const noexcept { return toolTipAutoPopDelayValue; }

	/// @name Visual compositing, transforms and hit-test shape
	///@{
	/** @brief Local opacity in `[0, 1]`. */
	float opacity() const noexcept { return opacity_; }
	/** @brief Sets local opacity, clamped to `[0, 1]`. */
	void setOpacity(float value) noexcept;
	/** @brief Accumulated opacity multiplied up the parent chain. */
	float effectiveOpacity() const noexcept;
	/** @brief Local colour tint multiplier. */
	const glm::fvec4& tint() const noexcept { return tint_; }
	/** @brief Sets the local colour tint multiplier. */
	void setTint(const glm::fvec4& value) noexcept { tint_ = value; }
	/** @brief Accumulated tint up the parent chain with @ref effectiveOpacity() in alpha. */
	glm::fvec4 effectiveTint() const noexcept;
	/** @brief Local 2D affine transform around its normalized pivot. */
	const GuiTransform2D& transform() const noexcept { return transform_; }
	/** @brief Sets the local 2D affine transform. */
	void setTransform(const GuiTransform2D& value) noexcept { transform_ = value; }
	/** @brief True when this widget or any ancestor carries a non-identity transform. */
	bool hasTransform() const noexcept;
	/** @brief Local 3x3 affine matrix around this widget's pivot point. */
	glm::fmat3 localMatrix() const noexcept;
	/** @brief World 3x3 affine matrix accumulated from root to this widget. */
	glm::fmat3 worldMatrix() const noexcept;
	/** @brief Non-rectangular hit-test mask (defaults to full rectangle). */
	const HitTestMask& hitTestMask() const noexcept { return hitTestMask_; }
	/** @brief Installs a non-rectangular hit-test mask consulted by @ref contains(). */
	void setHitTestMask(HitTestMask mask) { hitTestMask_ = std::move(mask); }
	/** @brief Optional theme style-class variant (e.g. `"primary"`, `"close"`, `"holo"`). */
	const std::string& styleClass() const noexcept { return styleClass_; }
	/** @brief Sets the optional theme style-class variant queried on @ref Lotte::Gui::Theme. */
	void setStyleClass(std::string value) { styleClass_ = std::move(value); }
	///@}
	/** @brief The pointer shape the host should show over this widget. */
	virtual PointerCursor pointerCursor() const noexcept { return PointerCursor::Arrow; }
	/**
	 * @brief Gives or takes the keyboard focus.
	 * @param value New focus.
	 *
	 * The router is the only thing that should call this: two widgets must never both believe they
	 * are focused, and only a single owner of the chain can promise that. The widget is told through
	 * @ref onFocusChanged, which is the only place its own state can react.
	 */
	void setFocused(bool value);
	/**
	 * @brief Whether a focus ring should be drawn around this widget.
	 *
	 * A field that shows a caret does not need one; a button that shows nothing else does. The router
	 * asks, so a widget opts out with one line instead of growing a drawing path.
	 */
	virtual bool wantsFocusRing() const noexcept { return true; }
	/**
	 * @brief Does what a completed click would do, without a pointer.
	 * @return True when the widget did something with it.
	 *
	 * The keyboard's half of a press - Space on a button, Enter on a combo box - and the default does
	 * nothing, so a widget that does not answer it costs the router nothing. A widget that answers
	 * true promises it behaved exactly as a click: a button toggles before it emits, a combo opens.
	 */
	virtual bool activate()
	{
		return false;
	}
	///@}

	///@name Accessibility
	///@{
	/**
	 * @brief The accessible role a control of this class reports.
	 *
	 * Unknown by default: a widget that has not been given an accessibility model still appears in
	 * the tree, it just says nothing about what it is. See `LteAccessible.hpp` for the vocabulary.
	 */
	virtual AccessibleRole accessibleRole() const noexcept { return AccessibleRole::Unknown; }
	/**
	 * @brief What this widget reports about itself to an assistive technology.
	 *
	 * The base fills the role, the tooltip as description and the states the widget already
	 * knows: Enabled (a non-selectable widget has no disabled state, so it always is), Focused
	 * from @ref hasFocus, Focusable from @ref selectable() and Hidden from @ref hidden. A
	 * control overrides this to add its name, value, extra states and the actions it accepts.
	 */
	virtual AccessibleInfo accessibleInfo() const;
	/**
	 * @brief Appends this widget's item children to an accessible tree node.
	 *
	 * Item children are model entries that are not widgets: a list row, a tree row, a grid cell.
	 * The base appends nothing; a control that owns items overrides it and uses
	 * @ref AccessibleNodeRef with a row and/or column.
	 */
	virtual void appendAccessibleChildren(std::vector<AccessibleNode>& out) const { (void)out; }
	/**
	 * @brief Performs an accessibility action on this widget or one of its items.
	 * @param action The action requested.
	 * @param row Item row for an item node, or `-1` for the widget itself.
	 * @param column Item column for a cell node, or `-1`.
	 * @return True when the widget did the action.
	 *
	 * The base answers @ref AccessibleAction::Activate by calling @ref activate();
	 * @ref AccessibleAction::SetFocus is routed by @ref AccessibilitySession through the focus
	 * router, so no widget needs to implement it.
	 */
	virtual bool performAccessibleAction(AccessibleAction action, int row = -1, int column = -1);
	///@}

	/**
	 * @brief Modifiers the scene saw held when it delivered the last pointer event.
	 *
	 * A press means different things with Shift and Control held - a range, a toggle - and the
	 * pointer path has no room for them in `onClick()`'s arguments without changing every widget's
	 * signature. The scene sets this before it delivers, the way the reference reads its modifier
	 * key state, and a widget that does not care never looks.
	 */
	KeyModifiers pointerModifiers() const noexcept { return pointerModifiers_; }
	/** @brief Sets @ref pointerModifiers; the scene's business, not a widget's. */
	void setPointerModifiers(KeyModifiers modifiers) noexcept { pointerModifiers_ = modifiers; }

	/**
	 * @brief Delivers a click in widget-local coordinates.
	 * @param offset Click position relative to @ref topLeft().
	 * @param button Backend mouse-button index.
	 * @param state Backend mouse-button state byte (pressed/released flags).
	 * @param clicks Click count for the event.
	 * @return True when the widget handled the event.
	 */
	virtual bool onClick(const glm::fvec2& offset, std::uint8_t button,
						 std::uint8_t state, std::uint8_t clicks) = 0;

	/**
	 * @brief Delivers pointer motion in widget-local coordinates.
	 * @param offset Pointer position relative to @ref topLeft().
	 *
	 * The default does nothing: a button only reacts to presses, while a control with
	 * a continuous value has to follow the pointer between the press and the release.
	 * A scene that owns the pointer forwards every motion event here, for the widget
	 * under the pointer and for any widget whose `Clicked` bit is still set, so a drag
	 * that leaves the rectangle keeps updating.
	 */
	virtual void onPointerMove(const glm::fvec2& offset);

	/**
	 * @brief Delivers a wheel notch to the widget.
	 * @param notches Positive when the wheel turns away from the user.
	 * @param offset Pointer position relative to @ref topLeft().
	 * @return True when the widget used the notch.
	 *
	 * The scene forwards the wheel to the widget under the pointer, because only that widget
	 * knows what a notch means for it - a scroll area moves its content, a spin box would step its
	 * value - and a container passes it on to the child it considers current.
	 */
	virtual bool onWheel(float notches, const glm::fvec2& offset)
	{
		(void)notches;
		(void)offset;
		return false;
	}

	///@name Drag and drop
	///@{
	/**
	 * @brief A drag entered this widget: return the effects it accepts at @p point.
	 * @param data Payload being dragged.
	 * @param point Pointer position relative to @ref topLeft(), like `onClick`'s offset.
	 *
	 * Called by @ref Lotte::Gui::DragDropManager::dragMove when the pointer moves onto this widget.
	 * Returning zero refuses the drag (nothing is highlighted, the hover effect is none).
	 */
	virtual DropEffects dragEnter(const DataObject& data, const glm::fvec2& point)
	{
		(void)data;
		(void)point;
		return 0;
	}
	/** @brief The drag moved inside this widget: return the effects it still accepts at @p point. */
	virtual DropEffects dragOver(const DataObject& data, const glm::fvec2& point)
	{
		(void)data;
		(void)point;
		return 0;
	}
	/** @brief The drag left this widget, was cancelled, or its drop was refused. */
	virtual void dragLeave() {}
	/**
	 * @brief The drag was dropped on this widget: perform the drop and return what was done.
	 * @return The effect performed; zero refuses the drop (the manager treats it as cancelled).
	 */
	virtual DropEffects drop(const DataObject& data, const glm::fvec2& point)
	{
		(void)data;
		(void)point;
		return 0;
	}
	///@}

	/**
	 * @brief Delivers a key press to the widget.
	 * @param event Which key, with its modifiers and press state.
	 * @return True when the widget used the key.
	 *
	 * Keys go to the widget that has *focus*, and focus is a scene question - a list that is open
	 * over a form takes the arrows and Escape, a text field takes them while the caret is in it.
	 * The widget only answers "did I use it", which is what lets a container forward a key it does
	 * not want and lets the scene fall through to its next candidate.
	 */
	virtual bool keyPress(const KeyEvent& event)
	{
		(void)event;
		return false;
	}

	/** @brief Emitted only when the state bitmask actually changes. */
	StateSignal stateChanged;
	/** @brief Emitted by every geometry setter. */
	PositionSignal positionChanged;

protected:
	/**
	 * @brief Publishes a new state bitmask.
	 * @param newState New bitmask; no signal is emitted when it equals the old one.
	 */
	void changeState(WidgetState newState);

	/**
	 * @brief Notification that the focus moved on or off this widget.
	 * @param focused New focus.
	 *
	 * The base sets the @ref Lotte::Gui::WidgetStateFlag::Focused bit, which is all a theme needs. A
	 * widget with state of its own - an editor with a caret to restart - overrides and calls this.
	 */
	virtual void onFocusChanged(bool focused);

	/**
	 * @brief Per-frame animation hook for a concrete widget.
	 * @param deltaSeconds Elapsed time since the previous update, in seconds.
	 *
	 * The base class does not schedule updates; a future root/event loop will.
	 */
	virtual void timedUpdate(float deltaSeconds) = 0;

	friend class ScreenStack;

private:
	/** @brief Current interaction-state bitmask. */
	WidgetState state_ = 0;
	/** @brief When true, renderers skip the widget. */
	bool hidden_ = false;
	/** @brief Whether Tab stops here; see @ref tabStop. */
	bool tabStop_ = true;
	/** @brief Order key among siblings; see @ref tabIndex. */
	int tabIndex_ = 0;
	/** @brief Modifiers held when the last pointer event was delivered; see @ref pointerModifiers. */
	KeyModifiers pointerModifiers_ = 0;
	/** @brief The container that owns this widget, or null. */
	Widget* parent_ = nullptr;
	/** @brief The dock edge a generic layout panel reads. */
	DockStyle dockStyle = DockStyle::NoDock;
	/** @brief Dock thickness in pixels; zero means the current axis size. */
	float dockThickness = 0.0f;
	/** @brief The anchor mask a generic layout panel reads. */
	AnchorStyles anchorStyles = 0;
	/** @brief Outstanding suspendLayout calls. */
	int layoutSuspensions = 0;
	/** @brief Whether @ref preferredSize follows content. */
	bool autoSizeEnabled = false;
	/** @brief The mask the margins below were captured for. */
	AnchorStyles capturedAnchors = 0;
	/** @brief Margins from the parent's four edges, captured for @ref capturedAnchors. */
	float anchorLeft = 0.0f;
	float anchorTop = 0.0f;
	float anchorRight = 0.0f;
	float anchorBottom = 0.0f;
	/** @brief Hint a tooltip shows for this widget; see @ref setToolTip. */
	std::string toolTipText;
	/** @brief The title line of the hint. */
	std::string toolTipTitleText;
	/** @brief Validation error message; see @ref setErrorText. */
	std::string errorTextValue;
	/** @brief Whether the hint ignores the auto-pop timer. */
	bool toolTipAlways = false;
	/** @brief The small mark beside the hint's title. */
	ToolTipIcon toolTipIconValue = ToolTipIcon::NoIcon;
	/** @brief Per-widget tooltip clock overrides; negative means "use the style". */
	float toolTipInitialDelayValue = -1.0f;
	float toolTipReshowDelayValue = -1.0f;
	float toolTipAutoPopDelayValue = -1.0f;
	/** @brief Top-left corner in pixels. */
	glm::fvec2 topLeft_ = glm::fvec2(0.0f);
	/** @brief Bottom-right corner in pixels. */
	glm::fvec2 bottomRight_ = glm::fvec2(0.0f);
	/** @brief Local opacity in `[0, 1]`. */
	float opacity_ = 1.0f;
	/** @brief Local colour tint multiplier. */
	glm::fvec4 tint_ = glm::fvec4(1.0f);
	/** @brief Local 2D affine transform. */
	GuiTransform2D transform_ {};
	/** @brief Optional non-rectangular hit-test shape. */
	HitTestMask hitTestMask_ {};
	/** @brief Optional theme style-class variant identifier (e.g. `"primary"`, `"close"`). */
	std::string styleClass_;
};

} // namespace Gui
} // namespace Lotte

#endif // LTEWIDGET_HPP

