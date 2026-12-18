/**
 * @file GuiAccessibilityTests.cpp
 * @brief The accessibility contract: recording tree, item nodes, focus sync, dialog scope.
 */
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Access/LteAccessible.hpp>
#include <Lotte/Gui/Controls/LteButton.hpp>
#include <Lotte/Gui/Controls/LteCheckBox.hpp>
#include <Lotte/Gui/Controls/LteComboBox.hpp>
#include <Lotte/Gui/Controls/LteDialog.hpp>
#include <Lotte/Gui/Controls/LteGrid.hpp>
#include <Lotte/Gui/Controls/LteGroupBox.hpp>
#include <Lotte/Gui/Controls/LteLabel.hpp>
#include <Lotte/Gui/Controls/LteListBox.hpp>
#include <Lotte/Gui/Controls/LteProgressBar.hpp>
#include <Lotte/Gui/Controls/LteSlider.hpp>
#include <Lotte/Gui/Controls/LteTextInput.hpp>
#include <Lotte/Gui/Controls/LteTreeView.hpp>
#include <Lotte/Gui/Core/LteFocusRouter.hpp>
#include <Lotte/Gui/Core/LteLayoutPanel.hpp>
#include <Lotte/Gui/Models/LteItemModel.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <glm/glm.hpp>
#include <algorithm>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace Lotte::Gui;

/** @brief The node in @p tree that belongs to @p widget itself (not an item). */
const AccessibleNode* widgetNode(const AccessibleNode& tree, const Widget& widget)
{
	return findAccessibleNode(tree, AccessibleNodeRef { &widget, -1, -1 });
}

/** @brief True when @p node lists @p action. */
bool hasAction(const AccessibleNode& node, AccessibleAction action)
{
	return std::find(node.actions.begin(), node.actions.end(), action) != node.actions.end();
}

/** @brief A small writable table model for the grid accessible-cell tests. */
class EditableTable : public AbstractTableModel {
public:
	EditableTable(std::vector<std::vector<std::string>> rows, int columns)
		: AbstractTableModel(columns), rows_(std::move(rows))
	{
	}
	int rowCount(const ItemIndex& parent = {}) const override
	{
		return parent.isValid() ? 0 : int(rows_.size());
	}
	ItemData data(const ItemIndex& index, ItemRole role) const override
	{
		if (role != ItemRole::Display && role != ItemRole::Edit) {
			return {};
		}
		if (!index.isValid() || index.row() < 0 || index.row() >= int(rows_.size())) {
			return {};
		}
		const std::vector<std::string>& row = rows_[std::size_t(index.row())];
		if (index.column() < 0 || index.column() >= int(row.size())) {
			return {};
		}
		return ItemData(row[std::size_t(index.column())]);
	}
	bool setData(const ItemIndex& index, ItemData value, ItemRole role) override
	{
		if (role != ItemRole::Edit || !index.isValid()) {
			return false;
		}
		rows_[std::size_t(index.row())][std::size_t(index.column())] = value.sortText();
		return true;
	}
	ItemFlags flags(const ItemIndex& index) const override
	{
		return index.isValid() ? (ItemFlag::Selectable | ItemFlag::Enabled | ItemFlag::Editable) : 0u;
	}

private:
	std::vector<std::vector<std::string>> rows_;
};

} // namespace

