/**
 * @file EditorRuntimeTests.cpp
 * @brief Editor and runtime contract tests: accessibility roles, AT-SPI model, validation sources,
 *        rich text, dispatcher/timers/context, property transactions, manifests, legacy pipeline state.
 */
#include <catch2/catch_approx.hpp>
#include <stop_token>
#include <Elvavena/Util/Core/ElvStringUtil.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Elvavena/Io/ElvPackageLinker.hpp>
#include <Elvavena/Io/ElvPackageManifest.hpp>
#include <Elvavena/Io/ElvVersionedArchive.hpp>
#include <Euphemy/Io/EuphMemoryDevice.hpp>
#include <Lotte/Gui/Access/LteAccessible.hpp>
#include <Lotte/Gui/Controls/LteAssetPicker.hpp>
#include <Lotte/Gui/Controls/LteAutoComplete.hpp>
#include <Lotte/Gui/Controls/LteButton.hpp>
#include <Lotte/Gui/Controls/LteCheckedListBox.hpp>
#include <Lotte/Gui/Controls/LteComboBox.hpp>
#include <Lotte/Gui/Controls/LteErrorProvider.hpp>
#include <Lotte/Gui/Controls/LteGrid.hpp>
#include <Lotte/Gui/Controls/LteListView.hpp>
#include <Lotte/Gui/Controls/LteMenu.hpp>
#include <Lotte/Gui/Controls/LtePropertyGrid.hpp>
#include <Lotte/Gui/Controls/LteScrollArea.hpp>
#include <Lotte/Gui/Controls/LteScrollBar.hpp>
#include <Lotte/Gui/Controls/LteSpinBox.hpp>
#include <Lotte/Gui/Controls/LteSplitter.hpp>
#include <Lotte/Gui/Controls/LteTabber.hpp>
#include <Lotte/Gui/Controls/LteTextInput.hpp>
#include <Lotte/Gui/Controls/LteTreeView.hpp>
#include <Lotte/Gui/Core/LteApplicationContext.hpp>
#include <Lotte/Gui/Core/LteDataObject.hpp>
#include <Lotte/Gui/Core/LteDragDrop.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Lotte/Gui/Core/LteLabelEdit.hpp>
#include <Lotte/Gui/Core/LteMessageFilter.hpp>
#include <Lotte/Gui/Core/LtePropertyTransaction.hpp>
#include <Lotte/Gui/Core/LteTimer.hpp>
#include <Lotte/Gui/Core/LteUiDispatcher.hpp>
#include <Lotte/Gui/Core/LteValidation.hpp>
#include <Lotte/GFX/LteDecalMeshPass.hpp>
#include <Lotte/GFX/LteDeferredDetail.hpp>
#include <Lotte/GFX/LteTessellationPass.hpp>
#include <Lotte/Material/LteDetail.hpp>
#include <Lotte/Material/LteMaterialModel.hpp>
#include <Lotte/Material/LteSurfaceScript.hpp>
#include <Lotte/Text/LteRichText.hpp>
#include <Sepha/Access/SphAtSpi.hpp>
#include <Sepha/Access/SphAtSpiDbus.hpp>
#include <Sepha/Platform/SphLinuxPlatformServices.hpp>
#include <Sepha/Platform/SphClipboard.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <future>
#include <stdexcept>
#include <string>
#include <sstream>
#include <thread>
#include <vector>

namespace {

using namespace Lotte::Gui;

class Recorder : public GuiRenderer {
public:
	std::vector<ColouredQuad> quads;
	void render(const ColouredQuad& target) override { quads.push_back(target); }
	void render(const GradientQuad&) override {}
	void render(const ColouredTriangle&) override {}
	void render(const GradientTriangle&) override {}
	void render(const ColouredLine&) override {}
	void render(const GradientLine&) override {}
	void render(const TexturedQuad&) override {}
	void render(const ColouredTexturedQuad&) override {}
	void render(const GradientTexturedQuad&) override {}
	void flush() override {}
};

KeyEvent makeKey(KeyCode code, char32_t character = 0)
{
	KeyEvent event;
	event.code = code;
	event.character = character;
	event.pressed = true;
	return event;
}

} // namespace

