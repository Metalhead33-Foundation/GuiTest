/**
 * @file GuiBatch8Tests.cpp
 * @brief Unit tests for Batch 8B: WindowFrame, TextArea, spatial FocusRouter, Cursor JSON/3D draw, and .lgui layouts.
 */
#include "CursorJson.hpp"
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Euphemy/Io/EuphMemoryDevice.hpp>
#include <Lotte/Gui/Controls/LteButton.hpp>
#include <Lotte/Gui/Controls/LteLabel.hpp>
#include <Lotte/Gui/Controls/LteTextArea.hpp>
#include <Lotte/Gui/Controls/LteWindowFrame.hpp>
#include <Lotte/Gui/Core/LteCursor.hpp>
#include <Lotte/Gui/Core/LteFocusRouter.hpp>
#include <Lotte/Gui/Core/LteGuiLayoutFormat.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Lotte/Gui/Core/LteGuiRootNode.hpp>
#include <Lotte/LteKld.hpp>
#include <memory>
#include <string>
#include <vector>

namespace {

using namespace Lotte::Gui;

/** @brief Minimal recording GuiRenderer for clip-stack and draw assertions. */
class RecordingGuiRenderer final : public GuiRenderer {
public:
	bool supportsClipping() const noexcept override { return true; }
	void pushClip(const Lotte::Gfx::PixelRect& rect) override
	{
		clips.push_back(rect);
		++clipDepth;
		maxClipDepth = std::max(maxClipDepth, clipDepth);
	}
	void popClip() override
	{
		if (clipDepth > 0) {
			--clipDepth;
		}
	}
	void render(const ColouredQuad&) override { ++quadCount; }
	void render(const GradientQuad&) override { ++quadCount; }
	void render(const ColouredTriangle&) override {}
	void render(const GradientTriangle&) override {}
	void render(const ColouredLine&) override { ++lineCount; }
	void render(const GradientLine&) override { ++lineCount; }
	void render(const TexturedQuad&) override { ++texturedQuadCount; }
	void render(const ColouredTexturedQuad&) override { ++texturedQuadCount; }
	void render(const GradientTexturedQuad&) override { ++texturedQuadCount; }
	void flush() override {}

	std::vector<Lotte::Gfx::PixelRect> clips;
	int clipDepth = 0;
	int maxClipDepth = 0;
	int quadCount = 0;
	int texturedQuadCount = 0;
	int lineCount = 0;
};

} // namespace

TEST_CASE("WindowFrame supports drag move, edge resize, collapse, close, z-order and client clipping",
		  "[gui][batch8][windowframe]")
{
	RootNode root;
	auto back = std::make_shared<WindowFrame>("Back");
	back->setPosition(glm::fvec2(20.0f, 20.0f), glm::fvec2(220.0f, 180.0f));
	back->setZOrderHost(&root);
	auto front = std::make_shared<WindowFrame>("Front");
	front->setPosition(glm::fvec2(40.0f, 40.0f), glm::fvec2(240.0f, 200.0f));
	front->setZOrderHost(&root);

	auto content = std::make_shared<Button>();
	content->setCaptionText("Inside");
	back->setContent(content);
	back->setMinimumSize(glm::fvec2(120.0f, 80.0f));
	back->setMaximumSize(glm::fvec2(300.0f, 260.0f));
	back->setWorkspaceBounds(Lotte::Gfx::PixelRect { 0.0f, 0.0f, 400.0f, 300.0f });

	root.addChild(back);
	root.addChild(front);
	CHECK(root.indexOf(back.get()) == 0);

	// Title-bar press raises window to front and drags within workspace bounds.
	glm::fvec2 movedTo(0.0f);
	int movedCount = 0;
	back->moved.connect([&](WindowFrame*, glm::fvec2 pos) {
		movedTo = pos;
		++movedCount;
	});
	REQUIRE(back->onClick(glm::fvec2(60.0f, 30.0f), 1, 1, 1));
	CHECK(root.indexOf(back.get()) == 1);
	back->onPointerMove(glm::fvec2(500.0f, 400.0f));
	CHECK(movedCount == 1);
	CHECK(movedTo.x == Catch::Approx(200.0f)); // clamped to 400 - 200
	CHECK(movedTo.y == Catch::Approx(140.0f)); // clamped to 300 - 160
	back->onClick(glm::fvec2(240.0f, 150.0f), 1, 0, 1);

	// Hover bottom-right corner sets diagonal cursor and drag resizes with max clamp.
	const glm::fvec2 br = back->bottomRight();
	back->onPointerMove(br);
	CHECK(back->pointerCursor() == PointerCursor::ResizeNwSe);
	REQUIRE(back->onClick(br, 1, 1, 1));
	back->onPointerMove(glm::fvec2(800.0f, 800.0f));
	const glm::fvec2 resizedSize = back->bottomRight() - back->topLeft();
	CHECK(resizedSize.x <= 300.0f + 0.01f);
	CHECK(resizedSize.y <= 260.0f + 0.01f);
	back->onClick(br, 1, 0, 1);

	// Collapse shrinks to title bar and expand restores previous height.
	const float expandedH = back->bottomRight().y - back->topLeft().y;
	back->setCollapsed(true);
	CHECK(back->isCollapsed());
	CHECK((back->bottomRight().y - back->topLeft().y)
		  == Catch::Approx(back->windowFrameStyle().titleBarHeight));
	back->setCollapsed(false);
	CHECK((back->bottomRight().y - back->topLeft().y) == Catch::Approx(expandedH));

	// Close button press+release emits closeRequested.
	int closes = 0;
	back->closeRequested.connect([&](WindowFrame*) { ++closes; });
	const Lotte::Gfx::PixelRect closeRect = back->closeButtonRect();
	const glm::fvec2 closeCenter(closeRect.x + closeRect.width * 0.5f,
								 closeRect.y + closeRect.height * 0.5f);
	REQUIRE(back->onClick(closeCenter, 1, 1, 1));
	REQUIRE(back->onClick(closeCenter, 1, 0, 1));
	CHECK(closes == 1);

	// Rendering brackets content inside a balanced clip push/pop.
	RecordingGuiRenderer renderer;
	back->render(renderer);
	CHECK(renderer.maxClipDepth == 1);
	CHECK(renderer.clipDepth == 0);
	CHECK(renderer.clips.size() == 1u);
}