TEST_CASE("A recording accessibility tree reports roles, names, states and actions", "[gui][access]")
{
	auto panel = std::make_shared<LayoutPanel>();
	panel->setPosition(glm::fvec2(0.0f, 0.0f), glm::fvec2(800.0f, 600.0f));
	auto label = std::make_shared<Label>("Greeting");
	auto button = std::make_shared<Button>();
	button->setCaptionText("Save");
	auto check = std::make_shared<CheckBox>();
	check->setCaptionText("Enabled");
	auto radio = std::make_shared<RadioButton>();
	radio->setCaptionText("Choice");
	auto input = std::make_shared<TextInput>();
	input->setText("hello");
	auto combo = std::make_shared<ComboBox>(std::vector<std::string> { "One", "Two" }, 0);
	auto list = std::make_shared<ListBox>();
	list->setItems({ "Alpha", "Beta", "Gamma" });
	list->setCurrentIndex(1);
	auto slider = std::make_shared<Slider>();
	slider->setRange(0.0f, 10.0f, 1.0f);
	slider->setValue(3.0f);
	auto group = std::make_shared<GroupBox>("Options");
	auto progress = std::make_shared<ProgressBar>();
	progress->setRange(0.0f, 100.0f);
	progress->setValue(50.0f);

	const std::vector<std::shared_ptr<Widget>> children = { label, button, check, radio, input, combo,
		list, slider, group, progress };
	for (const std::shared_ptr<Widget>& child : children) {
		panel->addChild(child);
	}
	button->setPosition(glm::fvec2(10.0f, 20.0f), glm::fvec2(110.0f, 60.0f));

	const AccessibleNode tree = buildAccessibleTree(*panel);
	REQUIRE(tree.role == AccessibleRole::Panel);
	CHECK(tree.ref == (AccessibleNodeRef { panel.get(), -1, -1 }));

	const AccessibleNode* labelNode = widgetNode(tree, *label);
	REQUIRE(labelNode != nullptr);
	CHECK(labelNode->role == AccessibleRole::Label);
	CHECK(labelNode->name == "Greeting");
	CHECK(hasAccessibleState(labelNode->states, AccessibleStateFlag::Enabled));
	CHECK_FALSE(hasAccessibleState(labelNode->states, AccessibleStateFlag::Focusable));
	CHECK(labelNode->actions.empty());

	const AccessibleNode* buttonNode = widgetNode(tree, *button);
	REQUIRE(buttonNode != nullptr);
	CHECK(buttonNode->role == AccessibleRole::Button);
	CHECK(buttonNode->name == "Save");
	CHECK(hasAccessibleState(buttonNode->states, AccessibleStateFlag::Focusable));
	CHECK(buttonNode->topLeft == glm::fvec2(10.0f, 20.0f));
	CHECK(buttonNode->bottomRight == glm::fvec2(110.0f, 60.0f));
	REQUIRE(buttonNode->actions.size() == 1);
	CHECK(buttonNode->actions[0] == AccessibleAction::Activate);

	const AccessibleNode* checkNode = widgetNode(tree, *check);
	REQUIRE(checkNode != nullptr);
	CHECK(checkNode->role == AccessibleRole::CheckBox);
	CHECK(hasAccessibleState(checkNode->states, AccessibleStateFlag::Checkable));
	CHECK_FALSE(hasAccessibleState(checkNode->states, AccessibleStateFlag::Checked));
	CHECK_FALSE(hasAction(*checkNode, AccessibleAction::Activate));
	CHECK(hasAction(*checkNode, AccessibleAction::Toggle));

	const AccessibleNode* radioNode = widgetNode(tree, *radio);
	REQUIRE(radioNode != nullptr);
	CHECK(radioNode->role == AccessibleRole::RadioButton);

	const AccessibleNode* inputNode = widgetNode(tree, *input);
	REQUIRE(inputNode != nullptr);
	CHECK(inputNode->role == AccessibleRole::TextInput);
	CHECK(inputNode->value == "hello");
	CHECK(hasAccessibleState(inputNode->states, AccessibleStateFlag::Editable));
	input->setReadOnly(true);
	CHECK(hasAccessibleState(widgetNode(buildAccessibleTree(*panel), *input)->states,
		AccessibleStateFlag::ReadOnly));
	input->setReadOnly(false);

	const AccessibleNode* comboNode = widgetNode(tree, *combo);
	REQUIRE(comboNode != nullptr);
	CHECK(comboNode->role == AccessibleRole::ComboBox);
	CHECK(comboNode->value == "One");
	CHECK(hasAccessibleState(comboNode->states, AccessibleStateFlag::Collapsed));
	CHECK(hasAction(*comboNode, AccessibleAction::Expand));

	const AccessibleNode* sliderNode = widgetNode(tree, *slider);
	REQUIRE(sliderNode != nullptr);
	CHECK(sliderNode->role == AccessibleRole::Slider);
	CHECK(sliderNode->value == std::to_string(3.0f));
	CHECK(hasAction(*sliderNode, AccessibleAction::Increment));
	CHECK(hasAction(*sliderNode, AccessibleAction::Decrement));

	const AccessibleNode* listNode = widgetNode(tree, *list);
	REQUIRE(listNode != nullptr);
	CHECK(listNode->role == AccessibleRole::List);
	REQUIRE(listNode->children.size() == 3);
	CHECK(listNode->children[0].role == AccessibleRole::ListItem);
	CHECK(listNode->children[0].name == "Alpha");
	CHECK(listNode->children[1].ref == (AccessibleNodeRef { list.get(), 1, -1 }));
	CHECK(hasAccessibleState(listNode->children[1].states, AccessibleStateFlag::Selected));
	CHECK_FALSE(hasAccessibleState(listNode->children[0].states, AccessibleStateFlag::Selected));

	const AccessibleNode* groupNode = widgetNode(tree, *group);
	REQUIRE(groupNode != nullptr);
	CHECK(groupNode->role == AccessibleRole::GroupBox);
	CHECK(groupNode->name == "Options");

	const AccessibleNode* progressNode = widgetNode(tree, *progress);
	REQUIRE(progressNode != nullptr);
	CHECK(progressNode->role == AccessibleRole::ProgressBar);
	CHECK(progressNode->value == "50%");

	// 1 panel + 10 children + 3 list items.
	CHECK(flattenAccessibleTree(tree).size() == 14);

	// Toggling a check box is visible in the next snapshot, through activate().
	CHECK(check->activate());
	CHECK(hasAccessibleState(widgetNode(buildAccessibleTree(*panel), *check)->states,
		AccessibleStateFlag::Checked));

	// Hidden widgets and their subtrees are left out of the tree.
	label->setHidden(true);
	CHECK(widgetNode(buildAccessibleTree(*panel), *label) == nullptr);
	label->setHidden(false);

	// The name tables round-trip and the event kinds have names.
	AccessibleRole parsedRole = AccessibleRole::Unknown;
	CHECK(parseAccessibleRole(accessibleRoleName(AccessibleRole::GridCell), parsedRole));
	CHECK(parsedRole == AccessibleRole::GridCell);
	AccessibleAction parsedAction = AccessibleAction::Count;
	CHECK(parseAccessibleAction(accessibleActionName(AccessibleAction::Collapse), parsedAction));
	CHECK(parsedAction == AccessibleAction::Collapse);
	CHECK_FALSE(parseAccessibleRole("no-such-role", parsedRole));
	CHECK(std::string(accessibleStateName(AccessibleStateFlag::ReadOnly)) == "read-only");
	CHECK(std::string(accessibleEventKindName(AccessibleEventKind::Announcement)) == "announcement");
}

