/**
 * @file GuiTier3Tests.cpp
 * @brief Tier 3 tests for HUD anchoring, screen stack, WindowDesktop, focus scope,
 *        input prompt glyphs, MML action tags, and world-space HUD projection.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/GFX/LteCamera.hpp>
#include <Lotte/Gui/Controls/LteButton.hpp>
#include <Lotte/Gui/Controls/LteWindowFrame.hpp>
#include <Lotte/Gui/Core/LteFocusRouter.hpp>
#include <Lotte/Gui/Core/LteGuiRootNode.hpp>
#include <Lotte/Gui/Core/LteGuiViewport.hpp>
#include <Lotte/Gui/Core/LteHudLayout.hpp>
#include <Lotte/Gui/Core/LteInputPrompts.hpp>
#include <Lotte/Gui/Core/LteScreenStack.hpp>
#include <Lotte/Gui/Core/LteWindowDesktop.hpp>
#include <Lotte/Gui/Core/LteWorldHud.hpp>
#include <Lotte/Text/LteMml.hpp>
#include <Lotte/Text/LteRichText.hpp>
#include <glm/gtc/constants.hpp>
#include <memory>
#include <string>
#include <vector>

namespace {

using namespace Lotte::Gui;

/** @brief Minimal selectable widget recording clicks, keys, and timed updates. */
class TestWidget final : public Widget {
public:
	explicit TestWidget(glm::fvec2 tl = glm::fvec2(0.0f), glm::fvec2 br = glm::fvec2(100.0f, 40.0f))
	{
		setPosition(tl, br);
		setFlag(true, WidgetStateFlag::Enabled);
	}

	bool selectable_ = true;
	bool consumeClicks = true;
	bool consumeKeys = false;
	int clickCount = 0;
	int keyCount = 0;
	float updatedSeconds = 0.0f;
	std::vector<std::shared_ptr<Widget>> children;

	bool selectable() const noexcept override { return selectable_; }

	bool onClick(const glm::fvec2& offset, std::uint8_t button,
		     std::uint8_t state, std::uint8_t clicks) override
	{
		for (auto it = children.rbegin(); it != children.rend(); ++it) {
			if (*it && (*it)->visible() && (*it)->contains(offset)) {
				if ((*it)->onClick(offset, button, state, clicks)) {
					return true;
				}
			}
		}
		++clickCount;
		return consumeClicks;
	}

	bool keyPress(const KeyEvent&) override
	{
		++keyCount;
		return consumeKeys;
	}

	void render(GuiRenderer& renderer) override
	{
		ColouredQuad quad;
		quad.topLeft = topLeft();
		quad.bottomRight = bottomRight();
		quad.colour = glm::fvec4(0.2f, 0.4f, 0.6f, 1.0f);
		renderer.render(quad);
	}

	void iterateOverChildren(const ChildIterator& it) override
	{
		for (const auto& child : children) {
			if (child) it(*child);
		}
	}

	void iterateOverChildren(const ConstChildIterator& it) const override
	{
		for (const auto& child : children) {
			if (child) it(*child);
		}
	}

	void timedUpdate(float deltaSeconds) override
	{
		updatedSeconds += deltaSeconds;
	}
};

/** @brief Minimal recording renderer for scrim and blur assertions. */
class RecordingGuiRenderer final : public GuiRenderer {
public:
	std::vector<ColouredQuad> colouredQuads;
	std::vector<GuiEffectQuad> effectQuads;

	void render(const ColouredQuad& q) override { colouredQuads.push_back(q); }
	void render(const GradientQuad&) override {}
	void render(const ColouredTriangle&) override {}
	void render(const GradientTriangle&) override {}
	void render(const ColouredLine&) override {}
	void render(const GradientLine&) override {}
	void render(const TexturedQuad&) override {}
	void render(const ColouredTexturedQuad&) override {}
	void render(const GradientTexturedQuad&) override {}
	void render(const ColouredTexturedQuadCorners&) override {}
	void render(const GuiEffectQuad& q) override { effectQuads.push_back(q); }
	void flush() override {}
};

} // namespace

