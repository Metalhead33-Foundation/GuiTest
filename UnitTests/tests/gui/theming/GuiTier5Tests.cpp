/**
 * @file GuiTier5Tests.cpp
 * @brief Tier 5 tests for style classes, multi-layer composable skins, contrasting procedural
 *        theme recipes, and live file hot-reload.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Controls/LteButton.hpp>
#include <Lotte/Gui/Core/LteGuiLayoutFormat.hpp>
#include <Lotte/Gui/Core/LteSkinDraw.hpp>
#include <Lotte/Gui/Core/LteThemeColorScheme.hpp>
#include <Lotte/Gui/Core/LteThemeDefinition.hpp>
#include <Lotte/Gui/Core/LteThemeRecipe.hpp>
#include <Lotte/Procedural/LteGuiAtlas.hpp>
#include <ThemeHotReloader.hpp>
#include <ThemeJson.hpp>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace Lotte::Gui;

/** @brief Recording GuiRenderer capturing textured quads, coloured quads, and blend modes. */
class LayerRecorder final : public GuiRenderer {
public:
	std::vector<ColouredQuad> colouredQuads;
	std::vector<ColouredTexturedQuad> texturedQuads;
	std::vector<GuiBlendMode> blendStack { GuiBlendMode::Alpha };
	int additivePushCount = 0;
	int blendPopCount = 0;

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
	void render(const ColouredLine&) override {}
	void render(const GradientLine&) override {}
	void render(const TexturedQuad&) override {}
	void render(const ColouredTexturedQuad& q) override { texturedQuads.push_back(q); }
	void render(const GradientTexturedQuad&) override {}
	void render(const ColouredTexturedQuadCorners&) override {}
	void flush() override {}
};

glm::fvec3 averageOpaqueRgb(const Lotte::Procedural::GuiAtlas& atlas)
{
	double r = 0.0, g = 0.0, b = 0.0;
	std::size_t opaque = 0;
	for (const Euph::Media::Image::PixelRGBA_U8& p : atlas.image.getPixels()) {
		if (p.a == 255) {
			r += p.r;
			g += p.g;
			b += p.b;
			++opaque;
		}
	}
	if (opaque == 0) return glm::fvec3(0.0f);
	return glm::fvec3(float(r / opaque), float(g / opaque), float(b / opaque));
}

ThemeTextureResolver dummyAtlasResolver(Kld::HandleId handle = 11)
{
	return [handle](std::string_view) -> std::optional<ThemeAtlasBinding> {
		ThemeAtlasBinding binding;
		binding.binding = GuiTextureBinding{ handle, 1 };
		binding.pixelSize = glm::fvec2(256.0f, 256.0f);
		binding.partRect = [](Lotte::Procedural::GuiAtlasPart) -> std::optional<ThemeRect> {
			return ThemeRect{ 0, 0, 64, 64 };
		};
		return binding;
	};
}

} // namespace

TEST_CASE("Widget style classes wire from .lgui layouts through Theme and Button", "[gui][theme][tier5][styleclass]")
{
	const std::string lgui = R"(
layout "menu" 800 600 {
  button "btn_play" {
    pos 20 20
    size 140 40
    text "Play"
    style "primary"
  }
  button "btn_cancel" {
    pos 20 80
    size 140 40
    text "Cancel"
  }
}
)";
	const GuiLayoutParseResult parsedLayout = parseGuiLayoutText(lgui);
	REQUIRE(parsedLayout.ok);
	const InstantiatedGuiLayout instantiated = instantiateGuiLayout(parsedLayout.document);
	REQUIRE(instantiated.byId.count("btn_play") == 1);
	REQUIRE(instantiated.byId.count("btn_cancel") == 1);
	auto playWidget = instantiated.byId.at("btn_play");
	auto cancelWidget = instantiated.byId.at("btn_cancel");
	REQUIRE(playWidget != nullptr);
	REQUIRE(cancelWidget != nullptr);
	CHECK(playWidget->styleClass() == "primary");
	CHECK(cancelWidget->styleClass().empty());

	const std::string themeJson = R"({
  "name": "variant_test",
  "texture_atlas": [
    { "alias": "UI", "path": "gfx/ui.png" }
  ],
  "elements": {
    "push_button": {
      "skins": [ { "atlas": "UI", "rect": [0, 0, 64, 32], "tint": "#808080" } ],
      "metrics": { "padding": [8, 4], "borderWidth": 1 }
    },
    "push_button.primary": {
      "skins": [ { "atlas": "UI", "rect": [0, 32, 64, 32], "tint": "#ffd166" } ],
      "metrics": { "padding": [16, 8], "borderWidth": 2 },
      "text": { "face": "sans", "size": 18, "colour": "#112233" }
    }
  }
})";
	const Sandbox::ThemeParseResult parsedTheme = Sandbox::parseThemeJson(themeJson);
	REQUIRE(parsedTheme.ok);

	DefinitionTheme defTheme(parsedTheme.definition, dummyAtlasResolver(7));
	AppearanceTheme appTheme(defTheme, ThemeAppearance{ ThemeColorMode::Classic, false });

	CHECK(appTheme.metrics(ThemeElement::PushButton, "primary").padding.x == Catch::Approx(16.0f));
	CHECK(appTheme.metrics(ThemeElement::PushButton, "unknown").padding.x == Catch::Approx(8.0f));
	CHECK(appTheme.elementTextStyle(ThemeElement::PushButton, "primary", 0)->size == Catch::Approx(18.0f));
	CHECK_FALSE(appTheme.elementTextStyle(ThemeElement::PushButton, "unknown", 0).has_value());

	auto* playBtn = dynamic_cast<Button*>(playWidget.get());
	auto* cancelBtn = dynamic_cast<Button*>(cancelWidget.get());
	REQUIRE(playBtn != nullptr);
	REQUIRE(cancelBtn != nullptr);
	playBtn->setTheme(&appTheme, ThemeElement::PushButton);
	cancelBtn->setTheme(&appTheme, ThemeElement::PushButton);

	LayerRecorder recPlay;
	playBtn->render(recPlay);
	REQUIRE(recPlay.texturedQuads.size() == 1);
	CHECK(recPlay.texturedQuads[0].colour.r > recPlay.texturedQuads[0].colour.b);

	LayerRecorder recCancel;
	cancelBtn->render(recCancel);
	REQUIRE(recCancel.texturedQuads.size() == 1);
	CHECK(recCancel.texturedQuads[0].colour.r == Catch::Approx(recCancel.texturedQuads[0].colour.b).margin(0.01f));
}

