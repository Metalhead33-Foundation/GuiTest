/**
 * @file GuiLabelAnimationTests.cpp
 * @brief `Label` texture animation: the frame clock, the UV table and the end-of-table signal.
 */
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Controls/LteLabel.hpp>
#include <Lotte/Gui/Controls/LteListBox.hpp>
#include <Lotte/Gui/Controls/LteTreeView.hpp>
#include <Lotte/Gui/Models/LteItemModel.hpp>
#include <Lotte/Gui/Models/LteSelectionModel.hpp>
#include <glm/glm.hpp>
#include <memory>
#include <vector>

namespace {

using namespace Lotte::Gui;

/// @brief Renderer that records the one textured quad a label submits.
class LabelRenderer : public GuiRenderer {
public:
	std::vector<ColouredTexturedQuad> quads;
	void render(const ColouredQuad&) override {}
	void render(const GradientQuad&) override {}
	void render(const ColouredTriangle&) override {}
	void render(const GradientTriangle&) override {}
	void render(const ColouredLine&) override {}
	void render(const GradientLine&) override {}
	void render(const TexturedQuad&) override {}
	void render(const ColouredTexturedQuad& quad) override { quads.push_back(quad); }
	void render(const GradientTexturedQuad&) override {}
	void flush() override {}
};

/// @brief Two half-atlas frames.
std::vector<TextureCoordDuo> frames()
{
	TextureCoordDuo first;
	first.first = glm::fvec2(0.0f, 0.0f);
	first.second = glm::fvec2(0.5f, 0.5f);
	TextureCoordDuo second;
	second.first = glm::fvec2(0.5f, 0.0f);
	second.second = glm::fvec2(1.0f, 1.0f);
	return { first, second };
}

} // namespace

TEST_CASE("An animated texture label samples the frame the clock selects", "[gui][label][animation]")
{
	Label label;
	label.setPosition(glm::fvec2(0.0f, 0.0f), glm::fvec2(20.0f, 20.0f));
	label.setBinding(GuiTextureBinding { 9u, 0u });
	label.setAnimation(frames(), 0.25f);
	CHECK(label.hasAnimation());
	CHECK(label.animationFrame() == 0);
	CHECK_FALSE(label.animationPlaying());

	LabelRenderer renderer;
	label.render(renderer);
	REQUIRE(renderer.quads.size() == 1u);
	CHECK(renderer.quads[0].uv[0] == glm::fvec2(0.0f, 0.0f));
	CHECK(renderer.quads[0].uv[1] == glm::fvec2(0.5f, 0.5f));

	std::vector<int> emitted;
	label.frameChanged.connect([&emitted](int frame) { emitted.push_back(frame); });
	label.playAnimation();
	CHECK(label.animationPlaying());
	label.advance(0.25f);
	CHECK(label.animationFrame() == 1);
	CHECK(emitted == std::vector<int>{ 1 });
	renderer.quads.clear();
	label.render(renderer);
	REQUIRE(renderer.quads.size() == 1u);
	CHECK(renderer.quads[0].uv[0] == glm::fvec2(0.5f, 0.0f));
	CHECK(renderer.quads[0].uv[1] == glm::fvec2(1.0f, 1.0f));

	// The table loops: one more frame returns to zero and announces it.
	label.advance(0.25f);
	CHECK(label.animationFrame() == 0);
	CHECK(emitted == std::vector<int>{ 1, 0 });
}

TEST_CASE("A non-looping label stops at the last frame and emits once", "[gui][label][animation]")
{
	Label label;
	label.setBinding(GuiTextureBinding { 9u, 0u });
	label.setAnimation(frames(), 0.1f, false);
	int finished = 0;
	label.animationFinished.connect([&finished] { ++finished; });
	label.playAnimation();
	label.advance(0.1f);
	CHECK(label.animationFrame() == 1);
	CHECK(label.animationPlaying());
	label.advance(0.1f);
	CHECK(label.animationFrame() == 1);
	CHECK_FALSE(label.animationPlaying());
	CHECK(finished == 1);
	label.advance(1.0f);
	CHECK(finished == 1);

	// Pausing and stopping keep the clock under the caller's control.
	label.playAnimation();
	label.pauseAnimation();
	CHECK_FALSE(label.animationPlaying());
	label.advance(1.0f);
	CHECK(label.animationFrame() == 0);
	label.clearAnimation();
	CHECK_FALSE(label.hasAnimation());
	CHECK(label.animationFrame() == -1);
}

TEST_CASE("A selection model is shared by list-shaped views", "[gui][selection][model]")
{
	auto selection = std::make_shared<SelectionModel>();
	ListBox first;
	ListBox second;
	first.setItems({ "a", "b", "c" });
	second.setItems({ "a", "b", "c" });
	first.setSelectionMode(SelectionMode::MultiSimple);
	second.setSelectionMode(SelectionMode::MultiSimple);
	first.setSelectionModel(selection);
	second.setSelectionModel(selection);
	CHECK(first.selectionModel() == selection);

	first.setSelected(1, true);
	CHECK(selection->isSelected(1));
	CHECK(second.isSelected(1));

	selection->setSelected(2, true);
	CHECK(first.isSelected(2));
	CHECK(second.isSelected(2));
	CHECK(selection->indices() == std::vector<int>{ 1, 2 });

	second.setSelected(1, false);
	CHECK_FALSE(first.isSelected(1));
	CHECK(selection->indices() == std::vector<int>{ 2 });

	// A model detaches without clearing the list's own set.
	second.setSelectionModel(nullptr);
	CHECK_FALSE(second.selectionModel());
	CHECK(second.isSelected(2));
}

TEST_CASE("A tree can be sourced from a hierarchical item model", "[gui][tree][model]")
{
	auto root = StringTreeNode::make("root");
	auto child = StringTreeNode::make("child");
	root->children = { child };
	auto model = std::make_shared<StringTreeModel>(std::vector<std::shared_ptr<StringTreeNode>> { root });

	const ItemIndex rootIndex = model->index(0, 0);
	const ItemIndex childIndex = model->index(0, 0, rootIndex);
	REQUIRE(rootIndex.isValid());
	REQUIRE(childIndex.isValid());
	CHECK(childIndex.parent() == rootIndex);
	CHECK(childIndex.data().text() == "child");

	TreeView tree;
	tree.setModel(model);
	CHECK(tree.model() == model);
	REQUIRE(tree.visibleNodeCount() == 1u);
	CHECK(tree.nodeAt(0)->text == "root");
	tree.setExpanded(tree.nodeAt(0), true);
	REQUIRE(tree.visibleNodeCount() == 2u);
	CHECK(tree.nodeAt(1)->text == "child");

	// A source reset rebuilds the adapter roots.
	auto replacement = StringTreeNode::make("replacement");
	model->setRoots({ replacement });
	REQUIRE(tree.visibleNodeCount() == 1u);
	CHECK(tree.nodeAt(0)->text == "replacement");

	// Manual roots detach the model again.
	tree.setRoots({ TreeNode::make("manual") });
	CHECK_FALSE(tree.model());
	CHECK(tree.nodeAt(0)->text == "manual");
}