TEST_CASE("HUD layout anchors and overscan safe areas resolve accurately", "[gui][tier3][hud]")
{
	const Lotte::Gfx::PixelRect vp{ 0.0f, 0.0f, 1280.0f, 720.0f };
	const SafeAreaInsets safe5 = SafeAreaInsets::uniformFraction(0.05f);

	const Lotte::Gfx::PixelRect safeRect = safe5.apply(vp);
	CHECK(safeRect.x == Catch::Approx(64.0f));
	CHECK(safeRect.y == Catch::Approx(36.0f));
	CHECK(safeRect.width == Catch::Approx(1152.0f));
	CHECK(safeRect.height == Catch::Approx(648.0f));

	SECTION("Point anchors respect safe area and optional UI scaling")
	{
		HudPlacement topLeft;
		topLeft.anchor = ViewportAnchor::TopLeft;
		topLeft.size = glm::fvec2(200.0f, 40.0f);
		topLeft.offset = glm::fvec2(10.0f, 8.0f);
		topLeft.scaleWithViewport = true;
		const Lotte::Gfx::PixelRect r = resolveHudRect(vp, 1.5f, topLeft, safe5);
		CHECK(r.x == Catch::Approx(64.0f + 15.0f));
		CHECK(r.y == Catch::Approx(36.0f + 12.0f));
		CHECK(r.width == Catch::Approx(300.0f));
		CHECK(r.height == Catch::Approx(60.0f));

		HudPlacement bottomRight;
		bottomRight.anchor = ViewportAnchor::BottomRight;
		bottomRight.size = glm::fvec2(160.0f, 60.0f);
		bottomRight.offset = glm::fvec2(10.0f, 12.0f);
		bottomRight.scaleWithViewport = false;
		const Lotte::Gfx::PixelRect br = resolveHudRect(vp, 2.0f, bottomRight, safe5);
		CHECK(br.x == Catch::Approx(safeRect.right() - 160.0f - 10.0f));
		CHECK(br.y == Catch::Approx(safeRect.bottom() - 60.0f - 12.0f));
		CHECK(br.width == Catch::Approx(160.0f));
		CHECK(br.height == Catch::Approx(60.0f));

		HudPlacement center;
		center.anchor = ViewportAnchor::Center;
		center.size = glm::fvec2(200.0f, 100.0f);
		center.respectSafeArea = false;
		center.scaleWithViewport = false;
		const Lotte::Gfx::PixelRect c = resolveHudRect(vp, 1.0f, center, safe5);
		CHECK(c.x == Catch::Approx(540.0f));
		CHECK(c.y == Catch::Approx(310.0f));

		HudPlacement bottomCenter;
		bottomCenter.anchor = ViewportAnchor::BottomCenter;
		bottomCenter.size = glm::fvec2(400.0f, 48.0f);
		bottomCenter.offset = glm::fvec2(0.0f, 16.0f);
		bottomCenter.respectSafeArea = false;
		bottomCenter.scaleWithViewport = false;
		const Lotte::Gfx::PixelRect bc = resolveHudRect(vp, 1.0f, bottomCenter, safe5);
		CHECK(bc.x == Catch::Approx(440.0f));
		CHECK(bc.y == Catch::Approx(720.0f - 48.0f - 16.0f));
	}

	SECTION("Edge-stretch MenuBar spans widescreen while CanvasRect stays centered 4:3")
	{
		ViewportSettings settings;
		settings.canvas = glm::fvec2(800.0f, 600.0f);
		GuiViewport viewport(settings, glm::fvec2(1280.0f, 720.0f));

		HudPlacement menuBar;
		menuBar.anchor = ViewportAnchor::TopStretch;
		menuBar.size = glm::fvec2(0.0f, 30.0f);
		menuBar.respectSafeArea = false;
		menuBar.scaleWithViewport = false;
		const Lotte::Gfx::PixelRect barRect = resolveHudRect(viewport, menuBar, safe5);
		CHECK(barRect.x == Catch::Approx(0.0f));
		CHECK(barRect.y == Catch::Approx(0.0f));
		CHECK(barRect.width == Catch::Approx(1280.0f));
		CHECK(barRect.height == Catch::Approx(30.0f));

		const glm::fvec2 canvasZero = viewport.toPixels(glm::fvec2(0.0f));
		CHECK(canvasZero.x > 0.0f);

		HudPlacement bottomStretch;
		bottomStretch.anchor = ViewportAnchor::BottomStretch;
		bottomStretch.size = glm::fvec2(0.0f, 24.0f);
		bottomStretch.margins = glm::fvec4(20.0f, 0.0f, 40.0f, 0.0f);
		bottomStretch.offset = glm::fvec2(0.0f, 10.0f);
		bottomStretch.scaleWithViewport = false;
		bottomStretch.respectSafeArea = false;
		const Lotte::Gfx::PixelRect bs = resolveHudRect(viewport, bottomStretch);
		CHECK(bs.x == Catch::Approx(20.0f));
		CHECK(bs.width == Catch::Approx(1220.0f));
		CHECK(bs.y == Catch::Approx(720.0f - 24.0f - 10.0f));

		HudPlacement leftStretch;
		leftStretch.anchor = ViewportAnchor::LeftStretch;
		leftStretch.size = glm::fvec2(48.0f, 0.0f);
		leftStretch.margins = glm::fvec4(0.0f, 30.0f, 0.0f, 20.0f);
		leftStretch.scaleWithViewport = false;
		leftStretch.respectSafeArea = false;
		const Lotte::Gfx::PixelRect ls = resolveHudRect(viewport, leftStretch);
		CHECK(ls.x == Catch::Approx(0.0f));
		CHECK(ls.y == Catch::Approx(30.0f));
		CHECK(ls.width == Catch::Approx(48.0f));
		CHECK(ls.height == Catch::Approx(670.0f));

		HudPlacement rightStretch;
		rightStretch.anchor = ViewportAnchor::RightStretch;
		rightStretch.size = glm::fvec2(64.0f, 0.0f);
		rightStretch.offset = glm::fvec2(8.0f, 0.0f);
		rightStretch.scaleWithViewport = false;
		rightStretch.respectSafeArea = false;
		const Lotte::Gfx::PixelRect rs = resolveHudRect(viewport, rightStretch);
		CHECK(rs.x == Catch::Approx(1280.0f - 64.0f - 8.0f));
		CHECK(rs.height == Catch::Approx(720.0f));

		HudPlacement fill;
		fill.anchor = ViewportAnchor::Fill;
		fill.margins = glm::fvec4(10.0f, 20.0f, 30.0f, 40.0f);
		fill.scaleWithViewport = false;
		fill.respectSafeArea = false;
		const Lotte::Gfx::PixelRect fl = resolveHudRect(viewport, fill);
		CHECK(fl.x == Catch::Approx(10.0f));
		CHECK(fl.y == Catch::Approx(20.0f));
		CHECK(fl.width == Catch::Approx(1240.0f));
		CHECK(fl.height == Catch::Approx(660.0f));
	}

	SECTION("Pixel safe-area insets clamp cleanly when larger than viewport")
	{
		const SafeAreaInsets huge = SafeAreaInsets::uniformPixels(500.0f);
		const Lotte::Gfx::PixelRect clamped = huge.apply(Lotte::Gfx::PixelRect{ 0.0f, 0.0f, 200.0f, 100.0f });
		CHECK(clamped.width == Catch::Approx(0.0f));
		CHECK(clamped.height == Catch::Approx(0.0f));
	}
}