TEST_CASE("List, tree and grid rows are exposed as accessible item nodes", "[gui][access]")
{
	ListBox list;
	list.setItems({ "Alpha", "Beta", "Gamma" });
	list.setPosition(glm::fvec2(0.0f, 0.0f), glm::fvec2(200.0f, 120.0f));
	list.setCurrentIndex(1);
	const AccessibleNode listTree = buildAccessibleTree(list);
	CHECK(listTree.role == AccessibleRole::List);
	REQUIRE(listTree.children.size() == 3);
	CHECK(listTree.children[0].role == AccessibleRole::ListItem);
	CHECK(listTree.children[0].name == "Alpha");
	CHECK(listTree.children[1].ref == (AccessibleNodeRef { &list, 1, -1 }));
	CHECK(hasAccessibleState(listTree.children[1].states, AccessibleStateFlag::Selected));
	CHECK_FALSE(hasAccessibleState(listTree.children[0].states, AccessibleStateFlag::Selected));
	CHECK(hasAction(listTree.children[2], AccessibleAction::Activate));
	CHECK(listTree.children[0].bottomRight.x > listTree.children[0].topLeft.x);
	int activatedRow = -1;
	Elv::Util::ScopedConnection<int> activation(list.activated.connect([&activatedRow](int row) {
		activatedRow = row;
	}));
	CHECK(list.performAccessibleAction(AccessibleAction::Activate, 2));
	CHECK(activatedRow == 2);
	CHECK(list.currentIndex() == 2);
	CHECK_FALSE(list.performAccessibleAction(AccessibleAction::Activate, 9));

	TreeView tree;
	auto rootA = TreeNode::make("A");
	auto childA1 = TreeNode::make("A1");
	rootA->children.push_back(childA1);
	auto rootB = TreeNode::make("B");
	tree.setRoots({ rootA, rootB });
	tree.setPosition(glm::fvec2(0.0f, 0.0f), glm::fvec2(200.0f, 120.0f));
	AccessibleNode treeTree = buildAccessibleTree(tree);
	CHECK(treeTree.role == AccessibleRole::Tree);
	REQUIRE(treeTree.children.size() == 2);
	CHECK(treeTree.children[0].role == AccessibleRole::TreeItem);
	CHECK(hasAccessibleState(treeTree.children[0].states, AccessibleStateFlag::Collapsed));
	CHECK_FALSE(hasAccessibleState(treeTree.children[1].states, AccessibleStateFlag::Collapsed));
	tree.setExpanded(rootA.get(), true);
	treeTree = buildAccessibleTree(tree);
	REQUIRE(treeTree.children.size() == 3);
	CHECK(hasAccessibleState(treeTree.children[0].states, AccessibleStateFlag::Expanded));
	CHECK(treeTree.children[1].name == "A1");

	auto model = std::make_shared<EditableTable>(
		std::vector<std::vector<std::string>> { { "Alpha", "1" }, { "Beta", "2" } }, 2);
	Grid grid;
	grid.setPosition(glm::fvec2(0.0f, 0.0f), glm::fvec2(300.0f, 200.0f));
	grid.setModel(model);
	const AccessibleNode gridTree = buildAccessibleTree(grid);
	CHECK(gridTree.role == AccessibleRole::Grid);
	REQUIRE(gridTree.children.size() == 4);
	CHECK(gridTree.children[0].role == AccessibleRole::GridCell);
	CHECK(gridTree.children[0].ref == (AccessibleNodeRef { &grid, 0, 0 }));
	CHECK(gridTree.children[0].name == "Alpha");
	CHECK(gridTree.children[3].ref == (AccessibleNodeRef { &grid, 1, 1 }));
	CHECK(gridTree.children[3].name == "2");
	CHECK(hasAccessibleState(gridTree.children[0].states, AccessibleStateFlag::Editable));
	CHECK(grid.performAccessibleAction(AccessibleAction::Select, 1, 1));
	CHECK(grid.currentCell().row == 1);
	CHECK(grid.currentCell().column == 1);
	CHECK(grid.isCellSelected(1, 1));
	CHECK(hasAccessibleState(buildAccessibleTree(grid).children[3].states, AccessibleStateFlag::Selected));
	CHECK(grid.performAccessibleAction(AccessibleAction::Activate, 0, 1));
	CHECK(grid.isEditing());
	CHECK_FALSE(grid.performAccessibleAction(AccessibleAction::Select, 5, 0));
}

