/**
 * @file GuiLayoutTransactionTests.cpp
 * @brief `LayoutTransaction`: suspend on entry, one layout pass on the outermost exit.
 */
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Controls/LteLabel.hpp>
#include <Lotte/Gui/Core/LteLayoutPanel.hpp>
#include <Lotte/Gui/Core/LteLayoutPass.hpp>
#include <Lotte/Gui/Core/LteLayoutTransaction.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>

namespace {

using namespace Lotte::Gui;

/** @brief A widget that counts layout passes and holds one child. */
class CountingWidget final : public Widget {
public:
	CountingWidget() { setFlag<WidgetStateFlag::Enabled>(true); }
	void add(std::shared_ptr<Widget> node)
	{
		if (node) {
			node->setParent(this);
			childNode = std::move(node);
		}
	}
	void render(GuiRenderer&) override {}
	void timedUpdate(float) override {}
	bool onClick(const glm::fvec2&, std::uint8_t, std::uint8_t, std::uint8_t) override
	{
		return false;
	}
	void iterateOverChildren(const ChildIterator& iterator) override
	{
		if (childNode) {
			iterator(*childNode);
		}
	}
	void iterateOverChildren(const ConstChildIterator& iterator) const override
	{
		if (childNode) {
			iterator(*childNode);
		}
	}
	void layout() override
	{
		++layoutCalls;
		if (layoutSuspended()) {
			return;
		}
		Widget::layout();
	}
	std::shared_ptr<Widget> childNode;
	int layoutCalls = 0;
};

} // namespace

TEST_CASE("A layout transaction suspends the tree and lays it out once on exit",
		"[gui][layout][transaction]")
{
	auto root = std::make_shared<CountingWidget>();
	auto child = std::make_shared<CountingWidget>();
	auto grandchild = std::make_shared<CountingWidget>();
	child->add(grandchild);
	root->add(child);

	CHECK(LayoutTransaction::depth(root.get()) == 0);
	CHECK_FALSE(LayoutTransaction::suspended(root.get()));
	{
		LayoutTransaction session(*root);
		CHECK(LayoutTransaction::depth(root.get()) == 1);
		CHECK(LayoutTransaction::suspended(root.get()));
		CHECK(LayoutTransaction::suspended(child.get()));
		CHECK(root->layoutSuspended());
		CHECK(child->layoutSuspended());
		CHECK(grandchild->layoutSuspended());

		// A pass requested during the transaction does nothing - not even one widget is asked.
		layoutTree(*root);
		CHECK(root->layoutCalls == 0);
		CHECK(child->layoutCalls == 0);
		CHECK(grandchild->layoutCalls == 0);
	}
	CHECK(LayoutTransaction::depth(root.get()) == 0);
	CHECK_FALSE(root->layoutSuspended());
	CHECK_FALSE(grandchild->layoutSuspended());
	// Exactly one pass reached every widget in the tree.
	CHECK(root->layoutCalls == 1);
	CHECK(child->layoutCalls == 1);
	CHECK(grandchild->layoutCalls == 1);

	// A later, ordinary pass still works.
	layoutTree(*root);
	CHECK(root->layoutCalls == 2);
}

TEST_CASE("Nested transactions join the outer one and resume only once",
		"[gui][layout][transaction]")
{
	auto root = std::make_shared<CountingWidget>();
	auto child = std::make_shared<CountingWidget>();
	root->add(child);
	{
		LayoutTransaction outer(*root);
		{
			LayoutTransaction inner(*root);
			CHECK(LayoutTransaction::depth(root.get()) == 2);
			layoutTree(*root);
			CHECK(root->layoutCalls == 0);
		}
		// The inner scope left, but the outer one still owns the tree.
		CHECK(LayoutTransaction::depth(root.get()) == 1);
		CHECK(root->layoutSuspended());
		CHECK(root->layoutCalls == 0);
		layoutTree(*root);
		CHECK(root->layoutCalls == 0);
	}
	CHECK(root->layoutCalls == 1);
	CHECK(child->layoutCalls == 1);
}

TEST_CASE("A transaction on an ancestor suppresses a pass over a descendant",
		"[gui][layout][transaction]")
{
	auto root = std::make_shared<CountingWidget>();
	auto child = std::make_shared<CountingWidget>();
	root->add(child);
	{
		LayoutTransaction session(*root);
		// The transaction is on the root, but a host that passes the child must not get a pass.
		CHECK(LayoutTransaction::suspended(child.get()));
		layoutTree(*child);
		CHECK(child->layoutCalls == 0);
	}
	CHECK(child->layoutCalls == 1);
}

TEST_CASE("A transaction holds a layout panel still until it ends", "[gui][layout][transaction]")
{
	LayoutPanel panel;
	panel.setPosition(glm::fvec2(0.0f), glm::fvec2(200.0f, 100.0f));
	auto top = std::make_shared<Label>();
	top->setDock(DockStyle::Top);
	top->setDockSize(20.0f);
	CHECK(panel.addChild(top) == 0);
	CHECK(top->bottomRight() == glm::fvec2(200.0f, 20.0f));

	{
		LayoutTransaction session(panel);
		panel.setPosition(glm::fvec2(0.0f), glm::fvec2(400.0f, 300.0f));
		// The panel checks its own suspension, so a direct layout() call leaves the child alone.
		panel.layout();
		CHECK(top->bottomRight() == glm::fvec2(200.0f, 20.0f));
	}
	// The transaction's single pass settles the panel at its new size.
	CHECK(top->bottomRight() == glm::fvec2(400.0f, 20.0f));
}
