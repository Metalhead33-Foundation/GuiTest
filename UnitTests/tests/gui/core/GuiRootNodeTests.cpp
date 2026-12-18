/**
 * @file GuiRootNodeTests.cpp
 * @brief Root parentage and explicit sibling order.
 */
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Core/LteGuiRootNode.hpp>
#include <Lotte/Gui/Controls/LteLabel.hpp>
#include <Lotte/Gui/Core/LteLayoutPass.hpp>
#include <memory>
#include <vector>

namespace {
using namespace Lotte::Gui;
}

TEST_CASE("A root owns its children and records their parent", "[gui][root]")
{
	RootNode root;
	auto first = std::make_shared<Label>();
	auto second = std::make_shared<Label>();
	root.addChild(first);
	root.addChild(second);
	CHECK(root.childCount() == 2);
	CHECK(first->parentNode() == &root);
	CHECK(second->parentNode() == &root);
	CHECK(root.parentNode() == nullptr);

	root.addChild(first); // duplicate is ignored
	CHECK(root.childCount() == 2);

	CHECK(root.removeChild(first.get()));
	CHECK(first->parentNode() == nullptr);
	CHECK(root.indexOf(first.get()) == -1);
	CHECK(root.indexOf(second.get()) == 0);

	root.clearChildren();
	CHECK(second->parentNode() == nullptr);
	CHECK(root.childCount() == 0);
}

TEST_CASE("The root lays out a docked child against its own rectangle", "[gui][root][layout]")
{
	RootNode root;
	root.setPosition(glm::fvec2(0.0f), glm::fvec2(300.0f, 200.0f));
	auto child = std::make_shared<Label>();
	child->setDock(DockStyle::Top);
	child->setDockSize(24.0f);
	root.addChild(child);
	CHECK(child->parent() == &root);
	root.layout();
	CHECK(child->bottomRight() == glm::fvec2(300.0f, 24.0f));

	Lotte::Gui::layoutTree(root);
	CHECK(child->bottomRight() == glm::fvec2(300.0f, 24.0f));
}

TEST_CASE("Root sibling order is explicit without rewriting z-index", "[gui][root]")
{
	RootNode root;
	auto a = std::make_shared<Label>();
	auto b = std::make_shared<Label>();
	auto c = std::make_shared<Label>();
	root.addChild(a);
	root.addChild(b);
	root.addChild(c);
	CHECK(root.indexOf(a.get()) == 0);
	CHECK(root.indexOf(b.get()) == 1);
	CHECK(root.indexOf(c.get()) == 2);

	CHECK(root.bringToFront(a.get()));
	CHECK(root.indexOf(a.get()) == 2);
	CHECK(root.indexOf(b.get()) == 0);
	CHECK(root.sendToBack(c.get()));
	CHECK(root.indexOf(c.get()) == 0);
	CHECK(root.indexOf(a.get()) == 2);

	CHECK(root.raiseChild(c.get()));
	CHECK(root.indexOf(c.get()) == 1);
	CHECK(root.lowerChild(c.get()));
	CHECK(root.indexOf(c.get()) == 0);
	CHECK_FALSE(root.lowerChild(c.get()));
	CHECK(root.moveChild(0, 2));
	CHECK(root.indexOf(c.get()) == 2);

	// Equal-z children paint in this vector order, so the order is the z-order.
	RenderList list;
	root.updateRenderList(list, 0, true, false);
	std::vector<const Renderable*> order;
	for (const auto& [zIndex, node] : list) {
		(void)zIndex;
		if (node != &root) {
			order.push_back(node);
		}
	}
	REQUIRE(order.size() == 3);
	CHECK(order[0] == b.get());
	CHECK(order[1] == a.get());
	CHECK(order[2] == c.get());
}