TEST_CASE("Focus and notifications stay in sync through an accessibility session", "[gui][access]")
{
	auto panel = std::make_shared<LayoutPanel>();
	panel->setPosition(glm::fvec2(0.0f, 0.0f), glm::fvec2(400.0f, 300.0f));
	auto first = std::make_shared<Button>();
	first->setCaptionText("First");
	auto second = std::make_shared<Button>();
	second->setCaptionText("Second");
	auto input = std::make_shared<TextInput>();
	input->setText("value");
	auto list = std::make_shared<ListBox>();
	list->setItems({ "Alpha", "Beta" });
	panel->addChild(first);
	panel->addChild(second);
	panel->addChild(input);
	panel->addChild(list);

	FocusRouter router;
	router.setRoots({ panel.get() });
	AccessibilitySession session(*panel, &router);
	std::vector<AccessibleEvent> events;
	Elv::Util::ScopedConnection<AccessibleEvent> link(session.event.connect(
		[&events](AccessibleEvent notification) { events.push_back(std::move(notification)); }));

	REQUIRE(router.focusNext());
	CHECK(router.focused() == first.get());
	REQUIRE(!events.empty());
	CHECK(events.back().kind == AccessibleEventKind::FocusChanged);
	CHECK(events.back().ref == (AccessibleNodeRef { first.get(), -1, -1 }));
	CHECK(events.back().text == "First");
	const AccessibleNode tree = session.snapshot();
	CHECK(hasAccessibleState(widgetNode(tree, *first)->states, AccessibleStateFlag::Focused));
	CHECK_FALSE(hasAccessibleState(widgetNode(tree, *second)->states, AccessibleStateFlag::Focused));

	// Keyboard traversal reaches exactly the nodes the tree marks Focusable.
	std::set<const Widget*> reachable;
	reachable.insert(router.focused());
	while (router.focusNext()) {
		if (!reachable.insert(router.focused()).second) {
			break;
		}
	}
	std::set<const Widget*> focusable;
	for (const AccessibleNode* node : flattenAccessibleTree(tree)) {
		if (hasAccessibleState(node->states, AccessibleStateFlag::Focusable)) {
			focusable.insert(node->ref.owner);
		}
	}
	CHECK(reachable == focusable);
	CHECK(focusable.size() == 4);

	// Requesting focus through the session goes through the router.
	CHECK(session.performAction(AccessibleNodeRef { second.get(), -1, -1 }, AccessibleAction::SetFocus));
	CHECK(router.focused() == second.get());
	CHECK(events.back().kind == AccessibleEventKind::FocusChanged);
	CHECK(events.back().text == "Second");

	// Selection, value, name and state notifications come out of the session.
	session.notifySelectionChanged(*list);
	CHECK(events.back().kind == AccessibleEventKind::SelectionChanged);
	CHECK(events.back().ref.owner == list.get());
	session.notifyValueChanged(*input);
	CHECK(events.back().kind == AccessibleEventKind::ValueChanged);
	CHECK(events.back().ref.owner == input.get());
	session.notifyNameChanged(*first);
	CHECK(events.back().kind == AccessibleEventKind::NameChanged);
	session.notifyStateChanged(*input);
	CHECK(events.back().kind == AccessibleEventKind::StateChanged);
	session.announce("Saved");
	CHECK(events.back().kind == AccessibleEventKind::Announcement);
	CHECK_FALSE(events.back().ref.isValid());
	CHECK(events.back().text == "Saved");

	// Focusing an item node focuses its owner and selects the row.
	CHECK(session.performAction(AccessibleNodeRef { list.get(), 1, -1 }, AccessibleAction::SetFocus));
	CHECK(router.focused() == list.get());
	CHECK(list->currentIndex() == 1);

	// Without a router, setFocus sets the Focused flag and notifies directly.
	AccessibilitySession standalone(*panel);
	Elv::Util::ScopedConnection<AccessibleEvent> standaloneLink(standalone.event.connect(
		[&events](AccessibleEvent notification) { events.push_back(std::move(notification)); }));
	events.clear();
	CHECK(standalone.setFocus(AccessibleNodeRef { first.get(), -1, -1 }));
	REQUIRE(!events.empty());
	CHECK(events.back().kind == AccessibleEventKind::FocusChanged);
	CHECK(events.back().ref.owner == first.get());
	CHECK(hasAccessibleState(widgetNode(standalone.snapshot(), *first)->states,
		AccessibleStateFlag::Focused));
}

