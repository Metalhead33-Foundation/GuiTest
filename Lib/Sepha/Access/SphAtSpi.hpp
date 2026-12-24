#ifndef SPHATSPI_HPP
#define SPHATSPI_HPP
/**
 * @file SphAtSpi.hpp
 * @brief Transport-neutral AT-SPI protocol model: roles, states, flat node trees and a server facade.
 *
 * Sepha defines the neutral vocabulary and the server-side protocol operations; a host adapter
 * translates its accessibility snapshot into `AtSpiTree` and forwards actions through
 * `AtSpiServer::setActionHandler`. `AtSpiTransport` is the bus boundary;
 * `RecordingAtSpiTransport` records publishes/events for tests, while OS transports (D-Bus)
 * live in their own compile-guarded files.
 */
#include <Sepha/SephaLib.hpp>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace Sph {

/// @brief AT-SPI interface names used by `AtSpiServer::interfacesOf`.
inline constexpr const char* AtSpiAccessibleInterface = "org.a11y.atspi.Accessible";
inline constexpr const char* AtSpiActionInterface = "org.a11y.atspi.Action";
inline constexpr const char* AtSpiComponentInterface = "org.a11y.atspi.Component";
inline constexpr const char* AtSpiValueInterface = "org.a11y.atspi.Value";
inline constexpr const char* AtSpiSelectionInterface = "org.a11y.atspi.Selection";
inline constexpr const char* AtSpiTextInterface = "org.a11y.atspi.Text";

/** @brief Neutral accessibility role, mapped to AT-SPI role ids and names. */
enum class AtSpiRole : std::uint8_t {
	Unknown, Window, Dialog, Panel, GroupBox, Label, PushButton, CheckBox, RadioButton, Text,
	ComboBox, List, ListItem, Table, TableCell, Tree, TreeItem, MenuBar, Menu, MenuItem,
	PageTab, PageTabList, Slider, ProgressBar, ToolTip, ScrollBar, SplitPane
};

/// @brief AT-SPI role name (`"push button"`, `"page tab list"`, ...), or `"unknown"`.
[[nodiscard]] MH_SEPHA_API const char* atSpiRoleName(AtSpiRole role) noexcept;
/// @brief AT-SPI role id (matching `AtspiRole`); `68` for unknown.
[[nodiscard]] MH_SEPHA_API std::uint32_t atSpiRoleId(AtSpiRole role) noexcept;

/** @brief AT-SPI state bit positions (AT-SPI 2.0 `AtspiStateType`). */
enum class AtSpiState : std::uint8_t {
	Invalid = 0, Active = 1, Armed = 2, Busy = 3, Checked = 4, Collapsed = 5, Defunct = 6,
	Editable = 7, Enabled = 8, Expandable = 9, Expanded = 10, Focusable = 11, Focused = 12,
	HasTooltip = 13, Horizontal = 14, Iconified = 15, Modal = 16, MultiLine = 17,
	MultiSelectable = 18, Opaque = 19, Pressed = 20, Resizable = 21, Selectable = 22,
	Selected = 23, Sensitive = 24, Showing = 25, SingleLine = 26, Stale = 27, Transient = 28,
	Vertical = 29, Visible = 30, ManagesDescendants = 31, Indeterminate = 32, Required = 33,
	Truncated = 34, Animated = 35, InvalidEntry = 36, SupportsAutocompletion = 37,
	SelectableText = 38, IsDefault = 39, Visited = 40, Checkable = 41, HasPopup = 42, ReadOnly = 43
};

/// @brief One-bit mask for @p state (`1ull << bit position`).
[[nodiscard]] constexpr std::uint64_t atSpiStateBit(AtSpiState state) noexcept
{
	return std::uint64_t { 1 } << static_cast<unsigned>(state);
}
/// @brief Stable name of a state bit (`"enabled"`, `"read-only"`, ...).
[[nodiscard]] MH_SEPHA_API const char* atSpiStateName(AtSpiState state) noexcept;

/** @brief One flat node: identity, role, text, state mask, actions, children and extents. */
struct AtSpiNode {
	std::uint64_t id = 0;        ///< Stable positive id.
	std::uint64_t parent = 0;    ///< Parent id; `0` for the root.
	AtSpiRole role = AtSpiRole::Unknown; ///< Neutral role.
	std::string name;            ///< Accessible name.
	std::string description;     ///< Accessible description.
	std::string value;           ///< Current value text.
	std::string errorText;       ///< Validation message when invalid.
	std::uint64_t states = 0;    ///< `AtSpiState` bit mask.
	std::vector<std::string> actions;   ///< Action names in index order.
	std::vector<std::uint64_t> children; ///< Child ids in display order.
	int x = 0;                   ///< Screen-space x.
	int y = 0;                   ///< Screen-space y.
	int width = 0;               ///< Width in pixels.
	int height = 0;              ///< Height in pixels.
};

/** @brief Flat tree: nodes plus the root id. */
struct AtSpiTree {
	std::vector<AtSpiNode> nodes; ///< All nodes, any order.
	std::uint64_t root = 0;       ///< Id of the root node.
	/// @brief Node with @p id, or null.
	[[nodiscard]] const AtSpiNode* find(std::uint64_t id) const noexcept;
};

