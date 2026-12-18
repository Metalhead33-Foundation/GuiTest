/**
 * @file GuiTreeViewTests.cpp
 * @brief `TreeView`: the flattening, expansion identity, the expander and the horizontal keys.
 *
 * A tree is a list over a *visible* subset of a hierarchy, so the cases that matter are the ones a
 * plain list cannot have: which rows exist, what happens to the selection when an ancestor folds,
 * and where the expander is relative to the indent. The list's own input is covered elsewhere.
 */
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Controls/LteTreeView.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace {

using namespace Lotte::Gui;

/** @brief Renderer that records the triangle and icon the row painter submits. */
class TreeRecorder : public GuiRenderer {
public:
	std::vector<ColouredTriangle> triangles;
	std::vector<ColouredTexturedQuad> textured;
	void render(const ColouredQuad&) override {}
	void render(const GradientQuad&) override {}
	void render(const ColouredTriangle& triangle) override { triangles.push_back(triangle); }
	void render(const GradientTriangle&) override {}
	void render(const ColouredLine&) override {}
	void render(const GradientLine&) override {}
	void render(const TexturedQuad&) override {}
	void render(const ColouredTexturedQuad& quad) override { textured.push_back(quad); }
	void render(const GradientTexturedQuad&) override {}
	void flush() override {}
};

/** @brief Records text blocks. */
struct Painter {
	std::vector<TextBlock> blocks;
	TextPainter painter()
	{
		return [this](const TextBlock& block, GuiRenderer&) { blocks.push_back(block); };
	}
};

/** @brief A tree with no frame or padding, so the row geometry is the tree's own. */
void configureTree(TreeView& tree)
{
	ListBoxStyle style;
	style.frameWidth = 0.0f;
	style.contentPadding = glm::fvec2(0.0f);
	style.textPadding = 8.0f;
	style.itemHeight = 26.0f;
	style.rowIconGap = 6.0f;
	style.scrollIndicator = 0.0f;
	tree.setListBoxStyle(style);
	tree.setPosition(glm::fvec2(0.0f), glm::fvec2(300.0f, 200.0f));
}

/** @brief A root with two children; the first child has one child. */
struct Model {
	std::shared_ptr<TreeNode> rootA;
	std::shared_ptr<TreeNode> childA1;
	std::shared_ptr<TreeNode> grandchildA1a;
	std::shared_ptr<TreeNode> childA2;
	std::shared_ptr<TreeNode> rootB;

	Model()
	{
		rootA = TreeNode::make("A");
		childA1 = TreeNode::make("A1");
		grandchildA1a = TreeNode::make("A1a");
		childA2 = TreeNode::make("A2");
		rootB = TreeNode::make("B");
		childA1->children.push_back(grandchildA1a);
		rootA->children.push_back(childA1);
		rootA->children.push_back(childA2);
	}
};

/** @brief A key press with optional modifiers. */
KeyEvent key(KeyCode code, KeyModifiers modifiers = 0)
{
	KeyEvent event;
	event.code = code;
	event.modifiers = modifiers;
	return event;
}

} // namespace

TEST_CASE("A tree flattens only the nodes whose ancestors are expanded", "[gui][tree]")
{
	TreeView tree;
	configureTree(tree);
	Model model;
	tree.setRoots({ model.rootA, model.rootB });

	REQUIRE(tree.visibleNodeCount() == 2);
	CHECK(tree.nodeAt(0) == model.rootA.get());
	CHECK(tree.nodeAt(1) == model.rootB.get());
	CHECK(tree.depthAt(0) == 0);
	CHECK(tree.itemText(0) == "A");
	CHECK(tree.itemText(1) == "B");

	tree.setExpanded(model.rootA.get(), true);
	REQUIRE(tree.visibleNodeCount() == 4);
	CHECK(tree.nodeAt(0) == model.rootA.get());
	CHECK(tree.nodeAt(1) == model.childA1.get());
	CHECK(tree.nodeAt(2) == model.childA2.get());
	CHECK(tree.nodeAt(3) == model.rootB.get());
	CHECK(tree.depthAt(1) == 1);
	CHECK(tree.depthAt(2) == 1);

	// Expanding a child inserts its own subtree below it and shifts everything after it.
	tree.setExpanded(model.childA1.get(), true);
	REQUIRE(tree.visibleNodeCount() == 5);
	CHECK(tree.nodeAt(2) == model.grandchildA1a.get());
	CHECK(tree.depthAt(2) == 2);
	CHECK(tree.rowOf(model.childA2.get()) == 3);
	CHECK(tree.rowOf(model.rootB.get()) == 4);

	// The current *node* survives the indices moving under it.
	tree.setCurrentNode(model.childA2.get());
	CHECK(tree.currentIndex() == 3);
	tree.setExpanded(model.childA1.get(), false);
	CHECK(tree.currentNode() == model.childA2.get());
	CHECK(tree.currentIndex() == 2);

	// Folding an ancestor of the current node selects the folded node.
	tree.setExpanded(model.rootA.get(), false);
	CHECK(tree.currentNode() == model.rootA.get());
	CHECK(tree.currentIndex() == 0);
	CHECK(tree.visibleNodeCount() == 2);
}