TEST_CASE("Remaining controls expose accessibility roles and item actions", "[gui][access][roles]")
{
	REQUIRE(std::string_view(accessibleRoleName(AccessibleRole::ScrollBar)) == "scroll-bar");
	REQUIRE(std::string_view(accessibleRoleName(AccessibleRole::Splitter)) == "splitter");
	REQUIRE(std::string_view(accessibleRoleName(AccessibleRole::TabList)) == "tab-list");

	Menu menu;
	menu.addItem("Open");
	menu.addSeparator();
	menu.addItem(MenuItem::makeCheck("Grid", true));
	Menu* menuPtr = &menu;
	int triggered = -1;
	menu.triggered.connect([&triggered](Menu*, int index) { triggered = index; });
	std::vector<AccessibleNode> children;
	menu.appendAccessibleChildren(children);
	REQUIRE(children.size() == 2u);
	CHECK(children[0].role == AccessibleRole::MenuItem);
	CHECK(children[0].name == "Open");
	CHECK(children[0].ref.row == 0);
	CHECK(children[1].ref.row == 2);
	CHECK(children[1].name == "Grid");
	CHECK(hasAccessibleState(children[1].states, AccessibleStateFlag::Checked));
	CHECK(menu.accessibleRole() == AccessibleRole::Menu);
	CHECK(menu.performAccessibleAction(AccessibleAction::Activate, 0));
	CHECK(triggered == 0);
	CHECK(menu.performAccessibleAction(AccessibleAction::Toggle, 2));
	CHECK_FALSE(menu.item(2)->checked);
	CHECK(menuPtr->performAccessibleAction(AccessibleAction::Select, 0));
	CHECK(menu.currentIndex() == 0);

	MenuBar bar;
	bar.addMenu("File", std::make_shared<Menu>());
	bar.addMenu("View", std::make_shared<Menu>());
	std::vector<AccessibleNode> titles;
	bar.appendAccessibleChildren(titles);
	REQUIRE(titles.size() == 2u);
	CHECK(titles[0].role == AccessibleRole::Menu);
	CHECK(titles[0].name == "File");
	CHECK(bar.accessibleRole() == AccessibleRole::MenuBar);

	Tabber tabber;
	tabber.addTab("One");
	tabber.addTab("Two");
	tabber.setCurrentIndex(1);
	CHECK(tabber.accessibleRole() == AccessibleRole::TabList);
	CHECK(tabber.accessibleInfo().value == "Two");

	Splitter splitter;
	splitter.setPosition(glm::fvec2(0.0f), glm::fvec2(200.0f, 100.0f));
	splitter.setSplitRatio(0.5f);
	CHECK(splitter.accessibleRole() == AccessibleRole::Splitter);
	CHECK(splitter.accessibleInfo().value == "0.50");
	const float before = splitter.splitPosition();
	CHECK(splitter.performAccessibleAction(AccessibleAction::Increment));
	CHECK(splitter.splitPosition() > before);
	CHECK(splitter.performAccessibleAction(AccessibleAction::Decrement));
	CHECK(splitter.splitPosition() == Catch::Approx(before));

	ScrollBar barWidget(SliderOrientation::Vertical);
	CHECK(barWidget.accessibleRole() == AccessibleRole::ScrollBar);

	SpinBox spin;
	spin.setValue(5.0);
	CHECK(spin.accessibleRole() == AccessibleRole::TextInput);
	CHECK(spin.accessibleInfo().value == "5.000000");
	CHECK(spin.performAccessibleAction(AccessibleAction::Increment));
	CHECK(spin.value() == Catch::Approx(6.0));

	ScrollArea area;
	CHECK(area.accessibleRole() == AccessibleRole::Panel);

	CheckedListBox list;
	list.setItems({ "A", "B" });
	CHECK(hasAccessibleState(list.accessibleItemStates(0), AccessibleStateFlag::Checkable));
	CHECK_FALSE(hasAccessibleState(list.accessibleItemStates(0), AccessibleStateFlag::Checked));
	CHECK(list.performAccessibleAction(AccessibleAction::Toggle, 0));
	CHECK(list.checkState(0) == CheckState::Checked);
	CHECK(hasAccessibleState(list.accessibleItemStates(0), AccessibleStateFlag::Checked));
}

TEST_CASE("AT-SPI model maps roles, states, trees and actions", "[sepha][atspi]")
{
	using namespace Sph;
	CHECK(std::string_view(atSpiRoleName(AtSpiRole::PushButton)) == "push button");
	CHECK(atSpiRoleId(AtSpiRole::PushButton) == 43u);
	CHECK(atSpiRoleId(AtSpiRole::PageTabList) == 38u);
	CHECK(std::string_view(atSpiStateName(AtSpiState::Enabled)) == "enabled");
	CHECK(atSpiStateBit(AtSpiState::Enabled) == (std::uint64_t { 1 } << 8));
	CHECK(atSpiObjectPath(0) == "/org/a11y/atspi/accessible/root");
	CHECK(atSpiObjectPath(7) == "/org/a11y/atspi/accessible/7");

	AtSpiNode root;
	root.id = 1;
	root.role = AtSpiRole::Window;
	root.name = "Main";
	root.children = { 2 };
	AtSpiNode button;
	button.id = 2;
	button.parent = 1;
	button.role = AtSpiRole::PushButton;
	button.name = "OK";
	button.states = atSpiStateBit(AtSpiState::Enabled) | atSpiStateBit(AtSpiState::Focusable);
	button.actions = { "click" };
	button.value = "1";
	AtSpiTree tree;
	tree.root = 1;
	tree.nodes = { root, button };
	CHECK(validateAtSpiTree(tree));

	AtSpiTree broken = tree;
	broken.nodes[1].parent = 99;
	std::string error;
	CHECK_FALSE(validateAtSpiTree(broken, &error));
	CHECK_FALSE(error.empty());

	RecordingAtSpiTransport transport;
	AtSpiServer server(transport);
	REQUIRE(server.connect(error));
	REQUIRE(server.publish(tree, &error));
	CHECK(server.childCount(1) == 1u);
	REQUIRE(server.childAt(1, 0) != nullptr);
	CHECK(server.childAt(1, 0)->id == 2u);
	CHECK(server.roleOf(2) == 43u);
	CHECK(server.statesOf(2) == button.states);
	const std::vector<std::string> interfaces = server.interfacesOf(2);
	CHECK(std::find(interfaces.begin(), interfaces.end(), AtSpiActionInterface) != interfaces.end());
	CHECK(std::find(interfaces.begin(), interfaces.end(), AtSpiValueInterface) != interfaces.end());
	std::uint64_t acted = 0;
	server.setActionHandler([&acted](std::uint64_t id, std::string_view action) {
		acted = id;
		return action == "click";
	});
	CHECK(server.doAction(2, 0));
	CHECK(acted == 2u);
	REQUIRE(transport.events().size() == 1u);
	CHECK(transport.events()[0].kind == AtSpiEvent::Kind::NodeChanged);
	CHECK(transport.events()[0].detail == "click");
	CHECK_FALSE(server.doAction(2, 5));
	CHECK(transport.publishCount() == 1u);
	CHECK(transport.published().root == 1u);
}