TEST_CASE("TextArea wraps lines, scrolls via wheel and PageUp/PageDown, and forwards undo/clipboard",
		  "[gui][batch8][textarea]")
{
	TextArea area;
	area.setPosition(glm::fvec2(0.0f, 0.0f), glm::fvec2(120.0f, 60.0f));
	TextAreaStyle style = area.textAreaStyle();
	style.fallbackCharWidth = 10.0f;
	style.lineHeight = 18.0f;
	style.barThickness = 12.0f;
	area.setTextAreaStyle(style);
	area.setWordWrap(true);

	area.setText("one two three four five six seven eight nine ten");
	CHECK(area.visualLineCount() >= 4u);
	CHECK(area.maximumScrollOffset().y > 0.0f);

	// Wheel down increases vertical scroll, wheel up restores it.
	CHECK(area.handleWheel(-1.0f));
	CHECK(area.verticalScroll() > 0.0f);
	CHECK(area.handleWheel(1.0f));
	CHECK(area.verticalScroll() == Catch::Approx(0.0f));

	// Focus + PageDown / PageUp move caret across visual lines with Shift selection support.
	area.setFocused(true);
	area.setCaret(0);
	CHECK(area.keyPress(KeyEvent { KeyCode::PageDown, 0, 0, true, false }));
	CHECK(area.caret() > 0u);
	const std::size_t afterPageDown = area.caret();
	CHECK(area.keyPress(KeyEvent { KeyCode::PageUp, 0, static_cast<KeyModifiers>(KeyModifier::Shift), true, false }));
	CHECK(area.hasSelection());
	CHECK(area.selectionLength() == afterPageDown);

	// Clipboard + undo/redo forwarding.
	std::string clip;
	area.setClipboard([&]() { return clip; }, [&](std::string_view v) { clip.assign(v); });
	area.copySelection();
	CHECK(!clip.empty());
	area.cutSelection();
	CHECK(area.canUndo());
	REQUIRE(area.undo());
	CHECK(area.canRedo());
	REQUIRE(area.redo());

	// Render paints visible lines inside a balanced clip.
	int paintedBlocks = 0;
	area.setPainter([&](const TextBlock&, GuiRenderer&) { ++paintedBlocks; });
	RecordingGuiRenderer renderer;
	area.render(renderer);
	CHECK(paintedBlocks > 0);
	CHECK(renderer.maxClipDepth == 1);
	CHECK(renderer.clipDepth == 0);
}