TEST_CASE("A tree's expander sits at the indent and its caption follows the gutter", "[gui][tree]")
{
	TreeView tree;
	configureTree(tree);
	Model model;
	tree.setRoots({ model.rootA, model.rootB });
	tree.setExpanded(model.rootA.get(), true);

	// Root: 8 px padding, a 9 px expander and a 4 px gap before the caption.
	Lotte::Gfx::PixelRect rootExpander = tree.expanderRect(0);
	CHECK(rootExpander.x == 8.0f);
	CHECK(rootExpander.y == 8.5f);
	CHECK(rootExpander.width == 9.0f);
	CHECK(rootExpander.height == 9.0f);
	// A child adds one 18 px indent; the gutter is not repeated for the depth twice.
	Lotte::Gfx::PixelRect childExpander = tree.expanderRect(1);
	CHECK(childExpander.x == 26.0f);

	Painter painter;
	tree.setTextPainter(painter.painter());
	TreeRecorder renderer;
	tree.render(renderer);
	// Root A (expanded), child A1 (collapsed), child A2 (leaf), root B (leaf): only the two
	// expandable rows draw a triangle.
	CHECK(renderer.triangles.size() == 2);
	REQUIRE(painter.blocks.size() == 4);
	CHECK(painter.blocks[0].text == "A");
	CHECK(painter.blocks[0].topLeft.x == 21.0f);  // 8 + 9 + 4
	CHECK(painter.blocks[1].text == "A1");
	CHECK(painter.blocks[1].topLeft.x == 39.0f);  // + 18
	CHECK(painter.blocks[2].text == "A2");
	CHECK(painter.blocks[3].text == "B");
	CHECK(painter.blocks[3].topLeft.x == 21.0f);  // a leaf keeps the gutter

	// An icon sits between the expander and the caption.
	ListRowIcon icon;
	icon.binding.texture = 7u;
	icon.coordinates.first = glm::fvec2(0.0f, 0.0f);
	icon.coordinates.second = glm::fvec2(0.5f, 0.5f);
	icon.size = glm::fvec2(16.0f);
	model.rootA->icon = icon;
	renderer.textured.clear();
	painter.blocks.clear();
	tree.render(renderer);
	REQUIRE(renderer.textured.size() == 1);
	CHECK(renderer.textured[0].binding.texture == 7u);
	CHECK(renderer.textured[0].topLeft == glm::fvec2(21.0f, 5.0f)); // (26 - 16) / 2
	REQUIRE(painter.blocks.size() == 4);
	CHECK(painter.blocks[0].topLeft.x == 43.0f); // 21 + 16 + 6
}

TEST_CASE("A tree's expander click toggles without selecting that row", "[gui][tree]")
{
	TreeView tree;
	configureTree(tree);
	Model model;
	tree.setRoots({ model.rootA, model.rootB });
	REQUIRE(tree.visibleNodeCount() == 2);

	// The root's expander is at (8, 8.5); its box is 9x9.
	CHECK(tree.onClick(glm::fvec2(12.0f, 12.0f), 0, 1, 1));
	CHECK(tree.visibleNodeCount() == 4);
	CHECK(tree.currentIndex() == -1);
	// The release that completes the expander click is consumed, not an activation.
	CHECK(tree.onClick(glm::fvec2(12.0f, 12.0f), 0, 0, 1));
	CHECK(tree.currentIndex() == -1);

	// A click on the caption is a normal row click: press selects, release activates.
	std::vector<int> activated;
	tree.activated.connect([&activated](int index) { activated.push_back(index); });
	CHECK(tree.onClick(glm::fvec2(60.0f, 12.0f), 0, 1, 1));
	CHECK(tree.currentIndex() == 0);
	CHECK(tree.onClick(glm::fvec2(60.0f, 12.0f), 0, 0, 1));
	REQUIRE(activated.size() == 1);
	CHECK(activated[0] == 0);

	// A double click toggles a node with children.
	CHECK(tree.onClick(glm::fvec2(60.0f, 12.0f), 0, 1, 2));
	CHECK(tree.visibleNodeCount() == 2);
	CHECK(tree.onClick(glm::fvec2(60.0f, 12.0f), 0, 0, 2));
}