TEST_CASE("AutoComplete history/file sources, editable combo, error blink, grid decoration and rules",
  "[gui][validation][a2]")
{
	TextInput field;
	AutoComplete complete(field);
	complete.setMode(AutoCompleteMode::SuggestAppend);
	complete.setSource(AutoCompleteSource::History);
	complete.recordHistory("Alpha");
	complete.recordHistory("Alps");
	complete.recordHistory("Alpha");
	REQUIRE(complete.history().size() == 2u);
	CHECK(complete.history()[0] == "Alpha");
	CHECK(complete.complete("Al") == std::vector<std::string> { "Alpha", "Alps" });
	complete.setHistoryLimit(1u);
	CHECK(complete.history().size() == 1u);
	complete.setSource(AutoCompleteSource::FileSystem);
	complete.setFileSystemSource("", { ".png" });
	complete.setDirectoryLister([](std::string_view directory) {
const std::string prefix(directory);
		return std::vector<std::string> { prefix + "a.png", prefix + "b.txt", prefix + "c.png" };
	});
	CHECK(complete.complete("assets/") == std::vector<std::string> { "assets/a.png", "assets/c.png" });
	CHECK(std::string_view(autoCompleteSourceName(AutoCompleteSource::History)) == "history");

	ComboBox combo({ "One", "Two" });
	combo.setCurrentIndex(0);
	CHECK_FALSE(combo.isEditable());
	combo.setEditable(true);
	combo.setMode(ComboBoxMode::DropDown);
	CHECK(combo.isEditable());
	CHECK(combo.text() == "One");
	combo.keyPress(makeKey(KeyCode::Unknown, 'a'));
	CHECK(combo.text() == "Onea");
	combo.setText("Custom");
	CHECK(combo.text() == "Custom");
	std::string committed;
	combo.textCommitted.connect([&committed](ComboBox*, const std::string& value) { committed = value; });
	CHECK(combo.keyPress(makeKey(KeyCode::Enter)));
	CHECK(committed == "Custom");
	combo.setCurrentIndex(1);
	CHECK(combo.text() == "Two");

	Button errorField;
	ErrorProvider provider;
	provider.setError(errorField, "bad value");
	provider.setBlinkInterval(0.5);
	CHECK(provider.iconVisible());
	provider.advance(0.6);
	CHECK_FALSE(provider.iconVisible());
	provider.advance(0.5);
	CHECK(provider.iconVisible());
	provider.setBlinkInterval(0.0);
	CHECK(provider.iconVisible());

	Grid grid;
	GridDecoration decoration;
	decoration.error = true;
	decoration.tooltip = "bad cell";
	grid.setCellDecoration(0, 1, decoration);
	REQUIRE(grid.decorationAt(0, 1).has_value());
	CHECK(grid.decorationAt(0, 1)->error);
	CHECK(grid.decorationAt(0, 1)->tooltip == "bad cell");
	grid.setDecorationProvider([](int row, int column) -> std::optional<GridDecoration> {
		if (row == 2 && column == 2) {
			GridDecoration provided;
			provided.hasForeground = true;
			return provided;
		}
		return std::nullopt;
	});
	REQUIRE(grid.decorationAt(2, 2).has_value());
	CHECK(grid.decorationAt(2, 2)->hasForeground);
	grid.clearCellDecorations();
	CHECK_FALSE(grid.decorationAt(0, 1).has_value());

	const std::optional<ValidationRule> pattern = regexRule("^[a-z]+$", "lowercase only", true);
	REQUIRE(pattern.has_value());
	CHECK((*pattern)("").valid);
	CHECK((*pattern)("abc").valid);
	CHECK_FALSE((*pattern)("ABC").valid);
	std::string regexError;
	CHECK_FALSE(regexRule("[", "bad", true, &regexError).has_value());
	CHECK_FALSE(regexError.empty());
	ValidationRuleRegistry registry;
	REQUIRE(registry.registerRule("even", [](std::string_view text) {
return text.size() % 2 == 0 ? ValidationResult::ok() : ValidationResult::failed("odd");
	}));
	CHECK_FALSE(registry.registerRule("even", [](std::string_view) { return ValidationResult::ok(); }));
	CHECK(registry.ruleIds() == std::vector<std::string> { "even" });
	const ValidationRule scripted = scriptRule("even", registry, "must be even");
	CHECK(scripted("ab").valid);
	CHECK_FALSE(scripted("abc").valid);
	CHECK(scripted("abc").message == "odd");
	const ValidationRule missing = scriptRule("missing", registry, "no such rule");
	CHECK_FALSE(missing("x").valid);
	CHECK(missing("x").message == "no such rule");
}

TEST_CASE("Clipboard backend, rich text document and drag image work together", "[gui][richtext][a3]")
{
	using namespace Lotte::Text;
	MemoryClipboardBackend backend;
	TextInput field;
	field.setClipboard(clipboardFor(backend));
	field.setRichText(true);
	TextAttributes bold;
	bold.bold = true;
	field.setRichTextAttributes(bold);
	field.setText("Bold");
	field.selectAll();
	field.copySelection();
	CHECK(backend.writes() == 1);
	CHECK(backend.contents().hasFormat(DataFormats::Mml));
	std::string mml;
	REQUIRE(backend.contents().text(DataFormats::Mml, &mml));
	CHECK(mml.find("[b]") != std::string::npos);
	TextInput pasteField;
	pasteField.setClipboard(clipboardFor(backend));
	pasteField.setRichText(true);
	pasteField.pasteFromClipboard();
	CHECK(pasteField.text() == "Bold");
	CHECK(backend.reads() == 1);

	RichTextDocument document;
	document.append(U"Hello");
	document.append(U" bold", bold);
	CHECK(document.plainText() == "Hello bold");
	CHECK(document.runs().size() == 2u);
	CHECK(document.toMml() == "Hello[b] bold[/b]");
	RichTextDocument parsed;
	parsed.setMml(document.toMml());
	CHECK(parsed.plainText() == "Hello bold");
	CHECK(parsed.runs().size() == 2u);
	CHECK(parsed.runs()[1].attributes.bold);
	REQUIRE(parsed.insertAt(5, U"!"));
	CHECK(parsed.plainText() == "Hello! bold");
	CHECK(parsed.runs().size() == 2u);
	CHECK(parsed.runs()[0].text == U"Hello!");
	REQUIRE(parsed.eraseRange(0, 5));
	CHECK(parsed.plainText() == "! bold");
	CHECK_FALSE(parsed.eraseRange(20, 2));

	Button source;
	DragDropManager manager;
	REQUIRE(manager.beginDrag(source, DataObject {}, static_cast<DropEffects>(DropEffect::Copy)));
	CHECK_FALSE(manager.hasDragImage());
	DragImage image;
	image.size = glm::fvec2(40.0f, 20.0f);
	image.tint = glm::fvec4(1.0f, 0.0f, 0.0f, 1.0f);
	manager.setDragImage(image);
	REQUIRE(manager.hasDragImage());
	Recorder renderer;
	manager.paintDragImage(renderer, glm::fvec2(100.0f, 100.0f));
	REQUIRE(renderer.quads.size() == 1u);
	CHECK(renderer.quads[0].topLeft == glm::fvec2(100.0f, 100.0f));
	CHECK(renderer.quads[0].bottomRight == glm::fvec2(140.0f, 120.0f));
	CHECK(renderer.quads[0].colour.r == Catch::Approx(1.0f));

	using namespace Sph;
	NullClipboard clipboard;
	ClipboardPayload payload;
	payload.setText("hello");
	payload.setBytes(ClipboardFormatPng, { 1u, 2u, 3u });
	REQUIRE(clipboard.write(payload));
	CHECK(clipboard.writes() == 1);
	CHECK(clipboard.read().text() == "hello");
	CHECK(clipboard.read().bytes(ClipboardFormatPng).size() == 3u);
	CHECK(clipboard.contents().hasFormat(ClipboardFormatText));
}

