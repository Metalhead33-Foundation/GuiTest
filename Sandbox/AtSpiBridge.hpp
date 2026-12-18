#ifndef SANDBOX_ATSPI_BRIDGE_HPP
#define SANDBOX_ATSPI_BRIDGE_HPP
/**
 * @file AtSpiBridge.hpp
 * @brief Maps Lotte's accessible tree onto Sepha's transport-neutral AT-SPI model.
 *
 * Lotte and Sepha never include each other; the host (Sandbox or any application) is where the
 * two vocabularies meet. `buildAtSpiTree` assigns stable ids to every accessible node, maps roles,
 * states and actions, and returns the id -> node-ref table `applyAtSpiAction` needs to route an
 * AT-SPI DoAction back through `AccessibilitySession`.
 */
#include <Lotte/Gui/Access/LteAccessible.hpp>
#include <Sepha/Access/SphAtSpi.hpp>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>

namespace Sandbox {

/** @brief AT-SPI tree plus the Lotte node refs each id stands for. */
struct MappedAtSpiTree {
	Sph::AtSpiTree tree; ///< Flat neutral tree.
	std::unordered_map<std::uint64_t, Lotte::Gui::AccessibleNodeRef> refs; ///< id -> node ref.
};

/// @brief Maps one Lotte role to the AT-SPI role vocabulary.
[[nodiscard]] inline Sph::AtSpiRole mapAccessibleRole(Lotte::Gui::AccessibleRole role) noexcept
{
	using Lotte::Gui::AccessibleRole;
	switch (role) {
	case AccessibleRole::Window: return Sph::AtSpiRole::Window;
	case AccessibleRole::Dialog: return Sph::AtSpiRole::Dialog;
	case AccessibleRole::Panel: return Sph::AtSpiRole::Panel;
	case AccessibleRole::GroupBox: return Sph::AtSpiRole::GroupBox;
	case AccessibleRole::Label: return Sph::AtSpiRole::Label;
	case AccessibleRole::Button: return Sph::AtSpiRole::PushButton;
	case AccessibleRole::CheckBox: return Sph::AtSpiRole::CheckBox;
	case AccessibleRole::RadioButton: return Sph::AtSpiRole::RadioButton;
	case AccessibleRole::TextInput: return Sph::AtSpiRole::Text;
	case AccessibleRole::ComboBox: return Sph::AtSpiRole::ComboBox;
	case AccessibleRole::List: return Sph::AtSpiRole::List;
	case AccessibleRole::ListItem: return Sph::AtSpiRole::ListItem;
	case AccessibleRole::Grid: return Sph::AtSpiRole::Table;
	case AccessibleRole::GridCell: return Sph::AtSpiRole::TableCell;
	case AccessibleRole::Tree: return Sph::AtSpiRole::Tree;
	case AccessibleRole::TreeItem: return Sph::AtSpiRole::TreeItem;
	case AccessibleRole::MenuBar: return Sph::AtSpiRole::MenuBar;
	case AccessibleRole::Menu: return Sph::AtSpiRole::Menu;
	case AccessibleRole::MenuItem: return Sph::AtSpiRole::MenuItem;
	case AccessibleRole::Tab: return Sph::AtSpiRole::PageTab;
	case AccessibleRole::TabPanel: return Sph::AtSpiRole::Panel;
	case AccessibleRole::Slider: return Sph::AtSpiRole::Slider;
	case AccessibleRole::ProgressBar: return Sph::AtSpiRole::ProgressBar;
	case AccessibleRole::ToolTip: return Sph::AtSpiRole::ToolTip;
	case AccessibleRole::ScrollBar: return Sph::AtSpiRole::ScrollBar;
	case AccessibleRole::Splitter: return Sph::AtSpiRole::SplitPane;
	case AccessibleRole::TabList: return Sph::AtSpiRole::PageTabList;
	default: return Sph::AtSpiRole::Unknown;
	}
}

/// @brief Maps Lotte state flags to AT-SPI state bits.
[[nodiscard]] inline std::uint64_t mapAccessibleStates(
Lotte::Gui::AccessibleStates states) noexcept
{
	using Lotte::Gui::AccessibleStateFlag;
	std::uint64_t mask = 0;
	const auto add = [&mask, states](Lotte::Gui::AccessibleStateFlag flag, Sph::AtSpiState state) {
		if (Lotte::Gui::hasAccessibleState(states, flag))
			mask |= Sph::atSpiStateBit(state);
	};
	add(AccessibleStateFlag::Enabled, Sph::AtSpiState::Enabled);
	add(AccessibleStateFlag::Enabled, Sph::AtSpiState::Sensitive);
	add(AccessibleStateFlag::Focused, Sph::AtSpiState::Focused);
	add(AccessibleStateFlag::Focusable, Sph::AtSpiState::Focusable);
	add(AccessibleStateFlag::Checkable, Sph::AtSpiState::Checkable);
	add(AccessibleStateFlag::Checked, Sph::AtSpiState::Checked);
	add(AccessibleStateFlag::Expanded, Sph::AtSpiState::Expanded);
	add(AccessibleStateFlag::Collapsed, Sph::AtSpiState::Collapsed);
	add(AccessibleStateFlag::Selected, Sph::AtSpiState::Selected);
	add(AccessibleStateFlag::Selectable, Sph::AtSpiState::Selectable);
	add(AccessibleStateFlag::Editable, Sph::AtSpiState::Editable);
	add(AccessibleStateFlag::ReadOnly, Sph::AtSpiState::ReadOnly);
	add(AccessibleStateFlag::Busy, Sph::AtSpiState::Busy);
	add(AccessibleStateFlag::Modal, Sph::AtSpiState::Modal);
	add(AccessibleStateFlag::MultiSelectable, Sph::AtSpiState::MultiSelectable);
	add(AccessibleStateFlag::Invalid, Sph::AtSpiState::InvalidEntry);
	mask |= Sph::atSpiStateBit(Sph::AtSpiState::Visible) | Sph::atSpiStateBit(Sph::AtSpiState::Showing);
	return mask;
}

/// @brief Maps an accessible node tree (and its children) to the neutral AT-SPI tree.
[[nodiscard]] inline MappedAtSpiTree buildAtSpiTree(const Lotte::Gui::AccessibleNode& root)
{
	MappedAtSpiTree mapped;
	std::uint64_t nextId = 1;
	const auto visit = [&](const auto& self, const Lotte::Gui::AccessibleNode& source,
						   std::uint64_t parent) -> std::uint64_t {
		const std::uint64_t id = nextId++;
		Sph::AtSpiNode node;
		node.id = id;
		node.parent = parent;
		node.role = mapAccessibleRole(source.role);
		node.name = source.name;
		node.description = source.description;
		node.value = source.value;
		node.errorText = source.errorText;
		node.states = mapAccessibleStates(source.states);
		for (const Lotte::Gui::AccessibleAction action : source.actions) {
			const std::string name = Lotte::Gui::accessibleActionName(action);
			if (!name.empty() && name != "Unknown")
				node.actions.push_back(name);
		}
		node.x = static_cast<int>(source.topLeft.x);
		node.y = static_cast<int>(source.topLeft.y);
		node.width = static_cast<int>(source.bottomRight.x - source.topLeft.x);
		node.height = static_cast<int>(source.bottomRight.y - source.topLeft.y);
		mapped.refs.emplace(id, source.ref);
		if (parent == 0)
			mapped.tree.root = id;
		else {
			for (Sph::AtSpiNode& existing : mapped.tree.nodes)
				if (existing.id == parent)
					existing.children.push_back(id);
		}
		mapped.tree.nodes.push_back(node);
		for (const Lotte::Gui::AccessibleNode& child : source.children)
			self(self, child, id);
		return id;
	};
	visit(visit, root, 0);
	return mapped;
}

/// @brief Routes an AT-SPI DoAction back into @p session; false when the id/action is unknown.
inline bool applyAtSpiAction(Lotte::Gui::AccessibilitySession& session,
		const MappedAtSpiTree& mapped, std::uint64_t id, std::string_view actionName)
{
	const auto found = mapped.refs.find(id);
	if (found == mapped.refs.end())
		return false;
	Lotte::Gui::AccessibleAction action = Lotte::Gui::AccessibleAction::Activate;
	if (!Lotte::Gui::parseAccessibleAction(actionName, action))
		return false;
	return session.performAction(found->second, action);
}

} // namespace Sandbox
#endif // SANDBOX_ATSPI_BRIDGE_HPP
