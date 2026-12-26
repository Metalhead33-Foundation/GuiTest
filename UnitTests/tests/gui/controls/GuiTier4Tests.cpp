/**
 * @file GuiTier4Tests.cpp
 * @brief Tier 4 tests for ItemSlot/SlotGrid/Paperdoll, rich ToolTipCard, RadialMenu,
 *        CompassStrip, TacticalMapCanvas, ResourceBar, ModelPreview, DialogueView/LogView,
 *        OptionCycler/KeyBindButton, and NodeGraphCanvas.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Controls/LteCompassStrip.hpp>
#include <Lotte/Gui/Controls/LteDialogueView.hpp>
#include <Lotte/Gui/Controls/LteGameOptions.hpp>
#include <Lotte/Gui/Controls/LteItemSlot.hpp>
#include <Lotte/Gui/Controls/LteModelPreview.hpp>
#include <Lotte/Gui/Controls/LteNodeGraphCanvas.hpp>
#include <Lotte/Gui/Controls/LteRadialMenu.hpp>
#include <Lotte/Gui/Controls/LteResourceBar.hpp>
#include <Lotte/Gui/Controls/LteTacticalMap.hpp>
#include <Lotte/Gui/Controls/LteToolTip.hpp>
#include <Lotte/Gui/Core/LteFocusRouter.hpp>
#include <Lotte/Gui/Core/LteInputPrompts.hpp>
#include <glm/gtc/constants.hpp>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

namespace {

using namespace Lotte::Gui;

/** @brief Recording GuiRenderer capturing Tier 1–4 primitives, transforms, clips and blend modes. */
class Tier4Recorder final : public GuiRenderer {
public:
	std::vector<ColouredQuad> colouredQuads;
	std::vector<ColouredLine> lines;
	std::vector<ColouredTexturedQuad> texturedQuads;
	std::vector<SdfRect> sdfRects;
	std::vector<SdfArc> sdfArcs;
	int transformPushCount = 0;
	int transformPopCount = 0;
	int additivePushCount = 0;
	int blendPopCount = 0;
	int clipPushCount = 0;
	int clipPopCount = 0;
	std::vector<GuiBlendMode> blendStack { GuiBlendMode::Alpha };

	bool supportsClipping() const noexcept override { return true; }
	void pushClip(const Lotte::Gfx::PixelRect&) override { ++clipPushCount; }
	void popClip() override { ++clipPopCount; }
	void pushTransform(const glm::fmat3&) override { ++transformPushCount; }
	void popTransform() override { ++transformPopCount; }
	void pushBlendMode(GuiBlendMode mode) override
	{
		blendStack.push_back(mode);
		if (mode == GuiBlendMode::Additive) ++additivePushCount;
	}
	void popBlendMode() override
	{
		if (blendStack.size() > 1) blendStack.pop_back();
		++blendPopCount;
	}
	GuiBlendMode blendMode() const noexcept override { return blendStack.back(); }

	void render(const ColouredQuad& q) override { colouredQuads.push_back(q); }
	void render(const GradientQuad&) override {}
	void render(const ColouredTriangle&) override {}
	void render(const GradientTriangle&) override {}
	void render(const ColouredLine& l) override { lines.push_back(l); }
	void render(const GradientLine&) override {}
	void render(const TexturedQuad&) override {}
	void render(const ColouredTexturedQuad& q) override { texturedQuads.push_back(q); }
	void render(const GradientTexturedQuad&) override {}
	void render(const ColouredTexturedQuadCorners&) override {}
	void render(const SdfRect& r) override { sdfRects.push_back(r); }
	void render(const SdfArc& a) override { sdfArcs.push_back(a); }
	void flush() override {}
};

/** @brief Mock RenderSurface tracking resize and render prepass calls. */
class MockRenderSurface final : public Lotte::Gfx::RenderSurface {
public:
	bool valid = true;
	glm::uvec2 currentSize { 128, 128 };
	Kld::HandleId imageHandle = 77;
	std::uint64_t rev = 1;
	int renderCalls = 0;
	int resizeCalls = 0;

	bool isValid() const noexcept override { return valid; }
	glm::uvec2 size() const noexcept override { return currentSize; }
	void resize(glm::uvec2 size) override
	{
		currentSize = size;
		++resizeCalls;
		++rev;
		++imageHandle;
	}
	void render() override { ++renderCalls; }
	Kld::HandleId presentImage() const noexcept override { return imageHandle; }
	std::uint64_t revision() const noexcept override { return rev; }
};

} // namespace