TEST_CASE("ScreenStack manages lifecycle, capture modes, scrims and input routing", "[gui][tier3][screen]")
{
	ScreenStack stack;
	stack.setViewportBounds(Lotte::Gfx::PixelRect{ 0.0f, 0.0f, 1280.0f, 720.0f });
	FocusRouter router;
	stack.setFocusRouter(&router);

	std::vector<std::string> log;
	std::vector<InputCaptureMode> modeEvents;
	(void)stack.inputModeChanged.connect([&](InputCaptureMode m) { modeEvents.push_back(m); });

	CHECK(stack.empty());
	CHECK(stack.effectiveInputMode() == InputCaptureMode::GameOnly);
	CHECK_FALSE(stack.shouldPauseGame());

	auto hudRoot = std::make_shared<TestWidget>(glm::fvec2(0.0f), glm::fvec2(1280.0f, 720.0f));
	auto invRoot = std::make_shared<TestWidget>(glm::fvec2(100.0f, 100.0f), glm::fvec2(500.0f, 400.0f));
	auto invBtn = std::make_shared<TestWidget>(glm::fvec2(120.0f, 120.0f), glm::fvec2(220.0f, 160.0f));
	invRoot->children.push_back(invBtn);
	auto pauseRoot = std::make_shared<TestWidget>(glm::fvec2(400.0f, 200.0f), glm::fvec2(880.0f, 520.0f));

	ScreenEntry hud;
	hud.id = "hud";
	hud.root = hudRoot;
	hud.inputMode = InputCaptureMode::GameOnly;
	hud.modal = false;
	hud.onEnter = [&] { log.push_back("hud:enter"); };
	hud.onPause = [&] { log.push_back("hud:pause"); };
	hud.onResume = [&] { log.push_back("hud:resume"); };
	hud.onExit = [&] { log.push_back("hud:exit"); };
	stack.push(hud);

	CHECK(stack.effectiveInputMode() == InputCaptureMode::GameOnly);
	CHECK_FALSE(stack.routeClick(glm::fvec2(10.0f, 10.0f), 1, 1, 1));
	CHECK(hudRoot->clickCount == 0);

	ScreenEntry inv;
	inv.id = "inventory";
	inv.root = invRoot;
	inv.inputMode = InputCaptureMode::UiOverGame;
	inv.modal = true;
	inv.transparentBackdrop = true;
	inv.onEnter = [&] { log.push_back("inv:enter"); };
	inv.onPause = [&] { log.push_back("inv:pause"); };
	inv.onResume = [&] { log.push_back("inv:resume"); };
	inv.onExit = [&] { log.push_back("inv:exit"); };
	stack.push(inv);

	CHECK(stack.effectiveInputMode() == InputCaptureMode::UiOverGame);
	CHECK(router.scopeRoot() == invRoot.get());
	CHECK(stack.visibleScreens().size() == 2);
	CHECK(stack.routeClick(glm::fvec2(150.0f, 140.0f), 1, 1, 1));
	CHECK(invBtn->clickCount == 1);
	CHECK_FALSE(stack.routeClick(glm::fvec2(900.0f, 600.0f), 1, 1, 1));

	ScreenEntry pause;
	pause.id = "pause";
	pause.root = pauseRoot;
	pause.inputMode = InputCaptureMode::UiOnly;
	pause.modal = true;
	pause.transparentBackdrop = true;
	pause.pauseGame = true;
	pause.scrimColour = glm::fvec4(0.0f, 0.0f, 0.0f, 0.6f);
	pause.blurBackdrop = true;
	pause.blurRadius = 3.0f;
	pause.onEnter = [&] { log.push_back("pause:enter"); };
	pause.onExit = [&] { log.push_back("pause:exit"); };
	stack.push(pause);

	CHECK(stack.effectiveInputMode() == InputCaptureMode::UiOnly);
	CHECK(stack.shouldPauseGame());
	CHECK(router.scopeRoot() == pauseRoot.get());
	CHECK(stack.routeClick(glm::fvec2(150.0f, 140.0f), 1, 1, 1));
	CHECK(invBtn->clickCount == 1);
	CHECK(invRoot->clickCount == 0);

	stack.setBackdropTexture(GuiTextureBinding{ 42, 1 }, glm::fvec2(1.0f / 1280.0f, 1.0f / 720.0f));
	RecordingGuiRenderer renderer;
	stack.render(renderer);
	CHECK(renderer.effectQuads.size() == 1);
	CHECK(renderer.effectQuads[0].kind == GuiEffectKind::BackdropBlur);
	CHECK(renderer.colouredQuads.size() == 4); // hud, inv, scrim, pause

	stack.update(0.25f);
	CHECK(hudRoot->updatedSeconds == Catch::Approx(0.25f));
	CHECK(pauseRoot->updatedSeconds == Catch::Approx(0.25f));

	REQUIRE(stack.popTo("hud"));
	CHECK(stack.depth() == 1);
	CHECK(stack.effectiveInputMode() == InputCaptureMode::GameOnly);
	CHECK_FALSE(stack.shouldPauseGame());

	stack.replace(ScreenEntry{ "title", pauseRoot, InputCaptureMode::UiOnly, true, false, false, {}, false, 0.0f,
				   [&] { log.push_back("title:enter"); }, {}, {}, {} });
	CHECK(stack.top()->id == "title");
	CHECK(stack.visibleScreens().size() == 1);

	stack.clear();
	CHECK(stack.empty());
	CHECK(router.scopeRoot() == nullptr);
	CHECK(modeEvents.size() == 5);
}