TEST_CASE("Multi-layer composable skins parse, validate and draw with blend modes", "[gui][theme][tier5][layers]")
{
	const std::string themeJson = R"({
  "name": "layered_test",
  "texture_atlas": [
    { "alias": "UI", "path": "gfx/ui.png" }
  ],
  "elements": {
    "panel.ornate": {
      "skins": [
        {
          "layers": [
            { "kind": "tiled_fill", "atlas": "UI", "rect": [0, 0, 32, 32], "tint": "#ffffff" },
            { "kind": "nine_slice", "atlas": "UI", "rect": [32, 0, 64, 64], "slice": [8, 8, 8, 8] },
            { "kind": "corner_ornaments", "atlas": "UI", "rect": [96, 0, 16, 16], "ornamentSize": [16, 16] },
            { "kind": "tint_fill", "blend": "additive", "tint": "#3399ff40", "inset": [-2, -2, -2, -2] }
          ]
        }
      ]
    }
  }
})";
	const Sandbox::ThemeParseResult parsed = Sandbox::parseThemeJson(themeJson);
	REQUIRE(parsed.ok);

	DefinitionTheme theme(parsed.definition, dummyAtlasResolver(99));
	const std::optional<ThemeSkin> skin = theme.skin(ThemeElement::Panel, "ornate", 0);
	REQUIRE(skin.has_value());
	CHECK(skin->binding.texture == 0u);
	REQUIRE(skin->layers.size() == 4);
	CHECK(skin->layers[0].kind == ThemeSkinLayerKind::TiledFill);
	CHECK(skin->layers[1].kind == ThemeSkinLayerKind::NineSlice);
	CHECK(skin->layers[2].kind == ThemeSkinLayerKind::CornerOrnaments);
	CHECK(skin->layers[3].kind == ThemeSkinLayerKind::TintFill);
	CHECK(skin->layers[3].blendMode == GuiBlendMode::Additive);

	LayerRecorder rec;
	drawSkin(rec, *skin, glm::fvec2(10.0f, 10.0f), glm::fvec2(138.0f, 74.0f));
	CHECK(rec.additivePushCount == 1);
	CHECK(rec.blendPopCount == 1);
	CHECK(rec.colouredQuads.size() == 1);
	// 8 tiled quads (4x2) + 9 nine-slice quads + 4 corner ornament quads = 21 textured quads.
	CHECK(rec.texturedQuads.size() == 21);
}