TEST_CASE("Every action a control offers can be invoked through the session", "[gui][access]")
{
	auto panel = std::make_shared<LayoutPanel>();
	auto button = std::make_shared<Button>();
	button->setCaptionText("Save");
	int clicks = 0;
	Elv::Util::ScopedConnection<AbstractButton*> clickLink(
		button->clicked.connect([&clicks](AbstractButton*) { ++clicks; }));
	auto check = std::make_shared<CheckBox>();
	check->setCaptionText("Enabled");
	auto combo = std::make_shared<ComboBox>(std::vector<std::string> { "One", "Two" }, 0);
	auto slider = std::make_shared<Slider>();
	slider->setRange(0.0f, 10.0f, 1.0f);
	slider->setValue(3.0f);
	std::vector<float> sliderValues;
	Elv::Util::ScopedConnection<float> sliderLink(
		slider->valueChanged.connect([&sliderValues](float value) { sliderValues.push_back(value); }));
	auto list = std::make_shared<ListBox>();
	list->setItems({ "Alpha", "Beta" });
	auto model = std::make_shared<EditableTable>(
		std::vector<std::vector<std::string>> { { "Alpha", "1" }, { "Beta", "2" } }, 2);
	auto grid = std::make_shared<Grid>();
	grid->setPosition(glm::fvec2(0.0f, 0.0f), glm::fvec2(300.0f, 200.0f));
	grid->setModel(model);
	for (const std::shared_ptr<Widget>& child : { std::static_pointer_cast<Widget>(button),
			 std::static_pointer_cast<Widget>(check), std::static_pointer_cast<Widget>(combo),
			 std::static_pointer_cast<Widget>(slider), std::static_pointer_cast<Widget>(list),
			 std::static_pointer_cast<Widget>(grid) }) {
		panel->addChild(child);
	}

	AccessibilitySession session(*panel);
	const AccessibleNode tree = session.snapshot();
	std::size_t invoked = 0;
	for (const AccessibleNode* node : flattenAccessibleTree(tree)) {
		for (AccessibleAction action : node->actions) {
			INFO(accessibleRoleName(node->role) << " / " << accessibleActionName(action));
			CHECK(session.performAction(node->ref, action));
			++invoked;
		}
	}
	CHECK(invoked >= 12);
	CHECK(clicks == 1);
	CHECK(check->isChecked());
	REQUIRE(sliderValues.size() == 2);
	CHECK(sliderValues[0] == 4.0f);
	CHECK(sliderValues[1] == 3.0f);
	CHECK(list->currentIndex() == 1);
	CHECK(grid->currentCell().row == 1);
	CHECK(grid->currentCell().column == 1);
	CHECK(grid->isEditing());
}