TEST_CASE("FocusRouter routes spatial D-pad/stick navigation and gamepad actions",
		  "[gui][batch8][focus][gamepad]")
{
	RootNode root;
	root.setFlag(true, WidgetStateFlag::Enabled);
	auto makeBtn = [&](float x, float y, const char* label) {
		auto b = std::make_shared<Button>();
		b->setFlag(true, WidgetStateFlag::Enabled);
		b->setCaptionText(label);
		b->setPosition(glm::fvec2(x, y), glm::fvec2(x + 80.0f, y + 32.0f));
		root.addChild(b);
		return b;
	};
	auto topLeft = makeBtn(10.0f, 10.0f, "TL");
	auto topRight = makeBtn(120.0f, 10.0f, "TR");
	auto bottomLeft = makeBtn(10.0f, 70.0f, "BL");
	auto bottomRight = makeBtn(120.0f, 70.0f, "BR");

	FocusRouter router;
	router.setRoots({ &root });
	REQUIRE(router.setFocus(topLeft.get()));

	CHECK(router.focusDirection(FocusDirection::Right));
	CHECK(router.focused() == topRight.get());
	CHECK_FALSE(router.focusDirection(FocusDirection::Right, false));
	CHECK(router.focusDirection(FocusDirection::Right, true));
	CHECK(router.focused() == topLeft.get());

	CHECK(router.focusDirection(FocusDirection::Down));
	CHECK(router.focused() == bottomLeft.get());
	CHECK(router.focusDirection(FocusDirection::Right));
	CHECK(router.focused() == bottomRight.get());
	CHECK(router.focusDirection(FocusDirection::Up));
	CHECK(router.focused() == topRight.get());

	// Analog stick axis helper honors deadzone and UI +Y down orientation.
	CHECK_FALSE(directionFromAxis(glm::fvec2(0.1f, 0.2f), 0.5f).has_value());
	CHECK(directionFromAxis(glm::fvec2(0.9f, 0.1f), 0.5f) == FocusDirection::Right);
	CHECK(directionFromAxis(glm::fvec2(-0.8f, 0.1f), 0.5f) == FocusDirection::Left);
	CHECK(directionFromAxis(glm::fvec2(0.0f, -0.8f), 0.5f) == FocusDirection::Up);
	CHECK(directionFromAxis(glm::fvec2(0.0f, 0.8f), 0.5f) == FocusDirection::Down);

	int clicked = 0;
	int cancelled = 0;
	topRight->clicked.connect([&](AbstractButton*) { ++clicked; });
	router.cancelRequested.connect([&]() { ++cancelled; });
	CHECK(router.gamepadAction(GamepadNavAction::Confirm));
	CHECK(clicked == 1);
	CHECK(router.gamepadAction(GamepadNavAction::Cancel));
	CHECK(cancelled == 1);

	// Focus guard blocks directional moves just like Tab moves.
	router.setFocusGuard([](Widget*, Widget*) { return false; });
	CHECK(router.focusDirection(FocusDirection::Left));
	CHECK(router.focused() == topRight.get());
}

TEST_CASE("Cursor JSON loader round-trips metadata and recordModelDraw binds pipeline",
		  "[gui][batch8][cursor]")
{
	CursorAnchor anchor = CursorAnchor::TopLeft;
	REQUIRE(parseCursorAnchor("bottom_right", anchor));
	CHECK(anchor == CursorAnchor::BottomRight);
	CursorCrawlMode mode = CursorCrawlMode::NoCrawl;
	REQUIRE(parseCursorCrawlMode("radial", mode));
	CHECK(mode == CursorCrawlMode::Radial);
	CHECK_FALSE(parseCursorAnchor("nonexistent", anchor));

	CursorMetadata original;
	original.anchor = CursorAnchor::Center;
	original.crawl = CursorCrawlMode::Radial;
	original.alphaCrawl = true;
	original.alphaThreshold = 0.25f;
	original.hotspotPixels = glm::fvec2(12.5f, 16.0f);
	original.scale = 1.5f;
	original.visible = true;

	const std::string jsonText = Sandbox::writeCursorMetadataJson(original);
	const Sandbox::CursorMetadataParseResult parsed = Sandbox::parseCursorMetadataJson(jsonText);
	REQUIRE(parsed.ok);
	CHECK(parsed.metadata.anchor == CursorAnchor::Center);
	REQUIRE(parsed.metadata.crawl.has_value());
	CHECK(*parsed.metadata.crawl == CursorCrawlMode::Radial);
	CHECK(parsed.metadata.alphaCrawl);
	CHECK(parsed.metadata.alphaThreshold == Catch::Approx(0.25f));
	REQUIRE(parsed.metadata.hotspotPixels.has_value());
	CHECK(parsed.metadata.hotspotPixels->x == Catch::Approx(12.5f));
	CHECK(parsed.metadata.hotspotPixels->y == Catch::Approx(16.0f));
	CHECK(parsed.metadata.scale == Catch::Approx(1.5f));

	const Sandbox::CursorMetadataParseResult bad = Sandbox::parseCursorMetadataJson("{ bad");
	CHECK_FALSE(bad.ok);
	CHECK(!bad.problems.empty());

	// 3D model pass hookup builds ortho MVP and records BindPipeline.
	CursorModelVisual visual;
	visual.mesh = 17;
	visual.pipeline = 42;
	visual.originInModel = glm::fvec3(1.0f, 2.0f, 0.0f);
	Cursor modelCursor(visual, original);
	const auto draw = modelCursor.buildModelDraw(glm::fvec2(100.0f, 200.0f), glm::fvec2(800.0f, 600.0f));
	REQUIRE(draw.has_value());
	CHECK(draw->mesh == 17u);
	CHECK(draw->pipeline == 42u);

	Lotte::CommandBuffer commands;
	bool callbackInvoked = false;
	REQUIRE(modelCursor.recordModelDraw(
		commands, glm::fvec2(100.0f, 200.0f), glm::fvec2(800.0f, 600.0f),
		[&](Lotte::CommandBuffer&, const CursorModelDraw& pkt) {
			callbackInvoked = true;
			CHECK(pkt.mesh == 17u);
		}));
	CHECK(callbackInvoked);
	std::size_t bindCount = 0;
	commands.getCommandBuffer().onWriteBuffer([&](const auto& ops) {
		for (const Kld::GfxOp& op : ops) {
			if (op.opcode == Kld::Opcode::BindPipeline && op.opt.opBindPipeline.id == 42u) {
				++bindCount;
			}
		}
	});
	CHECK(bindCount == 1u);
}