TEST_CASE("A tree's Right and Left keys expand, enter, collapse and back out", "[gui][tree]")
{
	TreeView tree;
	configureTree(tree);
	Model model;
	tree.setRoots({ model.rootA, model.rootB });
	tree.setCurrentNode(model.rootA.get());

	// Right on a closed root expands it; Right again enters its first child.
	CHECK(tree.keyPress(key(KeyCode::Right)));
	CHECK(tree.isExpanded(model.rootA.get()));
	CHECK(tree.keyPress(key(KeyCode::Right)));
	CHECK(tree.currentNode() == model.childA1.get());

	// The child has a child of its own: Right expands it, then enters it.
	CHECK(tree.keyPress(key(KeyCode::Right)));
	CHECK(tree.isExpanded(model.childA1.get()));
	CHECK(tree.keyPress(key(KeyCode::Right)));
	CHECK(tree.currentNode() == model.grandchildA1a.get());

	// A leaf's Right does nothing and says so; Left backs out to the parent.
	CHECK_FALSE(tree.keyPress(key(KeyCode::Right)));
	CHECK(tree.keyPress(key(KeyCode::Left)));
	CHECK(tree.currentNode() == model.childA1.get());

	// Left on an expanded node collapses it before it backs out.
	CHECK(tree.keyPress(key(KeyCode::Left)));
	CHECK_FALSE(tree.isExpanded(model.childA1.get()));
	CHECK(tree.currentNode() == model.childA1.get());
	CHECK(tree.keyPress(key(KeyCode::Left)));
	CHECK(tree.currentNode() == model.rootA.get());
	CHECK(tree.keyPress(key(KeyCode::Left)));
	CHECK_FALSE(tree.isExpanded(model.rootA.get()));
	// The root has no parent, so a closed root's Left has nowhere to go.
	CHECK_FALSE(tree.keyPress(key(KeyCode::Left)));

	// Up/Down still come from the list.
	tree.setCurrentNode(model.rootA.get());
	CHECK(tree.keyPress(key(KeyCode::Down)));
	CHECK(tree.currentNode() == model.rootB.get());
}

TEST_CASE("A lazy tree asks for children only on the first expansion", "[gui][tree][lazy]")
{
	TreeView tree;
	auto root = TreeNode::make("root");
	int calls = 0;
	root->childLoader = [&calls] {
		++calls;
		return std::vector<std::shared_ptr<TreeNode>> { TreeNode::make("child") };
	};
	CHECK(root->hasChildren());
	CHECK_FALSE(root->childrenLoaded);
	tree.addRoot(root);
	CHECK(tree.visibleNodeCount() == 1);

	tree.setExpanded(root.get(), true);
	CHECK(calls == 1);
	CHECK(root->childrenLoaded);
	CHECK(root->children.size() == 1);
	CHECK(tree.visibleNodeCount() == 2);
	CHECK(tree.nodeAt(1)->text == "child");

	tree.setExpanded(root.get(), false);
	tree.setExpanded(root.get(), true);
	CHECK(calls == 1);

	auto empty = TreeNode::make("empty");
	empty->childLoader = [] { return std::vector<std::shared_ptr<TreeNode>> {}; };
	tree.addRoot(empty);
	tree.setExpanded(empty.get(), true);
	CHECK_FALSE(tree.isExpanded(empty.get()));
	CHECK_FALSE(empty->hasChildren());
}

