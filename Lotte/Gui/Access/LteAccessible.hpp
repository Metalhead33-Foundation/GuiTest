#ifndef LTEACCESSIBLE_HPP
#define LTEACCESSIBLE_HPP
/**
 * @file LteAccessible.hpp
 * @brief What a widget tells an assistive technology, and the snapshot/notification contract.
 *
 * @section lte_access_why Why a value tree
 *
 * An assistive technology - a screen reader, a switch device, a test - needs the same facts a
 * sighted user reads off the screen: what a control is (role), what it is called (name), what it
 * holds (value), what can be done to it (actions), whether it is enabled/focused/checked/selected,
 * where it sits, and how the pieces nest. It gets them through an OS API: AT-SPI on Linux, UIA on
 * Windows, NSAccessibility on Cocoa. Every one of those APIs is a projection of one model, not a
 * different model.
 *
 * So the contract here is that model, in values: @ref Lotte::Gui::AccessibleInfo is what a widget
 * answers about itself, @ref Lotte::Gui::AccessibleNode is one node of the snapshot the tree
 * builder fills in, and @ref Lotte::Gui::AccessibilitySession is the live half - focus, selection,
 * value and announcement notifications, plus the action and focus requests coming back. An OS
 * adapter is a translation layer over the session; the recording-tree tests in `UnitTests` assert
 * the same snapshot without a display server.
 *
 * @section lte_access_link The link to focus and selection
 *
 * Focus is not copied: the session subscribes to @ref Lotte::Gui::FocusRouter::focusChanged, and
 * the snapshot's Focused bit is read from @ref Lotte::Gui::Widget::hasFocus() on every build.
 * There is no second notion of "which widget is focused" that could drift. Selection and value
 * changes are widget-owned (a list's current row, a grid's selection) and reach the session through
 * @ref Lotte::Gui::AccessibilitySession::notifySelectionChanged and its siblings: the widget that
 * changed is the one that knows, so it says so.
 *
 * @section lte_access_items Items are not widgets
 *
 * A list row, a tree node and a grid cell are model entries, not widgets, and a virtual grid may
 * have thousands of them. They are addressed by @ref Lotte::Gui::AccessibleNodeRef - the owning
 * widget plus a row and/or column - and produced by
 * @ref Lotte::Gui::Widget::appendAccessibleChildren, so the tree can grow item nodes without
 * materialising a widget per row. Only the visible cells of a grid are listed.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Core/LteGuiRenderable.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace Lotte {
namespace Gui {

class Widget;
class FocusRouter;

/**
 * @brief What kind of thing an accessible node is.
 *
 * One vocabulary for every OS mapping: an AT-SPI, UIA or NSAccessibility adapter translates the
 * role once, and a control names its role once. Values are stable and new roles are appended
 * before @ref AccessibleRole::Count.
 */
enum class AccessibleRole : std::uint8_t {
	Unknown,     /**< No model yet; the node exists but says nothing about what it is. */
	Window,      /**< A top-level window. */
	Dialog,      /**< A dialog box or scope that takes focus while open. */
	Panel,       /**< A grouping container with no semantics of its own. */
	GroupBox,    /**< A titled group. */
	Label,       /**< Static read-only text. */
	Button,      /**< A push button. */
	CheckBox,    /**< A two- (or three-) state box. */
	RadioButton, /**< A mutually exclusive choice. */
	TextInput,   /**< An editable text field. */
	ComboBox,    /**< A field with a drop-down list. */
	List,        /**< A list of items. */
	ListItem,    /**< One list entry. */
	Grid,        /**< A two-dimensional table of cells. */
	GridCell,    /**< One grid cell. */
	Tree,        /**< A hierarchy of items. */
	TreeItem,    /**< One tree node. */
	MenuBar,     /**< A horizontal menu strip. */
	Menu,        /**< A menu of commands. */
	MenuItem,    /**< One command. */
	Tab,         /**< One tab header. */
	TabPanel,    /**< The page a tab selects. */
	Slider,      /**< A continuous value control. */
	ProgressBar, /**< A display-only completion bar. */
	ToolTip,     /**< A transient hint. */
	ScrollBar,   /**< A scroll bar with a value and a range. */
	Splitter,    /**< A draggable divider between two panes. */
	TabList,     /**< A tab strip and its pages. */
	Count        /**< Number of roles; not a role. */
};