TEST_CASE("ItemSlot, SlotGrid and Paperdoll handle filters, drag-drop and 2D focus", "[gui][tier4][inventory]")
{
	DragDropManager dragDrop;
	SlotGrid grid(2, 2, glm::fvec2(60.0f, 60.0f), 8.0f);
	grid.setPosition(glm::fvec2(20.0f, 20.0f), glm::fvec2(200.0f, 200.0f));
	grid.setDragDropManager(&dragDrop);

	Paperdoll doll;
	doll.setPosition(glm::fvec2(260.0f, 20.0f), glm::fvec2(460.0f, 280.0f));
	doll.setDragDropManager(&dragDrop);
	auto helmSlot = doll.addEquipmentSlot("helm", glm::fvec2(0.5f, 0.2f), glm::fvec2(56.0f, 56.0f), { "helm" });
	auto weaponSlot = doll.addEquipmentSlot("weapon", glm::fvec2(0.2f, 0.5f), glm::fvec2(56.0f, 56.0f), { "weapon" });
	REQUIRE(helmSlot != nullptr);
	REQUIRE(weaponSlot != nullptr);

	auto swordSlot = grid.slot(0, 0);
	REQUIRE(swordSlot != nullptr);
	ItemSlotData sword;
	sword.itemId = "iron_sword";
	sword.itemTypeTag = "weapon";
	sword.stackCount = 3;
	sword.cooldownFraction = 0.5f;
	sword.durabilityFraction = 0.2f;
	sword.rarityColour = glm::fvec4(0.3f, 0.7f, 1.0f, 1.0f);
	swordSlot->setItem(sword);

	int activatedCount = 0;
	int secondaryCount = 0;
	int dropCount = 0;
	(void)swordSlot->activated.connect([&](ItemSlot*) { ++activatedCount; });
	(void)swordSlot->secondaryClicked.connect([&](ItemSlot*) { ++secondaryCount; });
	(void)weaponSlot->itemDropped.connect([&](ItemSlot*, const DataObject& data, DropEffects) {
		const auto p = parseItemSlotDataObject(data);
		REQUIRE(p.has_value());
		CHECK(p->itemId == "iron_sword");
		++dropCount;
	});

	// Click & right-click signals.
	CHECK(swordSlot->onClick(glm::fvec2(40.0f, 40.0f), 1, 1, 1));
	CHECK(swordSlot->onClick(glm::fvec2(40.0f, 40.0f), 1, 0, 1));
	CHECK(activatedCount == 1);
	CHECK(swordSlot->onClick(glm::fvec2(40.0f, 40.0f), 3, 1, 1));
	CHECK(swordSlot->onClick(glm::fvec2(40.0f, 40.0f), 3, 0, 1));
	CHECK(secondaryCount == 1);

	// Drag from sword slot onto incompatible helm slot (rejected), then onto weapon slot (accepted).
	CHECK(swordSlot->onClick(glm::fvec2(40.0f, 40.0f), 1, 1, 1));
	swordSlot->onPointerMove(glm::fvec2(55.0f, 40.0f));
	REQUIRE(dragDrop.isDragging());
	CHECK(dragDrop.dragMove(helmSlot.get(), glm::fvec2(10.0f, 10.0f)) == 0);
	CHECK(dragDrop.dragMove(weaponSlot.get(), glm::fvec2(10.0f, 10.0f)) != 0);
	CHECK(dragDrop.drop(weaponSlot.get(), glm::fvec2(10.0f, 10.0f)) == static_cast<DropEffects>(DropEffect::Move));
	CHECK(dropCount == 1);
	CHECK_FALSE(dragDrop.isDragging());

	// Render emits cooldown SdfArc, durability quads, and stack count text.
	Tier4Recorder rec;
	int textCalls = 0;
	swordSlot->setTextPainter([&](const TextBlock& b, GuiRenderer&) {
		CHECK(b.text == "3");
		++textCalls;
	});
	swordSlot->render(rec);
	CHECK(rec.sdfRects.size() == 1);
	CHECK(rec.sdfArcs.size() == 1);
	CHECK(rec.colouredQuads.size() >= 2);
	CHECK(textCalls == 1);

	// 2D directional focus navigation across SlotGrid.
	FocusRouter router;
	router.setRoots({ &grid });
	REQUIRE(router.setFocus(grid.slot(0, 0).get()));
	CHECK(router.focusDirection(FocusDirection::Right, false));
	CHECK(router.focused() == grid.slot(1, 0).get());
	CHECK(router.focusDirection(FocusDirection::Down, false));
	CHECK(router.focused() == grid.slot(1, 1).get());
}