TEST_CASE("Dispatcher futures, timers, application context and global message hooks",
  "[gui][async][timer][idle][hooks]")
{
	UiDispatcher dispatcher;
	std::future<int> inlineFuture = dispatcher.invokeAsync([] { return 21 * 2; });
	CHECK(inlineFuture.get() == 42);
	std::future<int> throwing = dispatcher.invokeAsync([]() -> int { throw std::runtime_error("boom"); });
	CHECK_THROWS_AS(throwing.get(), std::runtime_error);
	std::stop_source cancelledSource;
	cancelledSource.request_stop();
	CHECK(cancelledSource.stop_requested());
	std::future<int> cancelled = dispatcher.invokeAsync([] { return 1; }, cancelledSource.get_token());
	CHECK_THROWS_AS(cancelled.get(), TaskCancelled);
	dispatcher.setOwnerThread(std::this_thread::get_id());
	std::future<int> posted;
	std::thread worker([&dispatcher, &posted] { posted = dispatcher.invokeAsync([] { return 7; }); });
	worker.join();
	dispatcher.drain();
	CHECK(posted.get() == 7);

	TimerQueue timers;
	std::vector<std::string> fired;
	timers.postRepeating(0.5, [&fired] { fired.push_back("repeat"); });
	const TimerHandle once = timers.postOnce(1.0, [&fired] { fired.push_back("once"); });
	CHECK(timers.pending() == 2u);
	CHECK(timers.advance(0.5) == 1u);
	CHECK(fired == std::vector<std::string> { "repeat" });
	CHECK(timers.advance(0.5) == 2u);
	CHECK(fired == std::vector<std::string> { "repeat", "repeat", "once" });
	CHECK_FALSE(timers.cancel(once));
	CHECK(timers.advance(0.5) == 1u);
	CHECK(timers.pending() == 1u);
	CHECK_FALSE(timers.advance(-1.0));
	timers.clear();
	CHECK(timers.pending() == 0u);

	ApplicationContext context;
	std::vector<int> order;
	context.postIdle([&order] { order.push_back(1); }, 1);
	context.postIdle([&order] { order.push_back(2); }, 5);
	CHECK(context.runIdle() == 2u);
	CHECK(order == std::vector<int> { 2, 1 });
	CHECK(context.idlePending() == 0u);
	int exits = 0;
	context.onExit([&exits] { ++exits; });
	CHECK(context.requestExit(4));
	CHECK(context.exitCode() == 4);
	CHECK_FALSE(context.requestExit(9));
	CHECK(exits == 1);
	ApplicationContext loopContext;
	int frames = 0;
	const int loopCode = loopContext.run([&loopContext, &frames] {
		++frames;
		if (frames == 2)
			loopContext.requestExit(3);
		return true;
	});
	CHECK(loopCode == 3);
	CHECK(frames == 2);
	CHECK(loopContext.isExiting());

	MessageFilterChain chain;
	const std::size_t filterId = chain.add([](const HostMessage& message) {
		return message.kind == MessageKind::Close;
	});
	REQUIRE(filterId != 0u);
	std::vector<bool> verdicts;
	const std::size_t hookId = chain.addGlobalHook([&verdicts](const HostMessage&, bool consumed) {
		verdicts.push_back(consumed);
	});
	REQUIRE(hookId != 0u);
	HostMessage close;
	close.kind = MessageKind::Close;
	CHECK(chain.filter(close));
	HostMessage key;
	key.kind = MessageKind::Key;
	CHECK_FALSE(chain.filter(key));
	CHECK(verdicts == std::vector<bool> { true, false });
	CHECK(chain.removeGlobalHook(hookId));
	CHECK(chain.globalHookCount() == 0u);
	CHECK_FALSE(chain.removeGlobalHook(hookId));
}

