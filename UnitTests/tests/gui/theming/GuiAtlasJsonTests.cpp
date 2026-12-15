/**
 * @file GuiAtlasJsonTests.cpp
 * @brief GUI-atlas manifest schema, round-trip, artist/unknown-part tolerance and cache keys.
 */
#include <catch2/catch_test_macros.hpp>
#include <GuiAtlasJson.hpp>
#include <ThemeJson.hpp>
#include <Lotte/GFX/LteImageConvert.hpp>
#include <Lotte/Procedural/LteGuiAtlas.hpp>
#include <optional>
#include <string>
#include <vector>

namespace {

Lotte::Procedural::GuiAtlas sampleAtlas()
{
	Lotte::Procedural::GuiAtlas atlas;
	atlas.image = Lotte::Gfx::Rgba8Image(64, 32);
	Lotte::Procedural::GuiAtlasRect panel;
	panel.part = Lotte::Procedural::GuiAtlasPart::Panel;
	panel.width = 16;
	panel.height = 16;
	panel.slice = { 4, 4, 4, 4 };
	Lotte::Procedural::GuiAtlasRect button;
	button.part = Lotte::Procedural::GuiAtlasPart::ButtonIdle;
	button.x = 16;
	button.width = 24;
	button.height = 12;
	button.exportOnly = true;
	button.flipHorizontal = true;
	button.tileVertical = true;
	button.sliceMirrorHorizontal = true;
	atlas.parts = { panel, button };
	return atlas;
}

Lotte::Gui::ThemeAtlasDefinition sampleDefinition()
{
	Lotte::Gui::ThemeAtlasDefinition definition;
	definition.alias = "PROC";
	definition.source = Lotte::Gui::ThemeAtlasSource::Procedural;
	definition.recipe = Lotte::Gui::ThemeAtlasRecipe::CrpgStone;
	definition.proceduralSeed = 4242;
	definition.proceduralScalePercent = 75;
	definition.css = "border-width: 5px; background-color: #dfe4ff";
	return definition;
}

} // namespace

TEST_CASE("GUI atlas manifest round-trips every part and metadata", "[theme][atlas]")
{
	const Lotte::Procedural::GuiAtlas atlas = sampleAtlas();
	std::vector<std::string> problems;
	const std::string json = Sandbox::guiAtlasManifestJson(atlas, sampleDefinition(), &problems);
	REQUIRE(problems.empty());
	const Sandbox::GuiAtlasManifestParseResult parsed = Sandbox::parseGuiAtlasManifest(json);
	REQUIRE(parsed.ok);
	CHECK(parsed.problems.empty());
	CHECK(parsed.alias == "PROC");
	CHECK(parsed.recipe == "crpg_stone");
	CHECK(parsed.seed == 4242u);
	CHECK(parsed.scale == 75u);
	CHECK(parsed.width == 64u);
	CHECK(parsed.height == 32u);
	REQUIRE(parsed.parts.size() == 2u);
	CHECK(parsed.parts[0].part == Lotte::Procedural::GuiAtlasPart::Panel);
	CHECK(parsed.parts[0].width == 16u);
	CHECK(parsed.parts[0].slice.left == 4u);
	CHECK(parsed.parts[0].slice.top == 4u);
	CHECK(parsed.parts[0].slice.right == 4u);
	CHECK(parsed.parts[0].slice.bottom == 4u);
	CHECK(parsed.parts[1].part == Lotte::Procedural::GuiAtlasPart::ButtonIdle);
	CHECK(parsed.parts[1].x == 16u);
	CHECK(parsed.parts[1].width == 24u);
	CHECK(parsed.parts[1].height == 12u);
	CHECK(parsed.parts[1].slice.isEmpty());
	CHECK(parsed.parts[1].exportOnly);
	CHECK(parsed.parts[1].flipHorizontal);
	CHECK_FALSE(parsed.parts[1].flipVertical);
	CHECK_FALSE(parsed.parts[1].tileHorizontal);
	CHECK(parsed.parts[1].tileVertical);
	CHECK(parsed.parts[1].sliceMirrorHorizontal);
	CHECK_FALSE(parsed.parts[1].sliceMirrorVertical);
	CHECK(Sandbox::guiAtlasSidecarManifestPath("/gfx/PROC.png") == "/gfx/PROC.json");
}