TEST_CASE("ToolTip renders rich MML cards with stats and side-by-side comparison", "[gui][tier4][tooltip]")
{
	ToolTip tip;
	tip.setBounds(glm::fvec2(0.0f), glm::fvec2(800.0f, 600.0f));
	InputPromptRegistry prompts;
	prompts.bindActionText("equip", InputDeviceKind::KeyboardMouse, "[E]");
	tip.setActionResolver(prompts.makeMmlActionResolver());

	ToolTipCard primary;
	primary.title = "Dawnbreaker";
	primary.titleColour = glm::fvec4(1.0f, 0.8f, 0.2f, 1.0f);
	primary.subtitle = "One-Handed Sword";
	primary.stats = { { "Damage", "24" }, { "Weight", "10" } };
	primary.bodyMml = "Press [b][action:equip][/b] to equip.";
	primary.footer = "Value: 740";

	ToolTipCard equipped;
	equipped.title = "Iron Sword";
	equipped.stats = { { "Damage", "11" } };

	tip.showCard(primary, glm::fvec2(100.0f, 300.0f), glm::fvec2(160.0f, 360.0f), equipped);
	CHECK(tip.hasRichCard());
	CHECK(tip.isShown());
	CHECK(tip.primaryCardRect().width > 0.0f);
	CHECK(tip.comparisonCardRect().width > 0.0f);
	CHECK(tip.comparisonCardRect().x >= tip.primaryCardRect().right());
	CHECK(tip.comparisonCardRect().right() <= 800.0f);

	std::vector<std::string> painted;
	tip.setTextPainter([&](const TextBlock& b, GuiRenderer&) { painted.push_back(b.text); });
	Tier4Recorder rec;
	tip.render(rec);

	bool foundPrompt = false;
	for (const std::string& t : painted) {
		if (t == "[E]") foundPrompt = true;
	}
	CHECK(foundPrompt);

	tip.clearCard();
	CHECK_FALSE(tip.hasRichCard());
	CHECK_FALSE(tip.isShown());
}

TEST_CASE("RadialMenu handles mouse angle, deadzone, gamepad stick and keyboard", "[gui][tier4][radial]")
{
	RadialMenu menu;
	menu.setItems({
		{ "sword", "Sword", {}, {}, glm::fvec4(1.0f), true },
		{ "bow", "Bow", {}, {}, glm::fvec4(1.0f), true },
		{ "magic", "Magic", {}, {}, glm::fvec4(1.0f), false },
		{ "potion", "Potion", {}, {}, glm::fvec4(1.0f), true }
	});
	menu.openAt(glm::fvec2(300.0f, 300.0f));
	REQUIRE(menu.isOpen());

	// Center deadzone returns -1 and cancels on click.
	CHECK(menu.sliceAtPoint(glm::fvec2(300.0f, 300.0f)) == -1);
	CHECK(menu.sliceAtPoint(glm::fvec2(300.0f, 200.0f)) == 0); // top
	CHECK(menu.sliceAtPoint(glm::fvec2(400.0f, 300.0f)) == 1); // right

	// Gamepad stick selection and deadzone.
	CHECK(menu.setStickDirection(glm::fvec2(0.05f, 0.05f), 0.25f) == -1);
	CHECK(menu.setStickDirection(glm::fvec2(1.0f, 0.0f), 0.25f) == 1);

	Tier4Recorder rec;
	menu.render(rec);
	REQUIRE(rec.sdfArcs.size() == 5); // 4 wedges + hub
	CHECK(rec.sdfArcs[1].outerRadius > rec.sdfArcs[0].outerRadius); // hovered wedge expanded

	// Keyboard skips disabled item ("magic").
	CHECK(menu.stepSelection(1));
	CHECK(menu.hoveredIndex() == 3);

	std::string selectedId;
	(void)menu.itemSelected.connect([&](std::size_t, const RadialMenuItem& it) { selectedId = it.id; });
	CHECK(menu.keyPress(KeyEvent{ KeyCode::Enter, 0, 0, true, false }));
	CHECK(selectedId == "potion");
	CHECK_FALSE(menu.isOpen());
}