TEST_CASE("Label edit caret moves, views edit on double click and search folds case",
  "[gui][label][a5]")
{
	LabelEditState state;
	REQUIRE(state.begin(0, "ab"));
	CHECK(state.caret == 2u);
	state.key(makeKey(KeyCode::Left));
	CHECK(state.caret == 1u);
	state.key(makeKey(KeyCode::Unknown, 'X'));
	CHECK(state.buffer == "aXb");
	CHECK(state.caret == 2u);
	state.key(makeKey(KeyCode::Backspace));
	CHECK(state.buffer == "ab");
	CHECK(state.caret == 1u);
	state.key(makeKey(KeyCode::Delete));
	CHECK(state.buffer == "a");
	state.key(makeKey(KeyCode::Home));
	CHECK(state.caret == 0u);
	state.key(makeKey(KeyCode::End));
	CHECK(state.caret == 1u);
	state.cancel();
	CHECK_FALSE(state.editing);

	ListView view;
	ListViewColumn column;
	column.caption = "Name";
	column.width = 0.0f;
	view.setColumns({ column });
	view.setRows({ { "Alpha" }, { "Beta" }, { "Gamma" } });
	view.setPosition(glm::fvec2(0.0f), glm::fvec2(200.0f, 200.0f));
	view.setLabelEditable(true);
	view.setCurrentIndex(0);
	CHECK(view.keyPress(makeKey(KeyCode::Unknown, 'g')));
	CHECK(view.currentIndex() == 2);
	glm::fvec2 topLeft;
	glm::fvec2 bottomRight;
	view.rowRect(2, topLeft, bottomRight);
	CHECK(view.onClick(glm::fvec2(topLeft.x + 8.0f, topLeft.y + 4.0f), 0, 1, 2));
	CHECK(view.isEditingLabel());
	view.cancelLabelEdit();

	TreeView tree;
	ListBoxStyle style;
	style.frameWidth = 0.0f;
	style.contentPadding = glm::fvec2(0.0f);
	style.itemHeight = 26.0f;
	style.scrollIndicator = 0.0f;
	tree.setListBoxStyle(style);
	tree.setPosition(glm::fvec2(0.0f), glm::fvec2(300.0f, 200.0f));
	auto rootA = TreeNode::make("Alpha");
	auto rootB = TreeNode::make("Beta");
	tree.setRoots({ rootA, rootB });
	tree.setLabelEditable(true);
	tree.setCurrentNode(rootA.get());
	CHECK(tree.keyPress(makeKey(KeyCode::Unknown, 'b')));
	CHECK(tree.currentNode() == rootB.get());
}

namespace {

struct TransactionFixture {
	int count = 3;
	bool flag = false;
	std::string name = "read only";
	Lotte::Gui::PropertyModel model;

	TransactionFixture()
	{
		using namespace Lotte::Gui;
		PropertyDescriptor countD;
		countD.name = "count";
		countD.category = "General";
		countD.type = PropertyType::Int;
		countD.getter = [this]() -> PropertyValue { return std::int64_t(count); };
		countD.setter = [this](const PropertyValue& value) {
			const auto* typed = std::get_if<std::int64_t>(&value);
			if (typed == nullptr)
				return false;
			count = int(*typed);
			return true;
		};
		model.addProperty(std::move(countD));
		PropertyDescriptor flagD;
		flagD.name = "flag";
		flagD.category = "Render";
		flagD.type = PropertyType::Bool;
		flagD.getter = [this]() -> PropertyValue { return flag; };
		flagD.setter = [this](const PropertyValue& value) {
			const auto* typed = std::get_if<bool>(&value);
			if (typed == nullptr)
				return false;
			flag = *typed;
			return true;
		};
		model.addProperty(std::move(flagD));
		PropertyDescriptor nameD;
		nameD.name = "name";
		nameD.category = "General";
		nameD.type = PropertyType::String;
		nameD.getter = [this]() -> PropertyValue { return name; };
		model.addProperty(std::move(nameD));
	}
};

} // namespace

TEST_CASE("Property transactions undo, redo and rollback grouped writes", "[gui][property][undo]")
{
	TransactionFixture fixture;
	PropertyTransaction transaction(fixture.model);
	REQUIRE(transaction.setValue(0, std::int64_t { 5 }));
	CHECK(fixture.count == 5);
	CHECK(transaction.canUndo());
	CHECK(transaction.undoCount() == 1u);
	CHECK(transaction.undo());
	CHECK(fixture.count == 3);
	CHECK(transaction.canRedo());
	CHECK(transaction.redo());
	CHECK(fixture.count == 5);
	CHECK(transaction.begin() == 1u);
	REQUIRE(transaction.setText(0, "6"));
	REQUIRE(transaction.setText(0, "7"));
	CHECK(fixture.count == 7);
	CHECK(transaction.rollback());
	CHECK(fixture.count == 5);
	CHECK(transaction.undoCount() == 1u);
	CHECK_FALSE(transaction.redo());
	CHECK_FALSE(transaction.setText(0, "not a number"));
	CHECK(transaction.setValue(1, true));
	CHECK(fixture.flag);
	CHECK_FALSE(transaction.setValue(2, std::string("blocked")));
}