TEST_CASE("Contrasting procedural theme presets validate and diverge visually", "[gui][theme][tier5][presets]")
{
	ThemeAtlasRecipe parsed = ThemeAtlasRecipe::Count;
	REQUIRE(parseThemeAtlasRecipe("crpg_stone", parsed));
	CHECK(parsed == ThemeAtlasRecipe::CrpgStone);
	REQUIRE(parseThemeAtlasRecipe("parchment", parsed));
	CHECK(parsed == ThemeAtlasRecipe::Parchment);
	REQUIRE(parseThemeAtlasRecipe("tactical_military", parsed));
	CHECK(parsed == ThemeAtlasRecipe::TacticalMilitary);
	REQUIRE(parseThemeAtlasRecipe("scifi_holo", parsed));
	CHECK(parsed == ThemeAtlasRecipe::SciFiHolo);

	const std::array<ThemeAtlasRecipe, 4> all = {
		ThemeAtlasRecipe::CrpgStone,
		ThemeAtlasRecipe::Parchment,
		ThemeAtlasRecipe::TacticalMilitary,
		ThemeAtlasRecipe::SciFiHolo
	};
	for (ThemeAtlasRecipe recipe : all) {
		const ThemeDefinition def = makePresetThemeDefinition(recipe, 1337);
		CHECK(validate(def).empty());
		CHECK(def.findElement(ThemeElement::Button, "primary") != nullptr);
		CHECK(def.findElement(ThemeElement::Button, "close") != nullptr);
		CHECK(def.findElement(ThemeElement::Button, "icon") != nullptr);
		CHECK(def.findElement(ThemeElement::Panel, "parchment") != nullptr);
		CHECK(def.findElement(ThemeElement::Panel, "holo") != nullptr);
		CHECK_FALSE(def.findSound(ThemeSoundRole::Click).empty());
	}

	const auto makeSmallAtlas = [](Lotte::Procedural::GuiAtlasStylePreset preset) {
		Lotte::Procedural::GuiAtlasSettings s;
		s.stylePreset = preset;
		s.seed = 42;
		s.atlasWidth = 512;
		s.panelWidth = 128;
		s.panelHeight = 64;
		s.buttonWidth = 64;
		s.buttonHeight = 28;
		s.slotSize = 32;
		s.titleWidth = 128;
		s.titleHeight = 28;
		return Lotte::Procedural::buildGuiAtlas(s);
	};

	const auto stone = makeSmallAtlas(Lotte::Procedural::GuiAtlasStylePreset::CrpgStone);
	const auto parchment = makeSmallAtlas(Lotte::Procedural::GuiAtlasStylePreset::Parchment);
	const auto tactical = makeSmallAtlas(Lotte::Procedural::GuiAtlasStylePreset::TacticalMilitary);
	const auto holo = makeSmallAtlas(Lotte::Procedural::GuiAtlasStylePreset::SciFiHolo);

	REQUIRE(Lotte::Procedural::validateGuiAtlas(stone).empty());
	REQUIRE(Lotte::Procedural::validateGuiAtlas(parchment).empty());
	REQUIRE(Lotte::Procedural::validateGuiAtlas(tactical).empty());
	REQUIRE(Lotte::Procedural::validateGuiAtlas(holo).empty());

	const glm::fvec3 cStone = averageOpaqueRgb(stone);
	const glm::fvec3 cParch = averageOpaqueRgb(parchment);
	const glm::fvec3 cTac = averageOpaqueRgb(tactical);
	const glm::fvec3 cHolo = averageOpaqueRgb(holo);

	CHECK(cParch.r > cParch.b);    // warm cream parchment
	CHECK(cTac.g >= cTac.b);       // olive tactical shift
	CHECK(cHolo.b > cHolo.r);      // cool cyan holographic bias
	CHECK(glm::length(cParch - cStone) > 15.0f);
	CHECK(glm::length(cHolo - cStone) > 15.0f);
	CHECK(glm::length(cTac - cParch) > 15.0f);
}

TEST_CASE("ThemeHotReloader detects live edits to theme JSON and .lgui files", "[gui][theme][tier5][hotreload]")
{
	namespace fs = std::filesystem;
	const fs::path tempDir = fs::temp_directory_path()
		/ ("lotte_tier5_hotreload_" + std::to_string(
			std::chrono::steady_clock::now().time_since_epoch().count()));
	fs::create_directories(tempDir);
	const fs::path themeFile = tempDir / "live_theme.json";
	const fs::path layoutFile = tempDir / "live_layout.lgui";

	{
		std::ofstream out(themeFile);
		out << R"({"name":"v1","texture_atlas":[{"alias":"PROC","proc":"crpg_stone"}],"elements":{}})";
	}
	{
		std::ofstream out(layoutFile);
		out << "layout \"v1\" 800 600 {}\n";
	}

	Sandbox::ThemeHotReloader reloader;
	REQUIRE(reloader.isValid());
	REQUIRE(reloader.watchThemeFile(themeFile));
	REQUIRE(reloader.watchLayoutFile(layoutFile));
	CHECK(reloader.watchedFileCount() == 2);

	int themeHits = 0;
	int layoutHits = 0;
	reloader.onThemeChanged = [&](const fs::path&) { ++themeHits; };
	reloader.onLayoutChanged = [&](const fs::path&) { ++layoutHits; };

	{
		std::ofstream out(themeFile, std::ios::trunc);
		out << R"({"name":"v2","texture_atlas":[{"alias":"PROC","proc":"scifi_holo"}],"elements":{}})";
	}
	{
		std::ofstream out(layoutFile, std::ios::trunc);
		out << "layout \"v2\" 800 600 { button \"ok\" { text \"OK\" } }\n";
	}

	std::this_thread::sleep_for(std::chrono::milliseconds(10));
	const auto events = reloader.poll();
	CHECK(events.size() == 2);
	CHECK(themeHits == 1);
	CHECK(layoutHits == 1);

	reloader.clear();
	std::error_code ec;
	fs::remove_all(tempDir, ec);
}