TEST_CASE("CompassStrip and TacticalMapCanvas project POIs, pan, zoom and click", "[gui][tier4][navigation]")
{
	SECTION("CompassStrip projects bearing, clamps edge and culls maxDistance")
	{
		CompassStrip compass;
		compass.setPosition(glm::fvec2(100.0f, 20.0f), glm::fvec2(500.0f, 56.0f));
		compass.setCameraPose(glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, -1.0f));
		compass.setFieldOfViewRadians(glm::pi<float>());

		CompassMarker ahead{ "a", "Quest", glm::vec3(0.0f, 0.0f, -20.0f) };
		CompassMarker right{ "r", "East", glm::vec3(20.0f, 0.0f, 0.0f) };
		CompassMarker farAway{ "f", "Far", glm::vec3(0.0f, 0.0f, -200.0f) };
		farAway.maxDistance = 50.0f;
		CompassMarker behindNoClamp{ "b", "Back", glm::vec3(0.0f, 0.0f, 20.0f) };
		behindNoClamp.clampToEdge = false;

		CHECK(*compass.markerScreenX(ahead) == Catch::Approx(300.0f).margin(1e-3f));
		CHECK(*compass.markerScreenX(right) == Catch::Approx(500.0f).margin(1e-3f));
		CHECK_FALSE(compass.markerScreenX(farAway).has_value());
		CHECK_FALSE(compass.markerScreenX(behindNoClamp).has_value());
	}

	SECTION("TacticalMapCanvas transforms, layers, FoV cones, pan, zoom and clicks")
	{
		TacticalMapCanvas map;
		map.setPosition(glm::fvec2(0.0f, 0.0f), glm::fvec2(400.0f, 400.0f));
		map.setCenterWorld(glm::fvec2(0.0f));
		map.setZoom(4.0f);

		const glm::fvec2 wp(10.0f, -5.0f);
		const glm::fvec2 sp = map.worldToScreen(wp);
		CHECK(map.screenToWorld(sp).x == Catch::Approx(wp.x).margin(1e-4f));
		CHECK(map.screenToWorld(sp).y == Catch::Approx(wp.y).margin(1e-4f));

		TacticalMapMarker m;
		m.id = "guard";
		m.worldPosition = glm::fvec2(0.0f, 0.0f);
		m.layer = 2;
		m.hasFovCone = true;
		m.fovRangeWorld = 20.0f;
		map.addMarker(m);

		Tier4Recorder rec;
		map.render(rec);
		CHECK(rec.sdfArcs.size() == 2); // FoV cone + marker dot
		CHECK(rec.clipPushCount == 1);
		CHECK(rec.clipPopCount == 1);

		std::string clickedMarker;
		glm::fvec2 clickedWaypoint{ -999.0f };
		(void)map.markerClicked.connect([&](const TacticalMapMarker& mk) { clickedMarker = mk.id; });
		(void)map.waypointClicked.connect([&](glm::fvec2 p) { clickedWaypoint = p; });

		CHECK(map.onClick(glm::fvec2(200.0f, 200.0f), 1, 1, 1));
		CHECK(map.onClick(glm::fvec2(200.0f, 200.0f), 1, 0, 1));
		CHECK(clickedMarker == "guard");

		map.setLayerVisible(2, false);
		CHECK(map.onClick(glm::fvec2(200.0f, 200.0f), 1, 1, 1));
		CHECK(map.onClick(glm::fvec2(200.0f, 200.0f), 1, 0, 1));
		CHECK(clickedWaypoint.x == Catch::Approx(0.0f).margin(1e-3f));

		const float oldZoom = map.zoom();
		CHECK(map.onWheel(1.0f, glm::fvec2(260.0f, 200.0f)));
		CHECK(map.zoom() > oldZoom);
		CHECK(map.keyPress(KeyEvent{ KeyCode::Right, 0, 0, true, false }));
	}
}

