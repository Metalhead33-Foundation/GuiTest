/**
 * @file GuiAnchorPanelTests.cpp
 * @brief `AnchorPanel`: margins captured at add time, stretching on two edges, fixed on one.
 */
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Core/LteAnchorPanel.hpp>
#include <Lotte/Gui/Controls/LteButton.hpp>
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

} // namespace

TEST_CASE("An anchor preserves the edges it names across a resize", "[gui][anchor]")
{
	AnchorPanel panel;
	panel.setPosition(glm::fvec2(0.0f), glm::fvec2(400.0f, 300.0f));

	auto fixed = std::make_shared<Label>();
	fixed->setPosition(glm::fvec2(10.0f, 10.0f), glm::fvec2(60.0f, 40.0f));
	auto stretched = std::make_shared<Label>();
	stretched->setPosition(glm::fvec2(100.0f, 100.0f), glm::fvec2(200.0f, 150.0f));
	auto corner = std::make_shared<Label>();
	corner->setPosition(glm::fvec2(300.0f, 200.0f), glm::fvec2(380.0f, 280.0f));
	auto free = std::make_shared<Label>();
	free->setPosition(glm::fvec2(200.0f, 120.0f), glm::fvec2(260.0f, 180.0f));

	panel.addChild(fixed, Anchor::Left | Anchor::Top);
	panel.addChild(stretched, Anchor::Left | Anchor::Top | Anchor::Right | Anchor::Bottom);
	panel.addChild(corner, Anchor::Right | Anchor::Bottom);
	panel.addChild(free, 0);
	panel.layout();
	CHECK(panel.children().size() == 4);
	CHECK(panel.children()[0].left == 10.0f);
	CHECK(panel.children()[0].right == 340.0f);

	panel.setPosition(glm::fvec2(0.0f), glm::fvec2(600.0f, 400.0f));
	panel.layout();

	// One edge: the margin survives, the size does not stretch.
	CHECK(fixed->topLeft() == glm::fvec2(10.0f, 10.0f));
	CHECK(fixed->bottomRight() == glm::fvec2(60.0f, 40.0f));
	// Two opposite edges: both margins survive, so the child stretches.
	CHECK(stretched->topLeft() == glm::fvec2(100.0f, 100.0f));
	CHECK(stretched->bottomRight() == glm::fvec2(400.0f, 250.0f));
	// Right/bottom only: the child moves with the corner and keeps its size.
	CHECK(corner->topLeft() == glm::fvec2(500.0f, 300.0f));
	CHECK(corner->bottomRight() == glm::fvec2(580.0f, 380.0f));
	// No anchor: the panel leaves it alone.
	CHECK(free->topLeft() == glm::fvec2(200.0f, 120.0f));
	CHECK(free->bottomRight() == glm::fvec2(260.0f, 180.0f));
}

TEST_CASE("An anchor can be added after placement and recaptured", "[gui][anchor]")
{
	AnchorPanel panel;
	panel.setPosition(glm::fvec2(0.0f), glm::fvec2(400.0f, 300.0f));
	auto child = std::make_shared<Label>();
	child->setPosition(glm::fvec2(50.0f, 50.0f), glm::fvec2(100.0f, 90.0f));
	const int index = panel.addChild(child, 0);

	// Anchoring after placement captures the margins where the child actually is.
	panel.setChildAnchors(index, Anchor::Left | Anchor::Top);
	panel.setPosition(glm::fvec2(0.0f), glm::fvec2(600.0f, 400.0f));
	panel.layout();
	CHECK(child->topLeft() == glm::fvec2(50.0f, 50.0f));
	CHECK(child->bottomRight() == glm::fvec2(100.0f, 90.0f));

	// Moving the child then recapturing records the new margins; a resize preserves them.
	child->setPosition(glm::fvec2(150.0f, 120.0f), glm::fvec2(200.0f, 160.0f));
	panel.recaptureMargins(index);
	panel.setPosition(glm::fvec2(0.0f), glm::fvec2(700.0f, 500.0f));
	panel.layout();
	CHECK(child->topLeft() == glm::fvec2(150.0f, 120.0f));
	CHECK(child->bottomRight() == glm::fvec2(200.0f, 160.0f));
}

TEST_CASE("An anchor panel forwards presses and can paint a background", "[gui][anchor]")
{
	AnchorPanel panel;
	panel.setPosition(glm::fvec2(0.0f), glm::fvec2(300.0f, 200.0f));
	auto button = std::make_shared<Button>();
	button->setPosition(glm::fvec2(20.0f, 20.0f), glm::fvec2(120.0f, 60.0f));
	panel.addChild(button, Anchor::Left | Anchor::Top);
	int clicks = 0;
	button->clicked.connect([&clicks](AbstractButton*) { ++clicks; });

	CHECK(panel.onClick(glm::fvec2(50.0f, 40.0f), 0, 1, 1));
	CHECK(button->getFlag(WidgetStateFlag::Clicked));
	CHECK(panel.onClick(glm::fvec2(50.0f, 40.0f), 0, 0, 1));
	CHECK(clicks == 1);
	CHECK_FALSE(panel.onClick(glm::fvec2(2.0f, 2.0f), 0, 1, 1));

	std::vector<Widget*> yielded;
	panel.iterateOverChildren([&yielded](Renderable& child) {
		yielded.push_back(dynamic_cast<Widget*>(&child));
	});
	REQUIRE(yielded.size() == 1);
	CHECK(yielded[0] == button.get());
	CHECK_FALSE(panel.selectable());

	QuadRecorder renderer;
	panel.render(renderer);
	CHECK(renderer.quads.empty());
	AnchorPanelStyle style = panel.anchorPanelStyle();
	style.drawBackground = true;
	panel.setAnchorPanelStyle(style);
	panel.render(renderer);
	REQUIRE(renderer.quads.size() == 1);
	CHECK(renderer.quads[0].topLeft == glm::fvec2(0.0f, 0.0f));
	CHECK(renderer.quads[0].bottomRight == glm::fvec2(300.0f, 200.0f));

	CHECK(panel.removeChild(button.get()));
	CHECK_FALSE(panel.removeChild(button.get()));
	panel.clear();
	CHECK(panel.children().empty());
}