/// @brief Object path for @p id: root is `.../accessible/root`, others `.../accessible/<id>`.
[[nodiscard]] MH_SEPHA_API std::string atSpiObjectPath(std::uint64_t id);
/// @brief Validates ids, root, parent links and child references; false with @p error on a fault.
[[nodiscard]] MH_SEPHA_API bool validateAtSpiTree(const AtSpiTree& tree,
		std::string* error = nullptr);

/** @brief Something a server emits towards the accessibility bus. */
struct AtSpiEvent {
	/** @brief Event class. */
	enum class Kind : std::uint8_t { TreeChanged, NodeChanged, StateChanged, PropertyChanged, ChildrenChanged, Focus, Announcement };
	Kind kind = Kind::NodeChanged; ///< Event class.
	std::uint64_t node = 0;        ///< Node id, or `0` for announcements.
	std::string detail;            ///< Event detail (property/action name or message).
};

/** @brief Bus boundary: connect, publish a tree, emit events. */
class MH_SEPHA_API AtSpiTransport {
public:
	virtual ~AtSpiTransport() = default;
	/// @brief Connects to the accessibility bus; false with @p error on failure.
	virtual bool connect(std::string& error) = 0;
	/// @brief Disconnects (idempotent).
	virtual void disconnect() = 0;
	/// @brief True while connected.
	[[nodiscard]] virtual bool isConnected() const noexcept = 0;
	/// @brief Publishes (register or replace) the complete tree.
	virtual bool publish(const AtSpiTree& tree) = 0;
	/// @brief Emits one event.
	virtual void emit(const AtSpiEvent& event) = 0;
	/// @brief Installs the action callback a bus transport invokes on DoAction; no-op by default.
	virtual void setActionHandler(std::function<bool(std::uint64_t, std::string_view)>) {}
};

/** @brief Headless transport that records publishes and events. */
class MH_SEPHA_API RecordingAtSpiTransport final : public AtSpiTransport {
public:
	bool connect(std::string& error) override;
	void disconnect() override;
	[[nodiscard]] bool isConnected() const noexcept override { return connected_; }
	bool publish(const AtSpiTree& tree) override;
	void emit(const AtSpiEvent& event) override;
	/// @brief Last published tree.
	[[nodiscard]] const AtSpiTree& published() const noexcept { return published_; }
	/// @brief Number of publishes so far.
	[[nodiscard]] std::size_t publishCount() const noexcept { return publishCount_; }
	/// @brief Emitted events in order.
	[[nodiscard]] const std::vector<AtSpiEvent>& events() const noexcept { return events_; }
private:
	bool connected_ = false;
	AtSpiTree published_;
	std::size_t publishCount_ = 0;
	std::vector<AtSpiEvent> events_;
};

/** @brief Server-side protocol facade over an `AtSpiTransport`. */
class MH_SEPHA_API AtSpiServer {
public:
	/// @brief Creates a server bound to @p transport.
	explicit AtSpiServer(AtSpiTransport& transport);
	/// @brief Installs the callback that performs one node action; false rejects it.
	void setActionHandler(std::function<bool(std::uint64_t, std::string_view)> handler);
	/// @brief Connects the transport.
	bool connect(std::string& error);
	/// @brief Disconnects the transport.
	void disconnect();
	/// @brief True while connected.
	[[nodiscard]] bool isConnected() const noexcept { return connected_; }
	/// @brief Validates and publishes @p tree; false with @p error on invalid input or bus failure.
	bool publish(AtSpiTree tree, std::string* error = nullptr);
	/// @brief The published tree.
	[[nodiscard]] const AtSpiTree& tree() const noexcept { return tree_; }
	/// @brief Number of children of @p id (0 when absent).
	[[nodiscard]] std::size_t childCount(std::uint64_t id) const noexcept;
	/// @brief Child @p index of @p id, or null.
	[[nodiscard]] const AtSpiNode* childAt(std::uint64_t id, std::size_t index) const noexcept;
	/// @brief AT-SPI role id of @p id (unknown when absent).
	[[nodiscard]] std::uint32_t roleOf(std::uint64_t id) const noexcept;
	/// @brief AT-SPI state mask of @p id.
	[[nodiscard]] std::uint64_t statesOf(std::uint64_t id) const noexcept;
	/// @brief Bus interfaces implemented by @p id.
	[[nodiscard]] std::vector<std::string> interfacesOf(std::uint64_t id) const;
	/// @brief Invokes action @p actionIndex on @p id, calling the handler and emitting an event.
	bool doAction(std::uint64_t id, std::size_t actionIndex);
	/// @brief Emits one event through the transport when connected.
	void notify(const AtSpiEvent& event);
private:
	AtSpiTransport* transport_ = nullptr;
	AtSpiTree tree_;
	std::function<bool(std::uint64_t, std::string_view)> actionHandler_;
	bool connected_ = false;
};

} // namespace Sph
#endif // SPHATSPI_HPP