TEST_CASE("A dialog takes focus while open and restores it on close", "[gui][access]")
{
	auto background = std::make_shared<Button>();
	background->setCaptionText("Background");
	background->setPosition(glm::fvec2(0.0f, 0.0f), glm::fvec2(120.0f, 40.0f));
	Dialog dialog("Confirm", "Save changes?");
	REQUIRE(dialog.addButton("OK", Dialog::Accepted) == 0);
	REQUIRE(dialog.addButton("Cancel", Dialog::Rejected) == 1);
	dialog.setPosition(glm::fvec2(20.0f, 20.0f), glm::fvec2(320.0f, 160.0f));

	FocusRouter router;
	dialog.setFocusRouter(&router);
	router.setRoots({ background.get(), &dialog });
	REQUIRE(router.setFocus(background.get()));
	AccessibilitySession session(dialog, &router);
	std::vector<AccessibleEvent> events;
	Elv::Util::ScopedConnection<AccessibleEvent> link(session.event.connect(
		[&events](AccessibleEvent notification) { events.push_back(std::move(notification)); }));

	CHECK_FALSE(dialog.isOpen());
	const AccessibleNode closed = session.snapshot();
	REQUIRE(closed.role == AccessibleRole::Dialog);
	CHECK_FALSE(hasAccessibleState(closed.states, AccessibleStateFlag::Modal));

	dialog.open();
	CHECK(dialog.isOpen());
	REQUIRE(router.focused() == dialog.button(0));
	REQUIRE(!events.empty());
	CHECK(events.back().kind == AccessibleEventKind::FocusChanged);
	CHECK(events.back().ref.owner == dialog.button(0));
	CHECK(events.back().text == "OK");
	const AccessibleNode opened = session.snapshot();
	CHECK(opened.name == "Confirm");
	CHECK(opened.description == "Save changes?");
	CHECK(hasAccessibleState(opened.states, AccessibleStateFlag::Modal));
	REQUIRE(opened.children.size() == 2);
	CHECK(opened.children[0].name == "OK");
	CHECK(opened.children[1].name == "Cancel");

	dialog.close();
	CHECK_FALSE(dialog.isOpen());
	CHECK(router.focused() == background.get());
	CHECK(events.back().kind == AccessibleEventKind::FocusChanged);
	CHECK(events.back().ref.owner == background.get());
	CHECK_FALSE(hasAccessibleState(session.snapshot().states, AccessibleStateFlag::Modal));

	// Closing through a button's click restores the same previous focus.
	dialog.open();
	REQUIRE(router.focused() == dialog.button(0));
	dialog.button(1)->activate();
	CHECK_FALSE(dialog.isOpen());
	CHECK(router.focused() == background.get());
}

TEST_CASE("Accessible action and role names are stable identifiers", "[gui][access]")
{
	CHECK(std::string(accessibleRoleName(AccessibleRole::Unknown)) == "unknown");
	CHECK(std::string(accessibleActionName(AccessibleAction::SetFocus)) == "set-focus");
	CHECK(std::string(accessibleEventKindName(AccessibleEventKind::FocusChanged)) == "focus-changed");
	AccessibleAction parsed = AccessibleAction::Count;
	CHECK(parseAccessibleAction("increment", parsed));
	CHECK(parsed == AccessibleAction::Increment);
	CHECK(parseAccessibleAction("decrement", parsed));
	CHECK(parsed == AccessibleAction::Decrement);
	CHECK_FALSE(parseAccessibleAction("jump", parsed));
}