TEST_CASE("WindowFrame snapping, pinning, WindowDesktop and layout persistence", "[gui][tier3][window]")
{
	RootNode root;
	WindowDesktop desktop(&root);
	desktop.setWorkspaceBounds(Lotte::Gfx::PixelRect{ 0.0f, 0.0f, 1000.0f, 700.0f });
	desktop.setSnapDistance(12.0f);

	auto winA = std::make_shared<WindowFrame>("Inventory");
	winA->setPosition(glm::fvec2(100.0f, 100.0f), glm::fvec2(300.0f, 300.0f));
	auto winB = std::make_shared<WindowFrame>("Minimap");
	winB->setPosition(glm::fvec2(500.0f, 100.0f), glm::fvec2(700.0f, 300.0f));
	winB->setPinned(true);

	REQUIRE(desktop.addWindow("inventory", winA));
	REQUIRE(desktop.addWindow("minimap", winB));
	CHECK_FALSE(desktop.addWindow("inventory", winB));

	WindowFrame* lastActivated = nullptr;
	int activateEvents = 0;
	(void)desktop.activeWindowChanged.connect([&](WindowFrame* w) {
		lastActivated = w;
		++activateEvents;
	});

	// Click title bar of winA to activate and raise.
	REQUIRE(winA->onClick(glm::fvec2(150.0f, 110.0f), 1, 1, 1));
	CHECK(winA->isActive());
	CHECK_FALSE(winB->isActive());
	CHECK(desktop.activeWindow() == winA.get());
	CHECK(lastActivated == winA.get());
	CHECK(activateEvents == 1);

	// Drag winA right edge near winB left edge (500): should snap winA right edge to 500 (left=300).
	winA->onPointerMove(glm::fvec2(342.0f, 110.0f));
	CHECK(winA->topLeft().x == Catch::Approx(300.0f));
	CHECK(winA->bottomRight().x == Catch::Approx(500.0f));
	REQUIRE(winA->onClick(glm::fvec2(342.0f, 110.0f), 1, 0, 1));

	// Grid snapping test.
	winA->setSnapDistance(0.0f);
	winA->setGridSize(25.0f);
	REQUIRE(winA->onClick(glm::fvec2(350.0f, 110.0f), 1, 1, 1));
	winA->onPointerMove(glm::fvec2(113.0f, 118.0f));
	CHECK(winA->topLeft().x == Catch::Approx(75.0f));
	CHECK(winA->topLeft().y == Catch::Approx(100.0f));
	REQUIRE(winA->onClick(glm::fvec2(113.0f, 118.0f), 1, 0, 1));

	// Morrowind-style HUD-only mode keeps pinned windows visible and hides unpinned ones.
	desktop.setHudOnlyMode(true);
	CHECK_FALSE(winA->visible());
	CHECK(winB->visible());
	desktop.setHudOnlyMode(false);
	CHECK(winA->visible());
	CHECK(winB->visible());

	// Snapshot and restore round-trip.
	winA->setCollapsed(true);
	winA->setZIndex(10);
	winB->setZIndex(20);
	const std::vector<WindowFrameState> saved = desktop.captureLayout();

	winA->setCollapsed(false);
	winA->setPosition(glm::fvec2(400.0f, 400.0f), glm::fvec2(620.0f, 620.0f));
	winB->setPinned(false);
	desktop.applyLayout(saved);

	CHECK(winA->isCollapsed());
	CHECK(winA->topLeft().x == Catch::Approx(75.0f));
	CHECK(winB->isPinned());
	CHECK(winA->zIndex() == 10);
	CHECK(winB->zIndex() == 20);

	// Clamping to smaller workspace.
	desktop.setWorkspaceBounds(Lotte::Gfx::PixelRect{ 0.0f, 0.0f, 400.0f, 300.0f });
	CHECK(winB->bottomRight().x <= 400.0f + 1e-3f);
	CHECK(winB->bottomRight().y <= 300.0f + 1e-3f);
}

