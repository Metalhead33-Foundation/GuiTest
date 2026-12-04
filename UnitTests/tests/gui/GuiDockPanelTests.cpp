/**
 * @file GuiDockPanelTests.cpp
 * @brief `DockPanel`: edge order, Fill-last, thickness, padding and press forwarding.
 *
 * The arithmetic is the whole control: a docked strip consumes an edge of the *remaining* rectangle,
 * Fill gets what is left after every edge child, and a hidden child must not leave a hole. The
 * press path is the other half, because the scene gives a press to the panel as a root and the
 * child behind it has to receive it.
 */
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Controls/LteButton.hpp>
#include <Lotte/Gui/Core/LteDockPanel.hpp>
#include <Lotte/Gui/Controls/LteLabel.hpp>
#include <glm/glm.hpp>
#include <memory>
#include <vector>

namespace {

using namespace Lotte::Gui;

/** @brief Renderer that records the background quads. */
class QuadRecorder : public GuiRenderer {
public:
	std::vector<ColouredQuad> quads;
	void render(const ColouredQuad& quad) override { quads.push_back(quad); }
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

/** @brief A panel on `(0, 0)`-`(400, 300)` with a 10-pixel inset. */
void configure(DockPanel& panel)
{
	panel.setPosition(glm::fvec2(0.0f), glm::fvec2(400.0f, 300.0f));
	panel.setPadding(glm::fvec2(10.0f));
}

} // namespace

TEST_CASE("A dock panel gives every edge a strip of the remaining rectangle", "[gui][dock]")
{
	DockPanel panel;
	configure(panel);
	auto top = std::make_shared<Label>();
	auto bottom = std::make_shared<Label>();
	auto left = std::make_shared<Label>();
	auto right = std::make_shared<Label>();
	auto fill = std::make_shared<Label>();

	CHECK(panel.addChild(top, DockStyle::Top, 40.0f) == 0);
	CHECK(panel.addChild(bottom, DockStyle::Bottom, 30.0f) == 1);
	CHECK(panel.addChild(left, DockStyle::Left, 60.0f) == 2);
	CHECK(panel.addChild(right, DockStyle::Right, 50.0f) == 3);
	CHECK(panel.addChild(fill, DockStyle::Fill) == 4);
	panel.layout();

	// 400x300 inset by 10 is 380x280; each edge consumes from what is left.
	CHECK(top->topLeft() == glm::fvec2(10.0f, 10.0f));
	CHECK(top->bottomRight() == glm::fvec2(390.0f, 50.0f));
	CHECK(bottom->topLeft() == glm::fvec2(10.0f, 260.0f));
	CHECK(bottom->bottomRight() == glm::fvec2(390.0f, 290.0f));
	CHECK(left->topLeft() == glm::fvec2(10.0f, 50.0f));
	CHECK(left->bottomRight() == glm::fvec2(70.0f, 260.0f));
	CHECK(right->topLeft() == glm::fvec2(340.0f, 50.0f));
	CHECK(right->bottomRight() == glm::fvec2(390.0f, 260.0f));
	CHECK(fill->topLeft() == glm::fvec2(70.0f, 50.0f));
	CHECK(fill->bottomRight() == glm::fvec2(340.0f, 260.0f));

	// Fill is laid out last even when it was added first: it is the page, not a strip.
	DockPanel reordered;
	configure(reordered);
	auto page = std::make_shared<Label>();
	auto header = std::make_shared<Label>();
	reordered.addChild(page, DockStyle::Fill);
	reordered.addChild(header, DockStyle::Top, 40.0f);
	CHECK(page->topLeft() == glm::fvec2(10.0f, 50.0f));
	CHECK(page->bottomRight() == glm::fvec2(390.0f, 290.0f));
	CHECK(header->bottomRight() == glm::fvec2(390.0f, 50.0f));
}

TEST_CASE("A dock panel uses the child size when the thickness is zero", "[gui][dock]")
{
	DockPanel panel;
	configure(panel);
	auto toolbar = std::make_shared<Label>();
	toolbar->setPosition(glm::fvec2(0.0f), glm::fvec2(200.0f, 25.0f));
	panel.addChild(toolbar, DockStyle::Top);
	panel.layout();
	CHECK(toolbar->topLeft() == glm::fvec2(10.0f, 10.0f));
	// The width is the remaining width; the height is the widget's own, because size was zero.
	CHECK(toolbar->bottomRight() == glm::fvec2(390.0f, 35.0f));

	auto side = std::make_shared<Label>();
	side->setPosition(glm::fvec2(0.0f), glm::fvec2(44.0f, 100.0f));
	panel.addChild(side, DockStyle::Left);
	panel.layout();
	CHECK(side->topLeft() == glm::fvec2(10.0f, 35.0f));
	CHECK(side->bottomRight() == glm::fvec2(54.0f, 290.0f));
}

TEST_CASE("A dock panel skips hidden children, leaves None alone and clamps a huge strip",
		  "[gui][dock]")
{
	DockPanel panel;
	configure(panel);
	auto hidden = std::make_shared<Label>();
	auto page = std::make_shared<Label>();
	auto manual = std::make_shared<Label>();
	manual->setPosition(glm::fvec2(200.0f, 200.0f), glm::fvec2(260.0f, 240.0f));
	hidden->setHidden(true);
	panel.addChild(hidden, DockStyle::Top, 40.0f);
	panel.addChild(manual, DockStyle::NoDock);
	panel.addChild(page, DockStyle::Fill);
	CHECK(page->topLeft() == glm::fvec2(10.0f, 10.0f));
	CHECK(page->bottomRight() == glm::fvec2(390.0f, 290.0f));
	CHECK(manual->topLeft() == glm::fvec2(200.0f, 200.0f));

	// A strip taller than the panel takes the whole remaining height, not an inverted rectangle.
	DockPanel squeezed;
	configure(squeezed);
	auto giant = std::make_shared<Label>();
	squeezed.addChild(giant, DockStyle::Top, 1000.0f);
	auto rest = std::make_shared<Label>();
	squeezed.addChild(rest, DockStyle::Fill);
	CHECK(giant->topLeft() == glm::fvec2(10.0f, 10.0f));
	CHECK(giant->bottomRight() == glm::fvec2(390.0f, 290.0f));
	CHECK(rest->topLeft() == glm::fvec2(10.0f, 290.0f));
	CHECK(rest->bottomRight() == glm::fvec2(390.0f, 290.0f));
}

TEST_CASE("A dock panel forwards a press to the child under it and follows a resize",
		  "[gui][dock]")
{
	DockPanel panel;
	configure(panel);
	auto button = std::make_shared<Button>();
	int clicks = 0;
	button->clicked.connect([&clicks](AbstractButton*) { ++clicks; });
	panel.addChild(button, DockStyle::Fill);
	std::vector<Widget*> yielded;
	panel.iterateOverChildren([&yielded](Renderable& child) {
		yielded.push_back(dynamic_cast<Widget*>(&child));
	});
	REQUIRE(yielded.size() == 1);
	CHECK(yielded[0] == button.get());
	CHECK_FALSE(panel.selectable());

	// The fill is (10,10)-(390,290), so its centre is inside it.
	CHECK(panel.onClick(glm::fvec2(200.0f, 150.0f), 0, 1, 1));
	CHECK(button->getFlag(WidgetStateFlag::Clicked));
	CHECK(panel.onClick(glm::fvec2(200.0f, 150.0f), 0, 0, 1));
	CHECK(clicks == 1);

	// A press in the padding reaches no child and is not consumed by the panel.
	CHECK_FALSE(panel.onClick(glm::fvec2(2.0f, 2.0f), 0, 1, 1));

	// Resizing the panel moves the fill; the edge strips take their thickness from the new size.
	auto header = std::make_shared<Label>();
	panel.addChild(header, DockStyle::Top, 30.0f);
	panel.setPosition(glm::fvec2(0.0f), glm::fvec2(200.0f, 100.0f));
	panel.layout();
	CHECK(header->topLeft() == glm::fvec2(10.0f, 10.0f));
	CHECK(header->bottomRight() == glm::fvec2(190.0f, 40.0f));
	CHECK(button->topLeft() == glm::fvec2(10.0f, 40.0f));
	CHECK(button->bottomRight() == glm::fvec2(190.0f, 90.0f));

	// The background is opt-in, and the children are still yielded in insertion order.
	QuadRecorder renderer;
	panel.render(renderer);
	CHECK(renderer.quads.empty());
	DockPanelStyle style = panel.dockPanelStyle();
	style.drawBackground = true;
	panel.setDockPanelStyle(style);
	renderer.quads.clear();
	panel.render(renderer);
	REQUIRE(renderer.quads.size() == 1);
	CHECK(renderer.quads[0].topLeft == glm::fvec2(0.0f, 0.0f));
	CHECK(renderer.quads[0].bottomRight == glm::fvec2(200.0f, 100.0f));

	CHECK(panel.removeChild(header.get()));
	CHECK(panel.removeChild(header.get()) == false);
	panel.clear();
	CHECK(panel.children().empty());
}