TEST_CASE("Property grid shows categories, paints caption/value and edits through a transaction",
  "[gui][property][grid]")
{
	TransactionFixture fixture;
	PropertyGrid grid;
	grid.setModel(&fixture.model);
	CHECK(grid.itemCount() == 3u);
	grid.setShowCategories(true);
	CHECK(grid.showCategories());
	REQUIRE(grid.itemCount() == 5u);
	CHECK(grid.isCategoryRow(0));
	CHECK(grid.itemText(0) == "General");
	CHECK(grid.propertyAtRow(0) == -1);
	CHECK(grid.itemText(1) == "count: 3");
	CHECK(grid.itemText(2) == "name: read only");
	CHECK(grid.isCategoryRow(3));
	CHECK(grid.itemText(3) == "Render");
	CHECK(grid.itemText(4) == "flag: false");
	PropertyTransaction transaction(fixture.model);
	grid.setTransaction(&transaction);
	grid.setCurrentIndex(1);
	CHECK(grid.keyPress(makeKey(KeyCode::Enter)));
	CHECK(grid.isEditing());
	CHECK(grid.editText() == "3");
	grid.keyPress(makeKey(KeyCode::Unknown, '0'));
	CHECK(grid.editText() == "30");
	CHECK(grid.keyPress(makeKey(KeyCode::Enter)));
	CHECK(fixture.count == 30);
	CHECK(transaction.canUndo());
	CHECK(transaction.undo());
	CHECK(fixture.count == 3);
	grid.refresh();
	grid.setCurrentIndex(4);
	CHECK(grid.keyPress(makeKey(KeyCode::Space)));
	CHECK(fixture.flag);
	CHECK(transaction.undo());
	CHECK_FALSE(fixture.flag);
	std::vector<TextBlock> blocks;
	grid.setTextPainter([&blocks](const TextBlock& block, GuiRenderer&) { blocks.push_back(block); });
	ListBoxStyle style;
	style.frameWidth = 0.0f;
	style.contentPadding = glm::fvec2(0.0f);
	style.scrollIndicator = 0.0f;
	grid.setListBoxStyle(style);
	grid.setPosition(glm::fvec2(0.0f), glm::fvec2(240.0f, 200.0f));
	grid.refresh();
	Recorder renderer;
	grid.render(renderer);
	bool sawCaption = false;
	bool sawValue = false;
	for (const TextBlock& block : blocks) {
		if (block.text == "count")
			sawCaption = true;
		if (block.text == "3")
			sawValue = true;
	}
	CHECK(sawCaption);
	CHECK(sawValue);
}

TEST_CASE("Package manifests round-trip and resolve dependency-first orders", "[runtime][manifest]")
{
	using namespace Elv::Io;
	PackageManifest manifest;
	manifest.name = "game";
	manifest.version = PackageVersion { 1, 2, 3 };
	manifest.flags = 7u;
	PackageDependency dependency;
	dependency.name = "base";
	dependency.minimum = PackageVersion { 1, 0, 0 };
	dependency.maximum = PackageVersion { 1, 9, 0 };
	dependency.hasMaximum = true;
	manifest.dependencies.push_back(dependency);
	Euph::Io::MemoryDevice device(Elv::Io::Mode::WRITE);
	VersionedArchiveWriter writer(device, "game-package", 1);
	ManifestStatus writeStatus = ManifestStatus::BadArchive;
	REQUIRE(writePackageManifest(writer, manifest, &writeStatus));
	CHECK(writeStatus == ManifestStatus::Ok);
	REQUIRE(writer.finish());
	std::vector<std::byte> bytes;
	device.yield(bytes);
	Euph::Io::MemoryDevice readDevice(Elv::Io::Mode::READ, std::vector<std::byte>(bytes));
	VersionedArchiveReader reader(readDevice);
	REQUIRE(reader.open());
	ManifestStatus readStatus = ManifestStatus::BadArchive;
	const std::optional<PackageManifest> parsed = readPackageManifest(reader, &readStatus);
	REQUIRE(parsed.has_value());
	CHECK(readStatus == ManifestStatus::Ok);
	CHECK(parsed->name == "game");
	CHECK(parsed->version == PackageVersion { 1, 2, 3 });
	CHECK(parsed->flags == 7u);
	REQUIRE(parsed->dependencies.size() == 1u);
	CHECK(parsed->dependencies[0].name == "base");
	CHECK(parsed->dependencies[0].minimum == PackageVersion { 1, 0, 0 });
	CHECK(parsed->dependencies[0].hasMaximum);
	CHECK(versionInRange(PackageVersion { 1, 4, 0 }, parsed->dependencies[0]));
	CHECK_FALSE(versionInRange(PackageVersion { 2, 0, 0 }, parsed->dependencies[0]));
	CHECK(parsePackageVersion("1.2.3") == PackageVersion { 1, 2, 3 });
	CHECK_FALSE(parsePackageVersion("1.2").has_value());
	PackageLinker linker(reader);
	CHECK(linker.packageName() == "game-package");
	CHECK(linker.hasField("manifest.name", PackageManifestTag));
	CHECK(linker.fieldNames().size() >= 2u);
	REQUIRE(linker.manifest().has_value());
	CHECK(linker.manifest()->name == "game");
}

TEST_CASE("Package resolver orders dependencies and rejects missing, cycles and versions",
  "[runtime][packagelink]")
{
	using namespace Elv::Io;
	PackageResolver resolver;
	PackageManifest base;
	base.name = "base";
	base.version = PackageVersion { 1, 5, 0 };
	PackageManifest render;
	render.name = "render";
	render.version = PackageVersion { 1, 0, 0 };
	render.dependencies.push_back(PackageDependency { "base", PackageVersion { 1, 0, 0 },
PackageVersion {}, false });
	PackageManifest game;
	game.name = "game";
	game.version = PackageVersion { 1, 0, 0 };
	game.dependencies.push_back(PackageDependency { "render", PackageVersion { 1, 0, 0 },
PackageVersion {}, false });
	REQUIRE(resolver.addPackage(base));
	REQUIRE(resolver.addPackage(render));
	REQUIRE(resolver.addPackage(game));
	CHECK_FALSE(resolver.addPackage(game));
	std::vector<std::string> order;
	std::string error;
	REQUIRE(resolver.resolve("game", order, error));
	CHECK(order == std::vector<std::string> { "base", "render", "game" });
	REQUIRE(resolver.resolveAll(order, error));
	CHECK(order == std::vector<std::string> { "base", "render", "game" });
	PackageResolver missing;
	missing.addPackage(game);
	CHECK_FALSE(missing.resolve("game", order, error));
	CHECK(error.find("missing dependency") != std::string::npos);
	PackageResolver cycle;
	PackageManifest a;
	a.name = "a";
	a.dependencies.push_back(PackageDependency { "b", PackageVersion {}, PackageVersion {}, false });
	PackageManifest b;
	b.name = "b";
	b.dependencies.push_back(PackageDependency { "a", PackageVersion {}, PackageVersion {}, false });
	cycle.addPackage(a);
	cycle.addPackage(b);
	CHECK_FALSE(cycle.resolve("a", order, error));
	CHECK(error.find("cycle") != std::string::npos);
	PackageResolver incompatible;
	PackageManifest needsTwo;
	needsTwo.name = "needsTwo";
	needsTwo.dependencies.push_back(PackageDependency { "base", PackageVersion { 2, 0, 0 },
PackageVersion {}, false });
	incompatible.addPackage(base);
	incompatible.addPackage(needsTwo);
	CHECK_FALSE(incompatible.resolve("needsTwo", order, error));
	CHECK(error.find("outside the range") != std::string::npos);
}

