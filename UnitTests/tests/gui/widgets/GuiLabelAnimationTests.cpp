/**
 * @file GuiLabelAnimationTests.cpp
 * @brief `Label` texture animation: the frame clock, the UV table and the end-of-table signal.
 */
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Controls/LteLabel.hpp>
#include <Lotte/Gui/Controls/LteWidgetAnimation.hpp>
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
	int finishedCount = 0;
	label.animationFinished.connect([&finishedCount] { ++finishedCount; });
	label.playAnimation();
	label.advance(0.1f);
	CHECK(label.animationFrame() == 1);
	CHECK(label.animationPlaying());
	label.advance(0.1f);
	CHECK(label.animationFrame() == 1);
	CHECK_FALSE(label.animationPlaying());
	CHECK(finishedCount == 1);
	label.advance(1.0f);
	CHECK(finishedCount == 1);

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

TEST_CASE("A widget animation graph drives several labels together", "[gui][label][animation][widget]")
{
	const std::vector<TextureCoordDuo> two = frames();
	auto graphA = std::make_shared<LabelAnimationGraph>();
	auto graphB = std::make_shared<LabelAnimationGraph>();
	for (const auto& graph : { graphA, graphB }) {
		graph->addState("idle", { two[0] }, 10.0f, true);
		graph->addState("run", { two[1] }, 0.1f, true);
	}
	auto labelA = std::make_shared<Label>();
	auto labelB = std::make_shared<Label>();
	labelA->setAnimationGraph(graphA);
	labelB->setAnimationGraph(graphB);

	WidgetAnimationGraph scene;
	int entered = 0;
	WidgetAnimationState idle;
	idle.name = "idle";
	idle.labels = { { labelA, "idle" }, { labelB, "idle" } };
	idle.enter = { [&entered] { ++entered; } };
	scene.addState(std::move(idle));
	WidgetAnimationState run;
	run.name = "run";
	run.labels = { { labelA, "run" }, { labelB, "run" } };
	run.enter = { [&entered] { ++entered; } };
	scene.addState(std::move(run));
	bool start = false;
	scene.addTransition("idle", "run", [&start] { return start; });

	REQUIRE(scene.setState("idle"));
	scene.play();
	CHECK(graphA->currentState() == "idle");
	CHECK(graphB->currentState() == "idle");
	CHECK(graphA->playing());
	CHECK(graphB->playing());
	CHECK(entered == 1);

	// One predicate moves both labels; the scene does not need to know how many there are.
	start = true;
	scene.advance(0.016f);
	CHECK(scene.currentState() == "run");
	CHECK(graphA->currentState() == "run");
	CHECK(graphB->currentState() == "run");
	CHECK(entered == 2);

	// A state with a duration reports its finish once and can stop the clock.
	WidgetAnimationState timed;
	timed.name = "timed";
	timed.seconds = 0.1f;
	scene.addState(std::move(timed));
	int finished = 0;
	scene.stateFinished.connect([&finished](const std::string&) { ++finished; });
	REQUIRE(scene.setState("timed"));
	scene.play();
	scene.advance(0.11f);
	CHECK(finished == 1);
	CHECK_FALSE(scene.playing());
}

TEST_CASE("A label can run a branching animation graph", "[gui][label][animation][graph]")
{
	auto graph = std::make_shared<LabelAnimationGraph>();
	const std::vector<TextureCoordDuo> two = frames();
	graph->addState("idle", { two[0] }, 10.0f, true);
	graph->addState("run", { two[1] }, 0.1f, false);
	graph->addState("done", { two[0] }, 0.1f, true);
	bool start = false;
	graph->addTransition("idle", "run", [&start] { return start; });
	graph->addTransition("run", "done", [] { return true; }, true);

	Label label;
	label.setPosition(glm::fvec2(0.0f), glm::fvec2(20.0f, 20.0f));
	label.setBinding(GuiTextureBinding { 9u, 0u });
	label.setAnimationGraph(graph);
	REQUIRE(label.animationGraph() == graph);
	REQUIRE(graph->setState("idle"));
	std::vector<std::string> states;
	int finishedCount = 0;
	label.animationStateChanged.connect([&states](const std::string& state) { states.push_back(state); });
	label.animationFinished.connect([&finishedCount] { ++finishedCount; });

	label.playAnimation();
	CHECK(label.animationPlaying());
	LabelRenderer renderer;
	label.render(renderer);
	REQUIRE(renderer.quads.size() == 1u);
	CHECK(renderer.quads[0].uv[0] == two[0].first);

	// The host condition branches from idle to run without waiting for idle's 10 s frame.
	start = true;
	label.advance(0.1f);
	REQUIRE(graph->currentState() == "run");
	CHECK(states == std::vector<std::string>{ "run" });
	renderer.quads.clear();
	label.render(renderer);
	REQUIRE(renderer.quads.size() == 1u);
	CHECK(renderer.quads[0].uv[0] == two[1].first);

	// run is a one-frame non-looping clip; its finish transition goes to done and continues.
	label.advance(0.1f);
	CHECK(graph->currentState() == "done");
	CHECK(finishedCount == 1);
	CHECK(label.animationPlaying());
	CHECK(states == std::vector<std::string>{ "run", "done" });
}