TEST_CASE("Declarative .lgui layout round-trips binary and text and instantiates widgets",
		  "[gui][batch8][lgui]")
{
	GuiLayoutDocument doc;
	doc.name = "main_hud";
	doc.canvasSize = glm::fvec2(1280.0f, 720.0f);

	GuiControlSpec win;
	win.id = "inventory_win";
	win.kind = GuiControlKind::WindowFrame;
	win.position = glm::fvec2(40.0f, 30.0f);
	win.size = glm::fvec2(320.0f, 240.0f);
	win.text = "Inventory \"Main\"";
	win.properties.emplace_back("movable", "true");
	win.properties.emplace_back("resizable", "false");

	GuiControlSpec notes;
	notes.id = "notes";
	notes.kind = GuiControlKind::TextArea;
	notes.position = glm::fvec2(10.0f, 10.0f);
	notes.size = glm::fvec2(280.0f, 180.0f);
	notes.text = "line one\nline two";
	notes.properties.emplace_back("wordWrap", "false");
	win.children.push_back(notes);

	GuiControlSpec okBtn;
	okBtn.id = "ok_btn";
	okBtn.kind = GuiControlKind::Button;
	okBtn.position = glm::fvec2(500.0f, 600.0f);
	okBtn.size = glm::fvec2(120.0f, 32.0f);
	okBtn.text = "ui.ok";
	okBtn.tabIndex = 2;

	doc.roots.push_back(win);
	doc.roots.push_back(okBtn);

	// Binary round-trip via Euph::Io::MemoryDevice + big-endian DataStream.
	Euph::Io::MemoryDevice mem(Elv::Io::Mode::READ_WRITE);
	writeGuiLayoutBinary(mem, doc);
	REQUIRE(mem.size() > 0);
	REQUIRE(mem.seek(0, Elv::Io::SeekOrigin::SET) == 0);
	const GuiLayoutDocument fromBin = readGuiLayoutBinary(mem);
	CHECK(fromBin == doc);

	// Text round-trip.
	const std::string text = writeGuiLayoutText(doc);
	const GuiLayoutParseResult fromText = parseGuiLayoutText(text);
	REQUIRE(fromText.ok);
	CHECK(fromText.document == doc);

	// Malformed text reports line-numbered diagnostic.
	const GuiLayoutParseResult invalid = parseGuiLayoutText("layout \"bad\" 800 600 { bogus \"x\" {} }");
	CHECK_FALSE(invalid.ok);
	CHECK(!invalid.problems.empty());

	// Instantiate live widget tree.
	const InstantiatedGuiLayout live = instantiateGuiLayout(doc);
	REQUIRE(live.root != nullptr);
	CHECK(live.root->childCount() == 2u);
	REQUIRE(live.byId.count("inventory_win") == 1u);
	REQUIRE(live.byId.count("notes") == 1u);
	REQUIRE(live.byId.count("ok_btn") == 1u);

	auto* frame = dynamic_cast<WindowFrame*>(live.byId.at("inventory_win").get());
	REQUIRE(frame != nullptr);
	CHECK(frame->isMovable());
	CHECK_FALSE(frame->isResizable());
	CHECK(frame->content().get() == live.byId.at("notes").get());

	auto* area = dynamic_cast<TextArea*>(live.byId.at("notes").get());
	REQUIRE(area != nullptr);
	CHECK_FALSE(area->isWordWrap());
	CHECK(area->text() == "line one\nline two");

	auto* button = dynamic_cast<Button*>(live.byId.at("ok_btn").get());
	REQUIRE(button != nullptr);
	CHECK(button->tabIndex() == 2);
}