TEST_CASE("Legacy material switches convert into pipeline-facing state", "[surface][legacy][pipeline]")
{
	using namespace Lotte::Material;
	MaterialDescription material;
	material.legacy.noMipmaps = true;
	material.legacy.tessSize = 32u;
	material.legacy.clampTime = true;
	material.legacy.autoSprite2 = true;
	material.legacy.entityMergable = true;
	material.legacy.projectionShadow = true;
	const LegacyPipelineState state = legacyPipelineStateFor(material);
	CHECK(state.noMipmaps);
	CHECK(state.tessSize == 32u);
	CHECK(state.clampAnimationTime);
	CHECK(state.billboard);
	CHECK(state.mergeEntities);
	CHECK(state.projectionShadow);
	CHECK_FALSE(state.noPicMip);
	SamplerDescription sampler;
	sampler.lodBias = -2.0f;
	const SamplerDescription legacy = legacySampler(sampler, material.legacy);
	CHECK(legacy.filtering == Kld::SamplerFiltering::LINEAR);
	CHECK(legacy.lodBias == 0.0f);
	LegacySurfaceOptions noPicMip;
	noPicMip.noPicMip = true;
	CHECK(legacySampler(sampler, noPicMip).filtering == Kld::SamplerFiltering::LINEAR_MIPMAP_LINEAR);
	CHECK(legacySampler(sampler, noPicMip).lodBias == 0.0f);
	CHECK(legacySampler(sampler, LegacySurfaceOptions {}).lodBias == -2.0f);
	CHECK(legacyAnimationTime(1.5f, material.legacy) == 1.0f);
	CHECK(legacyAnimationTime(0.25f, LegacySurfaceOptions {}) == 0.25f);
	CHECK(legacyTessellationLevel(material.legacy, 8.0f) == 32.0f);
	CHECK(legacyTessellationLevel(LegacySurfaceOptions {}, 8.0f) == 8.0f);
	CHECK(Lotte::Gfx::TessellationPass::tessellationLevelFor(material, 4.0f) == 32.0f);
}

TEST_CASE("Detail quality, macro layer and deferred detail resolve match the CPU formulas",
  "[detail][macro][deferred]")
{
	using namespace Lotte::Material;
	CHECK(detailQualityName(DetailQuality::Cheap) == "cheap");
	DetailQuality parsed = DetailQuality::Full;
	CHECK(parseDetailQuality("off", parsed));
	CHECK(parsed == DetailQuality::Off);
	CHECK_FALSE(parseDetailQuality("ultra", parsed));
	DetailSettings detail;
	detail.strength = 0.5f;
	CHECK(detailEnabled(detail));
	const glm::fvec3 base(1.0f, 0.8f, 0.6f);
	const glm::fvec3 black(0.0f);
	const glm::fvec3 white(1.0f);
	CHECK(blendDetail(base, black, detail).x == Catch::Approx(0.5f));
	CHECK(blendDetail(base, white, detail) == base);
	detail.quality = DetailQuality::Off;
	CHECK_FALSE(detailEnabled(detail));
	CHECK(detailEffectiveStrength(detail) == 0.0f);
	CHECK(blendDetail(base, black, detail) == base);
	detail.quality = DetailQuality::Cheap;
	CHECK(detailEnabled(detail));
	MacroSettings macro;
	macro.strength = 0.25f;
	macro.scale = 2.0f;
	CHECK(macroUv(glm::fvec2(0.5f, 0.25f), macro) == glm::fvec2(1.0f, 0.5f));
	CHECK(blendMacro(white, black, macro).x == Catch::Approx(0.75f));
	CHECK(blendMacro(base, white, macro) == base);

	Lotte::Gfx::DeferredSurface surface;
	surface.baseColour = white;
	surface.baseUv = glm::fvec2(0.25f, 0.5f);
	const Lotte::Gfx::DeferredDetailResult resolved = Lotte::Gfx::resolveDeferredDetail(
surface, black, detail, black, macro);
	CHECK(resolved.detailApplied);
	CHECK(resolved.macroApplied);
	CHECK(resolved.colour.x == Catch::Approx(0.5f * 0.75f));
	CHECK(Lotte::Gfx::deferredDetailContract().storesBaseUv);
	detail.quality = DetailQuality::Off;
	macro.strength = 0.0f;
	const Lotte::Gfx::DeferredDetailResult plain = Lotte::Gfx::resolveDeferredDetail(
surface, black, detail, black, macro);
	CHECK_FALSE(plain.detailApplied);
	CHECK_FALSE(plain.macroApplied);
	CHECK(plain.colour == white);

	const char* text = "textures/test/macro\n{\n\tdetail \"tex/d\" 4 0.75 cheap\n\tmacro \"tex/m\" 2 0.5\n}\n";
	std::istringstream input(text);
	std::vector<SurfaceScript> scripts;
	REQUIRE(parseSurfaceScripts(input, scripts));
	REQUIRE(scripts.size() == 1u);
	CHECK(scripts[0].detailQuality == DetailQuality::Cheap);
	CHECK(scripts[0].detailScale == Catch::Approx(4.0f));
	CHECK(scripts[0].detailStrength == Catch::Approx(0.75f));
	CHECK(scripts[0].macroScale == Catch::Approx(2.0f));
	CHECK(scripts[0].macroStrength == Catch::Approx(0.5f));
	CHECK(scripts[0].textures[static_cast<std::size_t>(TextureSlot::Macro)].isBound());
	CHECK(textureSlotName(TextureSlot::Macro) == "macro");
	const MaterialDescription material = toMaterial(scripts[0], 0u);
	CHECK(material.detail.quality == DetailQuality::Cheap);
	CHECK(material.macro.strength == Catch::Approx(0.5f));
	CHECK(material.macro.scale == Catch::Approx(2.0f));
	std::ostringstream output;
	writeSurfaceScripts(output, scripts);
	std::istringstream reread(output.str());
	std::vector<SurfaceScript> roundTrip;
	REQUIRE(parseSurfaceScripts(reread, roundTrip));
	REQUIRE(roundTrip.size() == 1u);
	CHECK(roundTrip[0].detailQuality == DetailQuality::Cheap);
	CHECK(roundTrip[0].macroStrength == Catch::Approx(0.5f));
	CHECK(roundTrip[0].detailScale == Catch::Approx(4.0f));
}