TEST_CASE("GUI atlas manifests tolerate future parts but reject broken geometry",
		  "[theme][atlas]")
{
	const std::string future = R"JSON({
  "format": "lotte.gui-atlas",
  "version": 1,
  "width": 64,
  "height": 32,
  "parts": [
    { "part": "panel", "rect": [0, 0, 16, 16] },
    { "part": "future_widget", "rect": [16, 0, 16, 16] },
    { "part": "button_idle", "rect": [16, 0, 24, 12] }
  ]
})JSON";
	const auto futureResult = Sandbox::parseGuiAtlasManifest(future);
	CHECK(futureResult.ok);
	REQUIRE(futureResult.parts.size() == 2u);
	CHECK_FALSE(futureResult.problems.empty());
	CHECK(futureResult.problems.front().find("future_widget") != std::string::npos);

	CHECK_FALSE(Sandbox::parseGuiAtlasManifest("{ not json").ok);
	CHECK_FALSE(Sandbox::parseGuiAtlasManifest(R"JSON({
  "format": "wrong", "version": 1, "parts": []
})JSON").ok);
	CHECK_FALSE(Sandbox::parseGuiAtlasManifest(R"JSON({
  "format": "lotte.gui-atlas", "version": 2, "parts": []
})JSON").ok);
	CHECK_FALSE(Sandbox::parseGuiAtlasManifest(R"JSON({
  "format": "lotte.gui-atlas", "version": 1, "width": 32, "height": 32,
  "parts": [ { "part": "panel", "rect": [16, 0, 24, 16] } ]
})JSON").ok);
	CHECK_FALSE(Sandbox::parseGuiAtlasManifest(R"JSON({
  "format": "lotte.gui-atlas", "version": 1,
  "parts": [
    { "part": "panel", "rect": [0, 0, 16, 16] },
    { "part": "panel", "rect": [16, 0, 16, 16] }
  ]
})JSON").ok);
	CHECK_FALSE(Sandbox::parseGuiAtlasManifest(R"JSON({
  "format": "lotte.gui-atlas", "version": 1,
  "parts": [ { "part": "panel", "rect": [0, 0, 0, 16] } ]
})JSON").ok);
	CHECK_FALSE(Sandbox::parseGuiAtlasManifest(R"JSON({
  "format": "lotte.gui-atlas", "version": 1, "width": 64, "height": 32,
  "parts": [ { "part": "panel", "rect": [0, 0, 16, 16], "slice": [10, 8, 10, 8] } ]
})JSON").ok);
	CHECK_FALSE(Sandbox::parseGuiAtlasManifest(R"JSON({
  "format": "lotte.gui-atlas", "version": 1, "width": 64, "height": 32,
  "parts": [ { "part": "panel", "rect": [0, 0, 16, 16], "slice": [-1, 1, 1, 1] } ]
})JSON").ok);
}

TEST_CASE("GUI atlas validation catches empty and out-of-bounds manifests", "[theme][atlas]")
{
	Lotte::Procedural::GuiAtlas atlas = sampleAtlas();
	CHECK(Lotte::Procedural::validateGuiAtlas(atlas).empty());
	atlas.parts[0].x = 60;
	CHECK_FALSE(Lotte::Procedural::validateGuiAtlas(atlas).empty());
	atlas = sampleAtlas();
	atlas.parts[0].slice = { 10, 4, 10, 4 };
	CHECK_FALSE(Lotte::Procedural::validateGuiAtlas(atlas).empty());
	Lotte::Procedural::GuiAtlas empty;
	CHECK_FALSE(Lotte::Procedural::validateGuiAtlas(empty).empty());
}

TEST_CASE("Theme JSON carries manifest and cache paths", "[theme][json]")
{
	const auto result = Sandbox::parseThemeJson(R"JSON({
  "name": "cache_test",
  "texture_atlas": [
    { "alias": "ART", "filename": "gfx/art.png", "manifest": "gfx/art.json" },
    { "alias": "PROC", "proc": "crpg_stone", "seed": 7, "cache": "theme_out/PROC" }
  ]
})JSON");
	REQUIRE(result.ok);
	REQUIRE(result.definition.atlases.size() == 2u);
	CHECK(result.definition.atlases[0].source == Lotte::Gui::ThemeAtlasSource::File);
	CHECK(result.definition.atlases[0].manifestPath == "gfx/art.json");
	CHECK(result.definition.atlases[1].source == Lotte::Gui::ThemeAtlasSource::Procedural);
	CHECK(result.definition.atlases[1].cachePath == "theme_out/PROC");
}

TEST_CASE("GUI atlas manifest round-trips a generated atlas part-for-part", "[theme][atlas]")
{
Lotte::Procedural::GuiAtlasSettings settings;
settings.seed = 4242;
settings.atlasWidth = 512;
const Lotte::Procedural::GuiAtlas atlas = Lotte::Procedural::buildGuiAtlas(settings);
std::vector<std::string> problems;
const std::string json = Sandbox::guiAtlasManifestJson(atlas, sampleDefinition(), &problems);
REQUIRE(problems.empty());
const Sandbox::GuiAtlasManifestParseResult parsed = Sandbox::parseGuiAtlasManifest(json);
REQUIRE(parsed.ok);
CHECK(parsed.problems.empty());
REQUIRE(parsed.parts.size() == atlas.parts.size());
for (std::size_t index = 0; index < atlas.parts.size(); ++index) {
CAPTURE(index);
const Lotte::Procedural::GuiAtlasRect& before = atlas.parts[index];
const Lotte::Procedural::GuiAtlasRect& after = parsed.parts[index];
CHECK(after.part == before.part);
CHECK(after.x == before.x);
CHECK(after.y == before.y);
CHECK(after.width == before.width);
CHECK(after.height == before.height);
CHECK(after.slice.left == before.slice.left);
CHECK(after.slice.top == before.slice.top);
CHECK(after.slice.right == before.slice.right);
CHECK(after.slice.bottom == before.slice.bottom);
}
}