/// @brief Name of a role, or `"Unknown"`; the inverse of @ref parseAccessibleRole.
const char* accessibleRoleName(AccessibleRole role) noexcept;
/// @brief Parses a role name; false and @ref AccessibleRole::Unknown when unknown.
bool parseAccessibleRole(std::string_view name, AccessibleRole& out) noexcept;

/** @brief One accessibility state bit; states combine as a mask (@ref AccessibleStates). */
enum class AccessibleStateFlag : std::uint32_t {
	Enabled = 1u << 0,    /**< The control accepts interaction. */
	Focused = 1u << 1,    /**< This node has the keyboard focus. */
	Focusable = 1u << 2,  /**< The node can take focus. */
	Checkable = 1u << 3,  /**< The node has a check state. */
	Checked = 1u << 4,    /**< The node is checked. */
	Expanded = 1u << 5,   /**< A branch or pop-up is open. */
	Collapsed = 1u << 6,  /**< A branch or pop-up is closed. */
	Selected = 1u << 7,   /**< The node is in the current selection. */
	Selectable = 1u << 8, /**< The node can be selected. */
	Editable = 1u << 9,   /**< The value can be changed by the user. */
	ReadOnly = 1u << 10,  /**< The value is shown but cannot be changed. */
	Busy = 1u << 11,      /**< Work is in progress and the value is indeterminate. */
	Hidden = 1u << 12,         /**< The node is not shown. */
	Modal = 1u << 13,          /**< The node owns focus while it is open. */
	MultiSelectable = 1u << 14, /**< More than one item can be selected. */
	Invalid = 1u << 15         /**< The node's value failed validation; see `errorText`. */
};

/** @brief Bitmask of @ref AccessibleStateFlag values. */
using AccessibleStates = std::uint32_t;

/// @brief Combines two state flags.
inline constexpr AccessibleStates operator|(AccessibleStateFlag left, AccessibleStateFlag right) noexcept
{
	return AccessibleStates(left) | AccessibleStates(right);
}
/// @brief Combines a mask with a flag.
inline constexpr AccessibleStates operator|(AccessibleStates left, AccessibleStateFlag right) noexcept
{
	return left | AccessibleStates(right);
}
/// @brief Adds a flag to a mask.
inline AccessibleStates& operator|=(AccessibleStates& left, AccessibleStateFlag right) noexcept
{
	left |= AccessibleStates(right);
	return left;
}
/// @brief True when @p mask contains @p flag.
inline constexpr bool hasAccessibleState(AccessibleStates mask, AccessibleStateFlag flag) noexcept
{
	return (mask & AccessibleStates(flag)) != 0;
}
/// @brief Name of a state bit, or `"Unknown"`.
const char* accessibleStateName(AccessibleStateFlag flag) noexcept;

/** @brief An operation an accessible node accepts. */
enum class AccessibleAction : std::uint8_t {
	Activate,  /**< Do what a click does: press, toggle, open. */
	SetFocus,  /**< Give this node the keyboard focus. */
	Toggle,    /**< Flip a checkable node's check state. */
	Expand,    /**< Open a pop-up or branch. */
	Collapse,  /**< Close a pop-up or branch. */
	Increment, /**< Raise a continuous value by one step. */
	Decrement, /**< Lower a continuous value by one step. */
	Select,    /**< Make this item the current selection. */
	Count      /**< Number of actions; not an action. */
};

/// @brief Name of an action, or `"Unknown"`; the inverse of @ref parseAccessibleAction.
const char* accessibleActionName(AccessibleAction action) noexcept;
/// @brief Parses an action name; false and @ref AccessibleAction::Activate when unknown.
bool parseAccessibleAction(std::string_view name, AccessibleAction& out) noexcept;