TEST_CASE("Asset picker filters entries and emits the chosen asset", "[gui][assetpicker]")
{
	AssetPicker picker;
	AssetEntry mesh;
	mesh.id = "meshes/wall";
	mesh.name = "Wall";
	mesh.type = "mesh";
	AssetEntry material;
	material.id = "materials/stone";
	material.name = "Stone";
	material.type = "material";
	AssetEntry texture;
	texture.id = "textures/brick";
	texture.name = "Brick";
	texture.type = "texture";
	picker.setEntries({ mesh, material, texture });
	CHECK(picker.itemCount() == 3u);
	CHECK(picker.itemText(2) == "Brick [texture]");
	picker.setFilter("MAT");
	CHECK(picker.visibleEntries().size() == 1u);
	CHECK(picker.itemCount() == 1u);
	picker.setCurrentIndex(0);
	REQUIRE(picker.currentAsset() != nullptr);
	CHECK(picker.currentAsset()->id == "materials/stone");
	std::string chosen;
	picker.assetChosen.connect([&chosen](const AssetEntry& entry) { chosen = entry.id; });
	CHECK(picker.keyPress(makeKey(KeyCode::Enter)));
	CHECK(chosen == "materials/stone");
	picker.setFilter("");
	CHECK(picker.itemCount() == 3u);
	picker.setCurrentIndex(-1);
	CHECK_FALSE(picker.chooseCurrent());
}

TEST_CASE("Mesh decal depth state defaults to test-on write-off", "[decals][mesh][depth]")
{
	Lotte::Gfx::DecalDepthState state;
	CHECK(state.testEnabled);
	CHECK_FALSE(state.writeEnabled);
	CHECK(state.compare == Kld::CompareOp::LessOrEqual);
	Lotte::Gfx::DecalDepthState other;
	CHECK(state == other);
	other.writeEnabled = true;
	CHECK_FALSE(state == other);
	other.compare = Kld::CompareOp::Less;
	CHECK_FALSE(state == other);
}

TEST_CASE("D-Bus AT-SPI transport reports missing bus and exposes paths", "[atspi][dbus]")
{
	using namespace Sph;
	CHECK(atSpiObjectPath(0) == "/org/a11y/atspi/accessible/root");
	CHECK(atSpiObjectPath(7) == "/org/a11y/atspi/accessible/7");
	if (dbusAtSpiSupported()) {
		setenv("AT_SPI_BUS_ADDRESS", "unix:path=/nonexistent/sph-atspi-test", 1);
		DbusAtSpiTransport transport;
		std::string error;
		CHECK_FALSE(transport.connect(error));
		CHECK_FALSE(transport.isConnected());
		CHECK_FALSE(error.empty());
		unsetenv("AT_SPI_BUS_ADDRESS");
	}
}

TEST_CASE("Linux platform services report monitors, power, tray and dialogs",
		  "[platform][linux]")
{
	using namespace Sph;
	LinuxPlatformServices services;
	const std::vector<MonitorInfo> monitors = services.monitors();
	CHECK_FALSE(monitors.empty());
	CHECK(monitors.front().size.width > 0);
	const PowerStatus power = services.powerStatus();
	CHECK(power.source != PowerSource::Unknown);
	TrayItem item;
	item.id = "sph-test";
	item.tooltip = "Test";
	services.updateTrayItem(item);
	CHECK(services.trayItems().size() == 1u);
	CHECK(services.removeTrayItem("sph-test"));
	CHECK_FALSE(services.removeTrayItem("sph-test"));
	bool called = false;
	services.setDialogHandler([&called](const NativeDialogRequest&) {
		called = true;
		NativeDialogResult result;
		result.accepted = true;
		result.paths.push_back("/tmp/file.txt");
		return result;
	});
	NativeDialogRequest request;
	request.kind = NativeDialogKind::FileOpen;
	const NativeDialogResult result = services.showNativeDialog(request);
	CHECK(called);
	CHECK(result.accepted);
	REQUIRE(result.paths.size() == 1u);
	CHECK(result.paths.front() == "/tmp/file.txt");
}

TEST_CASE("ASCII string helpers trim, fold and compare without locale", "[elvavena][stringutil]")
{
	using namespace Elv::Util;
	CHECK(trim("  \t hello \r\n") == "hello");
	CHECK(trim("xxhelloxx", "x") == "hello");
	CHECK(trimLeft("  hi", " ") == "hi");
	CHECK(trimRight("hi  ", " ") == "hi");
	CHECK(trimCopy("  hi ") == "hi");
	CHECK(asciiLower("HeLLo 123") == "hello 123");
	CHECK(asciiUpper("HeLLo 123") == "HELLO 123");
	CHECK(equalsIgnoreCaseAscii("HeLLo", "hello"));
	CHECK_FALSE(equalsIgnoreCaseAscii("hello", "hell"));
}
