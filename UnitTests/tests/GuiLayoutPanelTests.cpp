/**
 * @file GuiLayoutPanelTests.cpp
 * @brief `LayoutPanel`: per-widget dock/anchor properties and the parent pointer.
 */
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/LteButton.hpp>
#include <Lotte/Gui/LteLabel.hpp>
#include <Lotte/Gui/LteLayoutPanel.hpp>
#include <glm/glm.hpp>
#include <memory>
#include <vector>

namespace {

using namespace Lotte::Gui;

/** @brief Renderer that accepts every primitive. */
class SilentRenderer : public GuiRenderer {
public:
	void render(const ColouredQuad&) override {}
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

} // namespace

TEST_CASE("A layout panel reads dock and anchor properties from its children",
		  "[gui][layout]")
{
	LayoutPanel panel;
	panel.setPosition(glm::fvec2(0.0f), glm::fvec2(400.0f, 300.0f));

	auto toolbar = std::make_shared<Label>();
	toolbar->setDock(DockStyle::Top);
	toolbar->setDockSize(30.0f);
	auto page = std::make_shared<Label>();
	page->setDock(DockStyle::Fill);
	auto anchored = std::make_shared<Label>();
	anchored->setPosition(glm::fvec2(100.0f, 100.0f), glm::fvec2(200.0f, 150.0f));
	anchored->setAnchors(Anchor::Left | Anchor::Top | Anchor::Right | Anchor::Bottom);
	auto manual = std::make_shared<Label>();
	manual->setPosition(glm::fvec2(250.0f, 50.0f), glm::fvec2(300.0f, 100.0f));

	CHECK(panel.addChild(toolbar) == 0);
	CHECK(panel.addChild(page) == 1);
	CHECK(panel.addChild(anchored) == 2);
	CHECK(panel.addChild(manual) == 3);
	CHECK(toolbar->parent() == &panel);
	CHECK(page->parent() == &panel);
	CHECK(anchored->parent() == &panel);
	CHECK(manual->parent() == &panel);

	CHECK(toolbar->topLeft() == glm::fvec2(0.0f, 0.0f));
	CHECK(toolbar->bottomRight() == glm::fvec2(400.0f, 30.0f));
	CHECK(page->topLeft() == glm::fvec2(0.0f, 30.0f));
	CHECK(page->bottomRight() == glm::fvec2(400.0f, 300.0f));
	CHECK(manual->topLeft() == glm::fvec2(250.0f, 50.0f));

	panel.setPosition(glm::fvec2(0.0f), glm::fvec2(600.0f, 400.0f));
	panel.layout();
	CHECK(toolbar->bottomRight() == glm::fvec2(600.0f, 30.0f));
	CHECK(page->bottomRight() == glm::fvec2(600.0f, 400.0f));
	CHECK(anchored->topLeft() == glm::fvec2(100.0f, 100.0f));
	CHECK(anchored->bottomRight() == glm::fvec2(400.0f, 250.0f));
	CHECK(manual->topLeft() == glm::fvec2(250.0f, 50.0f));
}

TEST_CASE("Dock wins over anchors, zero thickness uses the child and Fill is last",
		  "[gui][layout]")
{
	LayoutPanel panel;
	panel.setPosition(glm::fvec2(0.0f), glm::fvec2(300.0f, 200.0f));
	auto fill = std::make_shared<Label>();
	fill->setDock(DockStyle::Fill);
	auto header = std::make_shared<Label>();
	header->setPosition(glm::fvec2(0.0f, 0.0f), glm::fvec2(100.0f, 25.0f));
	header->setDock(DockStyle::Top);
	header->setAnchors(Anchor::Left | Anchor::Right);

	// Fill was added first; it still takes what is left after the header's 25 pixels.
	panel.addChild(fill);
	panel.addChild(header);
	CHECK(header->topLeft() == glm::fvec2(0.0f, 0.0f));
	CHECK(header->bottomRight() == glm::fvec2(300.0f, 25.0f));
	CHECK(fill->topLeft() == glm::fvec2(0.0f, 25.0f));
	CHECK(fill->bottomRight() == glm::fvec2(300.0f, 200.0f));
}

TEST_CASE("Changing anchors recaptures margins; removing clears the parent", "[gui][layout]")
{
	LayoutPanel panel;
	panel.setPosition(glm::fvec2(0.0f), glm::fvec2(400.0f, 300.0f));
	auto child = std::make_shared<Label>();
	child->setPosition(glm::fvec2(50.0f, 50.0f), glm::fvec2(100.0f, 90.0f));
	panel.addChild(child);
	CHECK(child->parent() == &panel);

	// No anchors at add time: the child is manual.
	panel.setPosition(glm::fvec2(0.0f), glm::fvec2(500.0f, 350.0f));
	panel.layout();
	CHECK(child->topLeft() == glm::fvec2(50.0f, 50.0f));

	child->setAnchors(Anchor::Left | Anchor::Top | Anchor::Right | Anchor::Bottom);
	panel.layout();
	CHECK(child->topLeft() == glm::fvec2(50.0f, 50.0f));
	CHECK(child->bottomRight() == glm::fvec2(100.0f, 90.0f));

	// A further resize preserves the margins captured by the anchor change.
	panel.setPosition(glm::fvec2(0.0f), glm::fvec2(600.0f, 400.0f));
	panel.layout();
	CHECK(child->topLeft() == glm::fvec2(50.0f, 50.0f));
	CHECK(child->bottomRight() == glm::fvec2(200.0f, 140.0f));

	CHECK(panel.removeChild(child.get()));
	CHECK(child->parent() == nullptr);
	CHECK_FALSE(panel.removeChild(child.get()));
}

TEST_CASE("A layout panel forwards presses to its children", "[gui][layout]")
{
	LayoutPanel panel;
	panel.setPosition(glm::fvec2(0.0f), glm::fvec2(300.0f, 200.0f));
	auto button = std::make_shared<Button>();
	button->setPosition(glm::fvec2(20.0f, 20.0f), glm::fvec2(120.0f, 60.0f));
	button->setDock(DockStyle::NoDock);
	button->setAnchors(Anchor::Left | Anchor::Top);
	panel.addChild(button);
	int clicks = 0;
	button->clicked.connect([&clicks](AbstractButton*) { ++clicks; });

	CHECK(panel.onClick(glm::fvec2(50.0f, 40.0f), 0, 1, 1));
	CHECK(button->getFlag(WidgetStateFlag::Clicked));
	CHECK(panel.onClick(glm::fvec2(50.0f, 40.0f), 0, 0, 1));
	CHECK(clicks == 1);

	std::vector<Widget*> yielded;
	panel.iterateOverChildren([&yielded](Renderable& child) {
		yielded.push_back(dynamic_cast<Widget*>(&child));
	});
	REQUIRE(yielded.size() == 1);
	CHECK(yielded[0] == button.get());
	CHECK_FALSE(panel.selectable());

	SilentRenderer renderer;
	panel.render(renderer);
	panel.clear();
	CHECK(panel.children().empty());
	CHECK(button->parent() == nullptr);
}