TEST_CASE("FocusRouter scope traps navigation and InputPromptRegistry hot-swaps MML", "[gui][tier3][input]")
{
	SECTION("Focus scope boundary traps Tab and directional navigation")
	{
		TestWidget outside(glm::fvec2(0.0f, 0.0f), glm::fvec2(100.0f, 40.0f));
		TestWidget modal(glm::fvec2(200.0f, 100.0f), glm::fvec2(600.0f, 400.0f));
		modal.selectable_ = false;
		auto m1 = std::make_shared<TestWidget>(glm::fvec2(220.0f, 120.0f), glm::fvec2(320.0f, 160.0f));
		auto m2 = std::make_shared<TestWidget>(glm::fvec2(360.0f, 120.0f), glm::fvec2(460.0f, 160.0f));
		modal.children.push_back(m1);
		modal.children.push_back(m2);

		FocusRouter router;
		router.setRoots({ &outside, &modal });
		CHECK(router.setFocus(&outside));
		CHECK(router.focused() == &outside);

		router.setScopeRoot(&modal);
		CHECK(router.focused() == nullptr);
		CHECK(router.focusFirst());
		CHECK(router.focused() == m1.get());
		CHECK(router.focusDirection(FocusDirection::Right, false));
		CHECK(router.focused() == m2.get());
		CHECK_FALSE(router.focusDirection(FocusDirection::Left, false) == false);
		CHECK(router.focused() == m1.get());
		CHECK(router.focusNext(true, true));
		CHECK(router.focused() == m2.get());
		CHECK(router.focusNext(true, true));
		CHECK(router.focused() == m1.get());
	}

	SECTION("InputPromptRegistry expands plain text and MML tags without eating brackets")
	{
		InputPromptRegistry prompts;
		prompts.bindAction("interact", InputDeviceKind::KeyboardMouse, { "[E]", "key_e" });
		prompts.bindActionText("interact", InputDeviceKind::GamepadGeneric, "(Btn0)");
		prompts.bindAction("interact", InputDeviceKind::GamepadXbox, { "(A)", "xbox_a" });
		prompts.bindAction("interact", InputDeviceKind::GamepadPlayStation, { "(Cross)", "ps_cross" });

		int deviceChanges = 0;
		(void)prompts.deviceChanged.connect([&](InputDeviceKind) { ++deviceChanges; });

		CHECK(prompts.expandText("Press [action:interact] or [action:unknown]")
		      == "Press [E] or [action:unknown]");

		prompts.setActiveDevice(InputDeviceKind::GamepadXbox);
		CHECK(deviceChanges == 1);
		CHECK(prompts.expandText("Press [ACTION:Interact]") == "Press (A)");

		prompts.setActiveDevice(InputDeviceKind::GamepadNintendo);
		CHECK(prompts.resolve("interact")->text == "(Btn0)");

		prompts.setActiveDevice(InputDeviceKind::KeyboardMouse);
		Lotte::Text::RichTextProcessor processor;
		Lotte::Text::MmlParser parser(&processor);
		parser.setActionResolver(prompts.makeMmlActionResolver());
		parser.parse("Press [b][action:interact][/b] now");
		processor.flush();

		std::u32string combined;
		bool sawBoldBracketE = false;
		for (const Lotte::Text::TextRun& run : processor.getRuns()) {
			combined += run.text;
			if (run.attributes.bold && run.text == U"[E]") {
				sawBoldBracketE = true;
			}
		}
		CHECK(combined == U"Press [E] now");
		CHECK(sawBoldBracketE);

		prompts.setActiveDevice(InputDeviceKind::GamepadPlayStation);
		Lotte::Text::RichTextProcessor psProcessor;
		Lotte::Text::MmlParser psParser(&psProcessor);
		psParser.setActionResolver(prompts.makeMmlActionResolver());
		psParser.parse("Press [action:interact] to talk");
		psProcessor.flush();
		std::u32string psCombined;
		for (const Lotte::Text::TextRun& run : psProcessor.getRuns()) {
			psCombined += run.text;
		}
		CHECK(psCombined == U"Press (Cross) to talk");
	}
}