TEST_CASE("A tree check state propagates through children and parents", "[gui][tree][check]")
{
	TreeView tree;
	tree.setCheckBoxes(true);
	auto root = TreeNode::make("root");
	auto a = TreeNode::make("a");
	auto b = TreeNode::make("b");
	root->children = { a, b };
	tree.addRoot(root);
	CHECK(tree.checkBoxes());
	tree.setNodeCheckState(a.get(), CheckState::Checked);
	CHECK(tree.nodeCheckState(a.get()) == CheckState::Checked);
	CHECK(tree.nodeCheckState(root.get()) == CheckState::Indeterminate);
	tree.setNodeCheckState(b.get(), CheckState::Checked);
	CHECK(tree.nodeCheckState(root.get()) == CheckState::Checked);
	CHECK(tree.checkedNodes().size() == 3u);
	tree.setNodeCheckState(root.get(), CheckState::Unchecked);
	CHECK(tree.nodeCheckState(a.get()) == CheckState::Unchecked);
	CHECK(tree.nodeCheckState(b.get()) == CheckState::Unchecked);
	CHECK(tree.checkedNodes().empty());
}

TEST_CASE("Dragging a tree node moves it and emits a drop", "[gui][tree][drag]")
{
	TreeView tree;
	tree.setDragDropEnabled(true);
	auto left = TreeNode::make("left");
	auto right = TreeNode::make("right");
	auto child = TreeNode::make("child");
	left->children = { child };
	tree.addRoot(left);
	tree.addRoot(right);
	left->expanded = true;
	tree.setExpanded(left.get(), true);
	int drops = 0;
	tree.itemDropped.connect([&drops](TreeView*, TreeNode*, TreeNode*, TreeDropPosition) {
		++drops;
	});
	tree.beginDrag(child.get());
	REQUIRE(tree.dragSource() == child.get());
	REQUIRE(tree.updateDrag(right.get(), TreeDropPosition::On));
	CHECK(tree.drop());
	CHECK(drops == 1);
	CHECK(left->children.empty());
	REQUIRE(right->children.size() == 1u);
	CHECK(right->children.front().get() == child.get());

	// A node cannot be dropped into its own descendant.
	auto branch = TreeNode::make("branch");
	auto leaf = TreeNode::make("leaf");
	branch->children = { leaf };
	tree.addRoot(branch);
	CHECK_FALSE(tree.moveNode(branch.get(), leaf.get(), TreeDropPosition::On));
}

TEST_CASE("Tree type-ahead selects by prefix and can restart", "[gui][tree][typeahead]")
{
	TreeView tree;
	auto alpha = TreeNode::make("Alpha");
	auto beta = TreeNode::make("Beta");
	auto bravo = TreeNode::make("Bravo");
	tree.addRoot(alpha);
	tree.addRoot(beta);
	tree.addRoot(bravo);
	CHECK(tree.typeAhead("B"));
	CHECK(tree.currentNode() == beta.get());
	CHECK(tree.typeAhead("r"));
	CHECK(tree.currentNode() == bravo.get());
	tree.clearTypeAhead();
	CHECK(tree.typeAhead("A"));
	CHECK(tree.currentNode() == alpha.get());
}

TEST_CASE("A selected tree node survives collapsing its ancestor", "[gui][tree][selection]")
{
	TreeView tree;
	tree.setSelectionMode(SelectionMode::MultiExtended);
	auto root = TreeNode::make("root");
	auto child = TreeNode::make("child");
	root->children = { child };
	tree.addRoot(root);
	tree.setExpanded(root.get(), true);
	REQUIRE(tree.rowOf(child.get()) >= 0);
	CHECK(tree.rowOf(child.get()) == 1);

	tree.setCurrentNode(child.get());
	CHECK(tree.isSelected(tree.rowOf(child.get())));
	CHECK(tree.selectedIndices().size() == 1u);
	CHECK(tree.selectedIndices().front() == 1);
	tree.setExpanded(root.get(), false);
	CHECK(tree.rowOf(child.get()) == -1);
	CHECK(tree.selectedCount() == 0); // the cursor is on the parent; the selection stays hidden
	tree.setExpanded(root.get(), true);
	REQUIRE(tree.rowOf(child.get()) >= 0);
	CHECK(tree.selectedCount() == 1);
	CHECK(tree.selectedIndices().size() == 1u);
	CHECK(tree.selectedIndices().front() == tree.rowOf(child.get()));
	CHECK(tree.isSelected(tree.rowOf(child.get())));
}