/** @brief What a widget answers about itself; the raw material of one tree node. */
struct AccessibleInfo {
	AccessibleRole role = AccessibleRole::Unknown; /**< What kind of node this is. */
	std::string name;                              /**< The readable label. */
	std::string description;                       /**< Secondary help text. */
	std::string value;                             /**< The current value as text. */
	std::string errorText;                         /**< Validation message when @ref AccessibleStateFlag::Invalid is set. */
	AccessibleStates states = 0;                   /**< @ref AccessibleStateFlag mask. */
	std::vector<AccessibleAction> actions;         /**< Supported operations, in display order. */
};

/**
 * @brief Address of one accessible node: a widget, or an item inside it.
 *
 * `row` and `column` are `-1` when the node is the widget itself. A list item uses the row only, a
 * grid cell both. The pointer is only valid while that widget lives, which is the lifetime the
 * snapshot owning the ref was built under.
 */
struct AccessibleNodeRef {
	const Widget* owner = nullptr; /**< The widget that owns the node. */
	int row = -1;                  /**< Item row, or `-1`. */
	int column = -1;               /**< Item column, or `-1`. */

	/** @brief True when the ref names a widget. */
	bool isValid() const noexcept { return owner != nullptr; }
	/** @brief True when the ref names an item rather than the widget itself. */
	bool isItem() const noexcept { return owner != nullptr && (row >= 0 || column >= 0); }
	/** @brief Compares owner and both coordinates. */
	bool operator==(const AccessibleNodeRef& other) const noexcept
	{
		return owner == other.owner && row == other.row && column == other.column;
	}
	/** @brief Compares owner and both coordinates. */
	bool operator!=(const AccessibleNodeRef& other) const noexcept { return !(*this == other); }
};

/** @brief One node of a tree snapshot; item and widget nodes share the shape. */
struct AccessibleNode {
	AccessibleNodeRef ref;                         /**< Who this node stands for. */
	AccessibleRole role = AccessibleRole::Unknown; /**< What kind of node it is. */
	std::string name;                              /**< The readable label. */
	std::string description;                       /**< Secondary help text. */
	std::string value;                             /**< The current value as text. */
	std::string errorText;                         /**< Validation message when @ref AccessibleStateFlag::Invalid is set. */
	AccessibleStates states = 0;                   /**< @ref AccessibleStateFlag mask. */
	std::vector<AccessibleAction> actions;         /**< Supported operations, in display order. */
	glm::fvec2 topLeft{0.0f};                      /**< Scene-space top-left corner. */
	glm::fvec2 bottomRight{0.0f};                  /**< Scene-space bottom-right corner. */
	std::vector<AccessibleNode> children;          /**< Item nodes first, then widget children. */
};

/**
 * @brief Builds a recording tree from a renderable tree.
 * @param root Scene root (normally the same node the focus router is rooted at).
 *
 * Hidden widgets and their subtrees are left out: the tree describes what can be reached. A
 * non-widget renderable contributes no node of its own - its widget descendants attach to the
 * nearest widget ancestor, and a non-widget root becomes a synthetic @ref AccessibleRole::Panel.
 */
AccessibleNode buildAccessibleTree(const Renderable& root);
/// @brief First node in @p tree whose ref equals @p ref, or null.
const AccessibleNode* findAccessibleNode(const AccessibleNode& tree, const AccessibleNodeRef& ref) noexcept;
/// @brief Depth-first pre-order pointers into @p tree, root first.
std::vector<const AccessibleNode*> flattenAccessibleTree(const AccessibleNode& tree);

/** @brief What happened to an accessible node. */
enum class AccessibleEventKind : std::uint8_t {
	FocusChanged,     /**< A widget gained or lost focus. */
	SelectionChanged, /**< A list, tree or grid selection changed. */
	ValueChanged,     /**< A control's value changed. */
	NameChanged,      /**< A control's name changed. */
	StateChanged,     /**< A control's state mask changed. */
	Announcement,     /**< A live-region message with no node. */
	Count             /**< Number of event kinds; not an event. */
};