TEST_CASE("Theme JSON keeps explicit per-skin slices", "[theme][json][slice]")
{
const auto result = Sandbox::parseThemeJson(R"JSON({
  "name": "slice_test",
  "texture_atlas": [ { "alias": "PROC", "proc": "crpg_stone" } ],
  "elements": {
    "combo_box": {
      "skins": [
        { "atlas": "PROC", "part": "bar", "slice": [13, 13, 13, 13] }
      ]
    }
  }
})JSON");
REQUIRE(result.ok);
const Lotte::Gui::ThemeElementDefinition* combo =
result.definition.findElement(Lotte::Gui::ThemeElement::ComboBox);
REQUIRE(combo != nullptr);
REQUIRE(combo->skins.size() == 1u);
CHECK(combo->skins[0].skin.slice.left == 13.0f);
CHECK(combo->skins[0].skin.slice.top == 13.0f);
CHECK(combo->skins[0].skin.slice.right == 13.0f);
CHECK(combo->skins[0].skin.slice.bottom == 13.0f);
}

TEST_CASE("GUI atlas manifest marks recipe-unused parts as export-only", "[theme][atlas][recipe]")
{
Lotte::Procedural::GuiAtlasSettings settings;
settings.seed = 4242;
settings.atlasWidth = 512;
const Lotte::Procedural::GuiAtlas atlas = Lotte::Procedural::buildGuiAtlas(settings);
const Lotte::Gui::GuiThemeRecipe recipe = Lotte::Gui::defaultGuiThemeRecipe();
std::vector<std::string> problems;
const std::string json = Sandbox::guiAtlasManifestJson(atlas, sampleDefinition(), &problems, &recipe);
REQUIRE(problems.empty());
const Sandbox::GuiAtlasManifestParseResult parsed = Sandbox::parseGuiAtlasManifest(json);
REQUIRE(parsed.ok);
for (const Lotte::Procedural::GuiAtlasRect& rect : parsed.parts) {
CAPTURE(Lotte::Procedural::guiAtlasPartName(rect.part));
if (rect.part == Lotte::Procedural::GuiAtlasPart::Slot
|| rect.part == Lotte::Procedural::GuiAtlasPart::Parchment
|| rect.part == Lotte::Procedural::GuiAtlasPart::ButtonDisabled
|| rect.part == Lotte::Procedural::GuiAtlasPart::ArrowDown) {
CHECK(rect.exportOnly);
} else {
CHECK_FALSE(rect.exportOnly);
}
}
}


TEST_CASE("Part transform metadata reaches the resolved ThemeSkin", "[theme][atlas][skin]")
{
Lotte::Gui::ThemeDefinition definition;
Lotte::Gui::ThemeAtlasDefinition atlas;
atlas.alias = "PROC";
definition.atlases.push_back(atlas);
Lotte::Gui::ThemeElementDefinition panel;
Lotte::Gui::ThemeSkinVariant variant;
variant.skin.atlas = "PROC";
variant.skin.part = Lotte::Procedural::GuiAtlasPart::Panel;
panel.skins.push_back(variant);
definition.elements[static_cast<std::size_t>(Lotte::Gui::ThemeElement::Panel)] = panel;
const auto resolver = [](std::string_view) -> std::optional<Lotte::Gui::ThemeAtlasBinding> {
Lotte::Gui::ThemeAtlasBinding binding;
binding.pixelSize = glm::fvec2(64.0f, 32.0f);
binding.partRect = [](Lotte::Procedural::GuiAtlasPart) -> std::optional<Lotte::Gui::ThemeRect> {
Lotte::Gui::ThemeRect rect;
rect.width = 16;
rect.height = 16;
return rect;
};
binding.partTransform = [](Lotte::Procedural::GuiAtlasPart) -> std::optional<Lotte::Gui::ThemePartTransform> {
Lotte::Gui::ThemePartTransform transform;
transform.flipHorizontal = true;
transform.tileVertical = true;
transform.sliceMirrorHorizontal = true;
return transform;
};
return binding;
};
const Lotte::Gui::DefinitionTheme theme(definition, resolver);
const auto skin = theme.skin(Lotte::Gui::ThemeElement::Panel, 0);
REQUIRE(skin.has_value());
CHECK(skin->flipHorizontal);
CHECK_FALSE(skin->flipVertical);
CHECK_FALSE(skin->tileHorizontal);
CHECK(skin->tileVertical);
CHECK(skin->sliceMirrorHorizontal);
CHECK_FALSE(skin->sliceMirrorVertical);
}