TEST_CASE("ResourceBar supports trailing delta drain, segments, skew and radial arc", "[gui][tier4][gauge]")
{
	ResourceBar bar(ResourceBarShape::Angled);
	bar.setPosition(glm::fvec2(20.0f, 20.0f), glm::fvec2(220.0f, 44.0f));
	bar.setRange(0.0f, 100.0f);
	bar.setTrailTiming(0.25f, 100.0f);
	bar.setValue(100.0f, true);
	bar.setValue(40.0f, false);

	CHECK(bar.value() == Catch::Approx(40.0f));
	CHECK(bar.trailingValue() == Catch::Approx(100.0f));
	bar.advance(0.15f);
	CHECK(bar.trailingValue() == Catch::Approx(100.0f));
	bar.advance(0.30f);
	CHECK(bar.trailingValue() == Catch::Approx(80.0f).margin(1e-3f));

	ResourceBarStyle style = bar.resourceBarStyle();
	style.segments = 4;
	style.showOverlayText = true;
	bar.setResourceBarStyle(style);
	bar.setTextFormatter([](float v, float m) {
		return std::to_string(int(v)) + "/" + std::to_string(int(m));
	});

	std::string textOut;
	bar.setTextPainter([&](const TextBlock& b, GuiRenderer&) { textOut = b.text; });
	Tier4Recorder rec;
	bar.render(rec);
	CHECK(rec.transformPushCount == 1);
	CHECK(rec.transformPopCount == 1);
	CHECK(rec.colouredQuads.size() == 4); // 1 trail + 3 notches
	CHECK(textOut == "40/100");

	bar.setShape(ResourceBarShape::RadialArc);
	Tier4Recorder radialRec;
	bar.render(radialRec);
	CHECK(radialRec.sdfArcs.size() == 3);
}

TEST_CASE("ModelPreview wraps RenderSurface prepass and orbit/zoom/preset controls", "[gui][tier4][preview]")
{
	auto surface = std::make_shared<MockRenderSurface>();
	ModelPreview preview;
	preview.setPosition(glm::fvec2(0.0f), glm::fvec2(256.0f, 320.0f));
	preview.setSurface(surface);
	preview.setLive(false);

	CHECK(preview.prepareSurface(1));
	CHECK(surface->resizeCalls == 1);
	CHECK(surface->renderCalls == 1);
	CHECK_FALSE(preview.prepareSurface(1)); // cached
	CHECK(surface->renderCalls == 1);

	// Orbit drag & pitch clamping.
	CHECK(preview.onClick(glm::fvec2(100.0f, 100.0f), 1, 1, 1));
	preview.onPointerMove(glm::fvec2(150.0f, 1000.0f));
	CHECK(preview.onClick(glm::fvec2(150.0f, 1000.0f), 1, 0, 1));
	CHECK(preview.cameraState().pitchRadians == Catch::Approx(preview.cameraState().maxPitchRadians));

	// Wheel zoom & preset signal.
	const float d0 = preview.cameraState().distance;
	CHECK(preview.onWheel(2.0f, glm::fvec2(128.0f, 160.0f)));
	CHECK(preview.cameraState().distance < d0);

	std::string lighting;
	(void)preview.lightingPresetChanged.connect([&](const std::string& p) { lighting = p; });
	preview.applyPreset({ "closeup", 0.5f, 0.2f, 1.5f, glm::vec3(0.0f), "studio_warm" });
	CHECK(lighting == "studio_warm");
	CHECK(preview.cameraState().distance == Catch::Approx(1.5f));
	preview.setAutoRotateSpeed(1.0f);
	preview.advance(0.5f);
	CHECK(preview.cameraState().yawRadians == Catch::Approx(1.0f));
}

TEST_CASE("LogView filters channels and auto-scrolls; DialogueView reveals and selects replies", "[gui][tier4][dialogue]")
{
	SECTION("LogView")
	{
		LogView log;
		log.setPosition(glm::fvec2(0.0f), glm::fvec2(400.0f, 60.0f));
		for (int i = 0; i < 10; ++i) {
			log.addEntry({ std::uint64_t(i), (i % 2 == 0) ? "combat" : "chat", "12:00",
				       "Entry [b]" + std::to_string(i) + "[/b]" });
		}
		CHECK(log.isPinnedToBottom());
		CHECK(log.scrollOffset() == Catch::Approx(log.maxScrollOffset()));

		log.setChannelEnabled("chat", false);
		CHECK(log.visibleEntries().size() == 5);

		log.scrollBy(-40.0f);
		CHECK_FALSE(log.isPinnedToBottom());
		log.scrollToBottom();
		CHECK(log.isPinnedToBottom());
	}

	SECTION("DialogueView")
	{
		DialogueView dlg;
		dlg.setPosition(glm::fvec2(0.0f), glm::fvec2(600.0f, 260.0f));
		dlg.setSpeaker("Caius Cosades");
		dlg.setTypewriterSpeed(10.0f);
		dlg.setBodyMml("Hello [b]stranger[/b]!");
		dlg.setReplies({
			{ "r1", "Ask about the Blades", true, false },
			{ "r2", "Leave", true, false }
		});

		int completed = 0;
		(void)dlg.typewriterCompleted.connect([&] { ++completed; });
		dlg.advance(0.5f);
		CHECK(dlg.revealedCodepoints() == 5);
		CHECK_FALSE(dlg.isRevealComplete());
		dlg.skipTypewriter();
		CHECK(dlg.isRevealComplete());
		CHECK(completed == 1);
		CHECK(dlg.revealedPlainText() == "Hello stranger!");

		std::string chosen;
		(void)dlg.replySelected.connect([&](std::size_t, const DialogueReply& r) { chosen = r.id; });
		CHECK(dlg.keyPress(KeyEvent{ KeyCode::Unknown, '2', 0, true, false }));
		CHECK(chosen == "r2");
		CHECK(dlg.replies()[1].visited);
	}
}