/// @brief Name of an event kind, or `"Unknown"`.
const char* accessibleEventKindName(AccessibleEventKind kind) noexcept;

/** @brief One notification an adapter forwards to the OS accessibility bus. */
struct AccessibleEvent {
	AccessibleEventKind kind = AccessibleEventKind::FocusChanged; /**< What happened. */
	AccessibleNodeRef ref;                                        /**< The node concerned, or invalid. */
	std::string text;                                             /**< Name or announcement text. */
};

/**
 * @brief The live half of the accessibility contract: snapshots, requests and notifications.
 *
 * The session is the boundary an OS adapter talks to. It owns no widgets and keeps no second copy
 * of focus or selection: @ref snapshot reads the tree on demand, focus notifications come from the
 * router's signal, and every other notification is raised by the widget that changed. The
 * @ref event signal carries them out; @ref performAction and @ref setFocus carry the adapter's
 * requests in.
 */
class MH_LOTTE_API AccessibilitySession {
public:
	/**
	 * @brief Creates a session over @p root.
	 * @param root Scene root; must outlive the session.
	 * @param router Optional focus router; when present, focus events and requests go through it.
	 */
	explicit AccessibilitySession(const Renderable& root, FocusRouter* router = nullptr);
	/// @brief Disconnects from the router.
	~AccessibilitySession();
	AccessibilitySession(const AccessibilitySession&) = delete;
	AccessibilitySession& operator=(const AccessibilitySession&) = delete;

	/// @name Wiring
	///@{
	/// @brief Replaces the root; the next snapshot reads it.
	void setRoot(const Renderable& root) { root_ = &root; }
	/// @brief The current root.
	const Renderable* root() const noexcept { return root_; }
	/// @brief Subscribes to @p router (or disconnects when null).
	void setFocusRouter(FocusRouter* router);
	/// @brief The subscribed router, or null.
	FocusRouter* focusRouter() const noexcept { return router_; }
	///@}

	/// @name Requests
	///@{
	/// @brief Builds a fresh recording tree over the current root.
	AccessibleNode snapshot() const;
	/// @brief Performs @p action on @p ref; @ref AccessibleAction::SetFocus calls @ref setFocus.
	bool performAction(const AccessibleNodeRef& ref, AccessibleAction action);
	/// @brief Moves focus to @p ref (and selects its item, if it is one).
	bool setFocus(const AccessibleNodeRef& ref);
	///@}

	/// @name Notifications
	///@{
	/// @brief Emits @ref AccessibleEventKind::SelectionChanged for @p widget.
	void notifySelectionChanged(const Widget& widget);
	/// @brief Emits @ref AccessibleEventKind::ValueChanged for @p widget.
	void notifyValueChanged(const Widget& widget);
	/// @brief Emits @ref AccessibleEventKind::NameChanged for @p widget.
	void notifyNameChanged(const Widget& widget);
	/// @brief Emits @ref AccessibleEventKind::StateChanged for @p widget.
	void notifyStateChanged(const Widget& widget);
	/// @brief Emits @ref AccessibleEventKind::Announcement with no node and @p text.
	void announce(std::string text);
	///@}

	/// @brief Emitted for every notification; the adapter's outbound queue.
	Elv::Util::Signal<AccessibleEvent> event;

private:
	/** @brief Emits a widget event with the widget's accessible name as text. */
	void emitFor(AccessibleEventKind kind, const Widget& widget);
	/** @brief Router slot: forwards a focus change as a FocusChanged event. */
	void onFocusChanged(Widget* current, Widget* previous);

	/** @brief The node snapshots are built from. */
	const Renderable* root_ = nullptr;
	/** @brief The router focus changes are read from; not owned. */
	FocusRouter* router_ = nullptr;
	/** @brief Subscription to the router's focusChanged signal. */
	Elv::Util::ScopedConnection<Widget*, Widget*> focusLink;
};

} // namespace Gui
} // namespace Lotte

#endif // LTEACCESSIBLE_HPP