TEST_CASE("World-space HUD projection handles both backends and behind-camera points", "[gui][tier3][worldhud]")
{
	const Lotte::Gfx::PixelRect vp{ 0.0f, 0.0f, 1280.0f, 720.0f };
	const float fov = glm::radians(60.0f);
	const float aspect = vp.width / vp.height;

	Lotte::Gfx::Camera glCam(Lotte::Gfx::ClipSpaceConventions::fromYAxis(Kld::ClipSpaceYAxis::Up));
	glCam.lookAt(glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3(0.0f, 0.0f, -10.0f));
	glCam.setPerspective(fov, aspect, 0.1f, 500.0f);

	Lotte::Gfx::Camera vkCam(Lotte::Gfx::ClipSpaceConventions::fromYAxis(Kld::ClipSpaceYAxis::Down));
	vkCam.lookAt(glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3(0.0f, 0.0f, -10.0f));
	vkCam.setPerspective(fov, aspect, 0.1f, 500.0f);

	SECTION("Point dead ahead maps to exact center on both GL and Vulkan")
	{
		const ProjectedHudPoint pGl = projectWorldToHud(glm::vec3(0.0f, 0.0f, -10.0f), glCam, vp);
		const ProjectedHudPoint pVk = projectWorldToHud(glm::vec3(0.0f, 0.0f, -10.0f), vkCam, vp);
		REQUIRE(pGl.valid);
		CHECK(pGl.inFront);
		CHECK(pGl.onScreen);
		CHECK(pGl.screenPosition.x == Catch::Approx(640.0f));
		CHECK(pGl.screenPosition.y == Catch::Approx(360.0f));
		CHECK(pVk.screenPosition.x == Catch::Approx(pGl.screenPosition.x));
		CHECK(pVk.screenPosition.y == Catch::Approx(pGl.screenPosition.y));
	}

	SECTION("Quadrants match screen coordinates (+x right, +y down)")
	{
		const ProjectedHudPoint rightUp = projectWorldToHud(glm::vec3(3.0f, 2.0f, -10.0f), glCam, vp);
		CHECK(rightUp.onScreen);
		CHECK(rightUp.screenPosition.x > 640.0f);
		CHECK(rightUp.screenPosition.y < 360.0f);

		const ProjectedHudPoint leftDown = projectWorldToHud(glm::vec3(-3.0f, -2.0f, -10.0f), vkCam, vp);
		CHECK(leftDown.onScreen);
		CHECK(leftDown.screenPosition.x < 640.0f);
		CHECK(leftDown.screenPosition.y > 360.0f);
	}

	SECTION("Off-screen point in front clamps to inset border")
	{
		const ProjectedHudPoint farRight = projectWorldToHud(glm::vec3(100.0f, 0.0f, -10.0f), glCam, vp, 20.0f);
		CHECK(farRight.inFront);
		CHECK_FALSE(farRight.onScreen);
		CHECK(farRight.clampedPosition.x == Catch::Approx(1260.0f));
		CHECK(farRight.clampedPosition.y == Catch::Approx(360.0f));
		CHECK(farRight.edgeNormal.x == Catch::Approx(1.0f));
	}

	SECTION("Behind-and-right point stays on right edge without perspective mirroring")
	{
		const ProjectedHudPoint behindRight = projectWorldToHud(glm::vec3(10.0f, 0.0f, 5.0f), glCam, vp, 20.0f);
		CHECK_FALSE(behindRight.inFront);
		CHECK_FALSE(behindRight.onScreen);
		CHECK(behindRight.clampedPosition.x == Catch::Approx(1260.0f));
		CHECK(behindRight.edgeNormal.x > 0.9f);

		const ProjectedHudPoint deadBehind = projectWorldToHud(glm::vec3(0.0f, 0.0f, 10.0f), glCam, vp, 20.0f);
		CHECK_FALSE(deadBehind.inFront);
		CHECK_FALSE(deadBehind.onScreen);
		CHECK(deadBehind.clampedPosition.x == Catch::Approx(640.0f));
		CHECK(deadBehind.clampedPosition.y == Catch::Approx(700.0f));
	}

	SECTION("Relative compass bearings match cardinal directions")
	{
		const glm::vec3 pos(0.0f);
		const glm::vec3 fwd(0.0f, 0.0f, -1.0f);
		CHECK(computeRelativeBearingRadians(pos, fwd, glm::vec3(0.0f, 0.0f, -10.0f))
		      == Catch::Approx(0.0f).margin(1e-4f));
		CHECK(computeRelativeBearingRadians(pos, fwd, glm::vec3(10.0f, 0.0f, 0.0f))
		      == Catch::Approx(glm::half_pi<float>()).margin(1e-4f));
		CHECK(computeRelativeBearingRadians(pos, fwd, glm::vec3(-10.0f, 0.0f, 0.0f))
		      == Catch::Approx(-glm::half_pi<float>()).margin(1e-4f));
		CHECK(std::abs(computeRelativeBearingRadians(pos, fwd, glm::vec3(0.0f, 0.0f, 10.0f)))
		      == Catch::Approx(glm::pi<float>()).margin(1e-4f));
	}
}