TEST_CASE("OptionCycler and KeyBindButton handle mouse, keyboard, gamepad and conflicts", "[gui][tier4][options]")
{
	SECTION("OptionCycler")
	{
		OptionCycler cycler;
		cycler.setPosition(glm::fvec2(0.0f), glm::fvec2(240.0f, 36.0f));
		cycler.setOptions({ "Low", "Medium", "High" });
		CHECK(cycler.selectedText() == "Low");

		CHECK(cycler.stepPrevious()); // wraps
		CHECK(cycler.selectedText() == "High");
		cycler.setWrap(false);
		CHECK_FALSE(cycler.stepNext());
		CHECK(cycler.onClick(glm::fvec2(10.0f, 18.0f), 1, 1, 1));
		CHECK(cycler.selectedText() == "Medium");
		CHECK(cycler.keyPress(KeyEvent{ KeyCode::Right, 0, 0, true, false }));
		CHECK(cycler.selectedText() == "High");
	}

	SECTION("KeyBindButton")
	{
		KeyBindButton bind;
		bind.setPosition(glm::fvec2(0.0f), glm::fvec2(200.0f, 36.0f));
		bind.setConflictResolver([](const InputBinding& b) { return b.character != 'w'; });

		int conflicts = 0;
		(void)bind.bindingConflict.connect([&](const InputBinding&) { ++conflicts; });

		bind.startListening();
		CHECK(bind.isListening());
		CHECK(bind.keyPress(KeyEvent{ KeyCode::Escape, 0, 0, true, false }));
		CHECK_FALSE(bind.isListening());

		bind.startListening();
		CHECK(bind.keyPress(KeyEvent{ KeyCode::Unknown, 'w', 0, true, false }));
		CHECK(conflicts == 1);
		CHECK(bind.binding().empty());

		bind.startListening();
		CHECK(bind.keyPress(KeyEvent{ KeyCode::Space, 0, static_cast<KeyModifiers>(KeyModifier::Control), true, false }));
		CHECK(formatInputBinding(bind.binding()) == "Ctrl+Space");

		bind.startListening();
		CHECK(bind.captureGamepadButton("A"));
		CHECK(formatInputBinding(bind.binding()) == "Gamepad: A");
	}
}

TEST_CASE("NodeGraphCanvas supports pan/zoom, additive glow and directional nav", "[gui][tier4][graph]")
{
	NodeGraphCanvas graph;
	graph.setPosition(glm::fvec2(0.0f), glm::fvec2(500.0f, 400.0f));
	graph.addNode({ "root", "Novice", glm::fvec2(0.0f, 0.0f), 20.0f, true, true });
	graph.addNode({ "adept", "Adept", glm::fvec2(120.0f, 0.0f), 20.0f, false, true });
	graph.addNode({ "master", "Master", glm::fvec2(240.0f, 0.0f), 20.0f, false, false });
	graph.addEdge({ "root", "adept", true });
	graph.addEdge({ "adept", "master", false });

	std::string activated;
	(void)graph.nodeActivated.connect([&](const std::string& id) { activated = id; });

	graph.selectNode("root");
	CHECK(graph.navigateDirection(FocusDirection::Right));
	CHECK(graph.selectedNodeId() == "adept");
	CHECK(graph.keyPress(KeyEvent{ KeyCode::Enter, 0, 0, true, false }));
	CHECK(activated == "adept");

	Tier4Recorder rec;
	graph.render(rec);
	CHECK(rec.additivePushCount == 1);
	CHECK(rec.blendPopCount == 1);
	CHECK(rec.clipPushCount == 1);
	CHECK(rec.clipPopCount == 1);
	CHECK(rec.lines.size() == 3); // 2 base edges + 1 active glow edge
}
