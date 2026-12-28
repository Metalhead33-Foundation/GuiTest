#include "ThemeJson.hpp"
#include <Lotte/Text/LteMarkupColour.hpp>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <utility>

namespace Sandbox {

namespace {

using nlohmann::json;

/// @brief Reads a colour written as an MML colour string.
Lotte::Text::Colour readColour(const json& value, const Lotte::Text::Colour& fallback)
{
	if (!value.is_string()) return fallback;
	return Lotte::Text::parseMarkupColour(value.get<std::string>(), fallback);
}

/// @brief Reads a two-component float vector stored as `[x, y]`.
glm::fvec2 readVector2(const json& value, glm::fvec2 fallback)
{
	if (!value.is_array() || value.size() < 2 || !value[0].is_number() || !value[1].is_number()) {
		return fallback;
	}
	return glm::fvec2(value[0].get<float>(), value[1].get<float>());
}

/// @brief Reads a pixel rectangle stored as `[x, y, width, height]`.
Lotte::Gui::ThemeRect readRect(const json& value)
{
	Lotte::Gui::ThemeRect rect;
	if (!value.is_array() || value.size() < 4) return rect;
	rect.x = value[0].get<std::int32_t>();
	rect.y = value[1].get<std::int32_t>();
	rect.width = value[2].get<std::uint32_t>();
	rect.height = value[3].get<std::uint32_t>();
	return rect;
}

/// @brief Reads nine-slice margins stored as `[left, top, right, bottom]`.
Lotte::Gui::ThemeSlice readSlice(const json& value)
{
	Lotte::Gui::ThemeSlice slice;
	if (!value.is_array() || value.size() < 4) return slice;
	slice.left = value[0].get<float>();
	slice.top = value[1].get<float>();
	slice.right = value[2].get<float>();
	slice.bottom = value[3].get<float>();
	return slice;
}

/// @brief Reads a four-component float vector stored as `[x, y, z, w]`.
glm::fvec4 readVector4(const json& value, glm::fvec4 fallback)
{
	if (!value.is_array() || value.size() < 4) return fallback;
	for (int i = 0; i < 4; ++i) {
		if (!value[i].is_number()) return fallback;
	}
	return glm::fvec4(value[0].get<float>(), value[1].get<float>(),
					  value[2].get<float>(), value[3].get<float>());
}

/// @brief Parses a single composable skin layer object.
bool readSkinLayer(const json& layerValue, const std::string& ownerName,
				   Lotte::Gui::ThemeSkinLayerDefinition& layer,
				   std::vector<std::string>& problems)
{
	if (!layerValue.is_object()) {
		problems.push_back("theme: '" + ownerName + "' has a non-object skin layer");
		return false;
	}
	if (layerValue.contains("kind")) {
		if (!layerValue["kind"].is_string()
			|| !Lotte::Gui::parseThemeSkinLayerKind(layerValue["kind"].get<std::string>(), layer.kind)) {
			problems.push_back("theme: '" + ownerName + "' names an unknown layer kind");
			return false;
		}
	}
	if (layerValue.contains("blend")) {
		if (!layerValue["blend"].is_string()
			|| !Lotte::Gui::parseGuiBlendMode(layerValue["blend"].get<std::string>(), layer.blendMode)) {
			problems.push_back("theme: '" + ownerName + "' names an unknown layer blend mode");
			return false;
		}
	}
	if (layerValue.contains("atlas") && layerValue["atlas"].is_string()) {
		layer.atlas = layerValue["atlas"].get<std::string>();
	}
	if (layerValue.contains("rect")) {
		layer.rect = readRect(layerValue["rect"]);
	}
	if (layerValue.contains("part") && layerValue["part"].is_string()) {
		const std::string partName = layerValue["part"].get<std::string>();
		Lotte::Procedural::GuiAtlasPart part = Lotte::Procedural::GuiAtlasPart::Count;
		if (Lotte::Procedural::parseGuiAtlasPart(partName, part)) {
			layer.part = part;
		} else {
			problems.push_back("theme: '" + ownerName + "' layer names unknown part '" + partName + "'");
			return false;
		}
	}
	if (layerValue.contains("tint")) {
		const Lotte::Text::Colour colour = readColour(layerValue["tint"], Lotte::Text::Colour(1.0f, 1.0f, 1.0f, 1.0f));
		layer.tint = glm::fvec4(colour.r, colour.g, colour.b, colour.a);
	}
	if (layerValue.contains("slice")) layer.slice = readSlice(layerValue["slice"]);
	if (layerValue.contains("inset")) layer.inset = readVector4(layerValue["inset"], layer.inset);
	if (layerValue.contains("ornamentSize")) {
		layer.ornamentSize = readVector2(layerValue["ornamentSize"], layer.ornamentSize);
	}
	if (layerValue.contains("tileHorizontal") && layerValue["tileHorizontal"].is_boolean()) {
		layer.tileHorizontal = layerValue["tileHorizontal"].get<bool>();
	}
	if (layerValue.contains("tileVertical") && layerValue["tileVertical"].is_boolean()) {
		layer.tileVertical = layerValue["tileVertical"].get<bool>();
	}
	return true;
}

/// @brief Maps a state name to its widget-state bits.
bool stateBitsFromName(std::string_view name, Lotte::Gui::WidgetState& bits)
{
	if (name == "idle" || name == "any" || name == "all") {
		bits = 0;
		return true;
	}
	if (name == "enabled") {
		bits = static_cast<Lotte::Gui::WidgetState>(Lotte::Gui::WidgetStateFlag::Enabled);
		return true;
	}
	if (name == "clicked" || name == "pressed") {
		bits = static_cast<Lotte::Gui::WidgetState>(Lotte::Gui::WidgetStateFlag::Clicked);
		return true;
	}
	if (name == "hover" || name == "focused" || name == "focus") {
		bits = static_cast<Lotte::Gui::WidgetState>(Lotte::Gui::WidgetStateFlag::InMouseFocus);
		return true;
	}
	if (name == "expanded" || name == "open") {
		bits = static_cast<Lotte::Gui::WidgetState>(Lotte::Gui::WidgetStateFlag::Expanded);
		return true;
	}
	return false;
}

/// @brief Reads a `states` array into one mask.
Lotte::Gui::WidgetState readStateMask(const json& value, bool& ok)
{
	Lotte::Gui::WidgetState mask = 0;
	if (value.is_null()) return 0;
	if (!value.is_array()) {
		ok = false;
		return 0;
	}
	for (const json& entry : value) {
		if (!entry.is_string()) {
			ok = false;
			continue;
		}
		Lotte::Gui::WidgetState bits = 0;
		if (!stateBitsFromName(entry.get<std::string>(), bits)) {
			ok = false;
			continue;
		}
		mask |= bits;
	}
	return mask;
}

/// @brief Reads a text style object.
Lotte::Gui::ThemeTextStyleDefinition readTextStyle(const json& value)
{
	Lotte::Gui::ThemeTextStyleDefinition style;
	if (value.contains("face")) style.face = value["face"].get<std::string>();
	if (value.contains("weight")) {
		style.weight = Lotte::Text::fontWeightFromValue(value["weight"].get<std::uint16_t>());
	}
	if (value.contains("size")) style.size = value["size"].get<float>();
	if (value.contains("colour")) style.colour = readColour(value["colour"], style.colour);
	if (value.contains("italic")) style.italic = value["italic"].get<bool>();
	if (value.contains("underline")) style.underline = value["underline"].get<bool>();
	if (value.contains("strikethrough")) style.strikethrough = value["strikethrough"].get<bool>();
	if (value.contains("shadow_colour")) {
		style.shadowColour = readColour(value["shadow_colour"], style.shadowColour);
	}
	if (value.contains("shadow_offset")) {
		style.shadowOffset = readVector2(value["shadow_offset"], style.shadowOffset);
	}
	if (value.contains("shadow_softness")) {
		style.shadowSoftness = value["shadow_softness"].get<float>();
	}
	if (value.contains("outline_colour")) {
		style.outlineColour = readColour(value["outline_colour"], style.outlineColour);
	}
	if (value.contains("outline_width")) {
		style.outlineWidth = value["outline_width"].get<float>();
	}
	// A declaration block is carried verbatim: libcss, not the loader, decides what it
	// means, and the resolved values replace the explicit fields above.
	if (value.contains("css") && value["css"].is_string()) {
		style.css = value["css"].get<std::string>();
	}
	return style;
}

/// @brief Reads a metrics object.
Lotte::Gui::ThemeMetrics readMetrics(const json& value)
{
	Lotte::Gui::ThemeMetrics metrics;
	if (value.contains("padding")) metrics.padding = readVector2(value["padding"], metrics.padding);
	if (value.contains("spacing")) metrics.spacing = readVector2(value["spacing"], metrics.spacing);
	if (value.contains("minimumSize")) {
		metrics.minimumSize = readVector2(value["minimumSize"], metrics.minimumSize);
	}
	if (value.contains("borderWidth")) metrics.borderWidth = value["borderWidth"].get<float>();
	if (value.contains("cornerRadius")) metrics.cornerRadius = value["cornerRadius"].get<float>();
	return metrics;
}

/// @brief Applies recipe fields from a JSON object onto a variant.
bool applyRecipeFields(const json& value, Lotte::Gui::GuiRecipeVariant& variant, std::string& error,
		const std::string& elementName)
{
	if (value.contains("recipe")) {
		if (!value["recipe"].is_string()
			|| !Lotte::Gui::parseGuiRecipeKind(value["recipe"].get<std::string>(), variant.kind)) {
			error = "theme: '" + elementName + "' names an unknown recipe";
			return false;
		}
	}
	if (value.contains("material")) {
		if (!value["material"].is_string()
			|| !Lotte::Gui::parseGuiRecipeMaterial(value["material"].get<std::string>(), variant.material)) {
			error = "theme: '" + elementName + "' names an unknown recipe material";
			return false;
		}
	}
	if (value.contains("variant") && value["variant"].is_string()) {
		variant.variant = value["variant"].get<std::string>();
	}
	if (value.contains("slice")) variant.slice = readSlice(value["slice"]);
	if (value.contains("tint")) {
		const Lotte::Text::Colour colour = readColour(value["tint"], Lotte::Text::Colour(1.0f, 1.0f, 1.0f, 1.0f));
		variant.tint = glm::fvec4(colour.r, colour.g, colour.b, colour.a);
	}
	return true;
}

} // namespace
ThemeParseResult parseThemeJson(std::string_view source)
{
ThemeParseResult result;
json document;
try {
document = json::parse(source.begin(), source.end());
} catch (const std::exception& error) {
result.problems.push_back(std::string("theme: invalid JSON: ") + error.what());
return result;
}
if (!document.is_object()) {
result.problems.push_back("theme: the document is not an object");
return result;
}
if (document.contains("name") && document["name"].is_string()) {
result.definition.name = document["name"].get<std::string>();
}

if (document.contains("texture_atlas")) {
if (!document["texture_atlas"].is_array()) {
result.problems.push_back("theme: 'texture_atlas' is not an array");
} else {
for (const json& entry : document["texture_atlas"]) {
if (!entry.is_object()) {
result.problems.push_back("theme: a 'texture_atlas' entry is not an object");
continue;
}
Lotte::Gui::ThemeAtlasDefinition atlas;
if (entry.contains("alias") && entry["alias"].is_string()) {
atlas.alias = entry["alias"].get<std::string>();
}
for (const char* key : { "filename", "path" }) {
if (entry.contains(key) && entry[key].is_string()) {
atlas.path = entry[key].get<std::string>();
}
}
if (entry.contains("proc")) {
atlas.source = Lotte::Gui::ThemeAtlasSource::Procedural;
const std::string recipe = entry["proc"].is_string()
? entry["proc"].get<std::string>() : std::string();
if (!Lotte::Gui::parseThemeAtlasRecipe(recipe, atlas.recipe)) {
result.problems.push_back("theme: unknown procedural recipe '" + recipe + "'");
}
}
if (entry.contains("seed")) atlas.proceduralSeed = entry["seed"].get<std::uint32_t>();
if (entry.contains("scale")) atlas.proceduralScalePercent = entry["scale"].get<std::uint32_t>();
if (entry.contains("css") && entry["css"].is_string()) atlas.css = entry["css"].get<std::string>();
if (entry.contains("manifest") && entry["manifest"].is_string())
atlas.manifestPath = entry["manifest"].get<std::string>();
if (entry.contains("cache") && entry["cache"].is_string())
atlas.cachePath = entry["cache"].get<std::string>();
if (atlas.alias.empty()) {
const std::size_t slash = atlas.path.find_last_of("/\\");
const std::size_t start = slash == std::string::npos ? 0 : slash + 1;
const std::size_t dot = atlas.path.find_last_of('.');
atlas.alias = atlas.path.substr(start, dot == std::string::npos || dot < start
? std::string::npos : dot - start);
}
result.definition.atlases.push_back(std::move(atlas));
}
}
}

const Lotte::Gui::GuiThemeRecipe defaults = Lotte::Gui::defaultGuiThemeRecipe();
Lotte::Gui::GuiThemeRecipe parsedRecipe;
parsedRecipe.name = result.definition.name;

bool recipeDocument = false;
bool anySkins = false;
if (document.contains("elements") && document["elements"].is_object()) {
for (const auto& [name, value] : document["elements"].items()) {
(void)name;
if (!value.is_object()) continue;
if (value.contains("skins")) anySkins = true;
if (value.contains("recipe") || value.contains("states") || value.contains("variants"))
recipeDocument = true;
}
if (!anySkins && !document["elements"].empty()) recipeDocument = true;
}
if (document.contains("elements") && document["elements"].is_object()) {
for (const auto& [name, value] : document["elements"].items()) {
std::string_view baseName = name;
std::string styleClassName;
const std::size_t dot = name.find('.');
if (dot != std::string::npos) {
baseName = std::string_view(name).substr(0, dot);
styleClassName = name.substr(dot + 1);
if (styleClassName.empty()) {
result.problems.push_back("theme: element '" + name + "' has an empty style class");
continue;
}
}
Lotte::Gui::ThemeElement element = Lotte::Gui::ThemeElement::Panel;
if (!Lotte::Gui::parseThemeElement(baseName, element)) {
result.problems.push_back("theme: unknown element '" + name + "'");
continue;
}
const std::size_t index = static_cast<std::size_t>(element);
const bool usesRecipe = recipeDocument && styleClassName.empty();
if (usesRecipe && !value.contains("skins")) {
if (Lotte::Gui::guiThemeElementIsRecipeExcluded(element)) {
result.problems.push_back("theme: '" + name
+ "' is intentionally left out of the textured recipe");
continue;
}
Lotte::Gui::GuiThemeElementRecipe entry;
if (defaults.elements[index].has_value()) entry = *defaults.elements[index];
if (!entry.variants.empty()) {
Lotte::Gui::GuiRecipeVariant base = entry.variants.front();
std::string error;
if (!applyRecipeFields(value, base, error, name)) {
result.problems.push_back(error);
continue;
}
entry.variants.clear();
entry.variants.push_back(base);
if (value.contains("states") && value["states"].is_object()) {
for (const auto& [stateName, stateValue] : value["states"].items()) {
if (!stateValue.is_object()) continue;
Lotte::Gui::WidgetState mask = 0;
if (!stateBitsFromName(stateName, mask)) {
result.problems.push_back("theme: '" + name + "' has an unknown state name '"
+ stateName + "'");
continue;
}
Lotte::Gui::GuiRecipeVariant variant = base;
if (!applyRecipeFields(stateValue, variant, error, name)) {
result.problems.push_back(error);
continue;
}
variant.stateMask = mask;
if (mask == 0) entry.variants[0] = variant;
else entry.variants.push_back(std::move(variant));
}
}
if (value.contains("variants") && value["variants"].is_array()) {
for (const json& variantValue : value["variants"]) {
if (!variantValue.is_object()) continue;
Lotte::Gui::GuiRecipeVariant variant = base;
std::string error2;
if (!applyRecipeFields(variantValue, variant, error2, name)) {
result.problems.push_back(error2);
continue;
}
if (variantValue.contains("states")) {
bool statesOk = true;
variant.stateMask = readStateMask(variantValue["states"], statesOk);
if (!statesOk) result.problems.push_back("theme: '" + name + "' has an unknown state name");
}
if (variant.stateMask == 0) entry.variants[0] = variant;
else entry.variants.push_back(std::move(variant));
}
}
}
if (value.contains("metrics") && value["metrics"].is_object()) {
entry.metrics = readMetrics(value["metrics"]);
}
if (value.contains("text") && value["text"].is_object()) {
entry.textStyle = readTextStyle(value["text"]);
}
parsedRecipe.elements[index] = std::move(entry);
continue;
}
Lotte::Gui::ThemeElementDefinition definition;
if (value.contains("skins") && value["skins"].is_array()) {
for (const json& skinValue : value["skins"]) {
Lotte::Gui::ThemeSkinVariant variant;
bool statesOk = true;
if (skinValue.contains("states")) {
variant.stateMask = readStateMask(skinValue["states"], statesOk);
if (!statesOk) result.problems.push_back("theme: '" + name + "' has an unknown state name");
}
if (skinValue.contains("atlas") && skinValue["atlas"].is_string())
variant.skin.atlas = skinValue["atlas"].get<std::string>();
if (skinValue.contains("rect")) variant.skin.rect = readRect(skinValue["rect"]);
if (skinValue.contains("part") && skinValue["part"].is_string()) {
const std::string partName = skinValue["part"].get<std::string>();
Lotte::Procedural::GuiAtlasPart part = Lotte::Procedural::GuiAtlasPart::Count;
if (Lotte::Procedural::parseGuiAtlasPart(partName, part)) variant.skin.part = part;
else result.problems.push_back("theme: '" + name + "' names unknown part '" + partName + "'");
}
if (skinValue.contains("tint")) variant.skin.tint = readColour(skinValue["tint"], variant.skin.tint);
if (skinValue.contains("slice")) variant.skin.slice = readSlice(skinValue["slice"]);
if (skinValue.contains("blend")) {
if (!skinValue["blend"].is_string()
|| !Lotte::Gui::parseGuiBlendMode(skinValue["blend"].get<std::string>(), variant.skin.blendMode)) {
result.problems.push_back("theme: '" + name + "' names an unknown blend mode");
}
}
if (skinValue.contains("layers")) {
if (!skinValue["layers"].is_array()) {
result.problems.push_back("theme: '" + name + "' 'layers' must be an array");
} else {
for (const json& layerValue : skinValue["layers"]) {
Lotte::Gui::ThemeSkinLayerDefinition layer;
if (readSkinLayer(layerValue, name, layer, result.problems)) {
variant.skin.layers.push_back(std::move(layer));
}
}
}
}
definition.skins.push_back(std::move(variant));
}
}
if (value.contains("metrics") && value["metrics"].is_object())
definition.metrics = readMetrics(value["metrics"]);
if (value.contains("text") && value["text"].is_object())
definition.textStyle = readTextStyle(value["text"]);
if (styleClassName.empty()) {
result.definition.elements[index] = std::move(definition);
} else {
Lotte::Gui::ThemeStyleClassEntry entry;
entry.element = element;
entry.styleClass = std::move(styleClassName);
entry.definition = std::move(definition);
result.definition.styleClasses.push_back(std::move(entry));
}
}
}

if (document.contains("assets") && document["assets"].is_object()) {
	for (const auto& [assetName, assetValue] : document["assets"].items()) {
		Lotte::Procedural::GuiAtlasPart part = Lotte::Procedural::GuiAtlasPart::Count;
		if (!Lotte::Procedural::parseGuiAtlasPart(assetName, part)) {
			result.problems.push_back("theme: unknown asset '" + assetName + "'");
			continue;
		}
		if (!assetValue.is_object()) continue;
		Lotte::Gui::GuiRecipeVariant variant;
		for (const auto& asset : defaults.assets) {
			if (asset.first == part) { variant = asset.second; break; }
		}
		std::string error;
		if (!applyRecipeFields(assetValue, variant, error, assetName)) {
			result.problems.push_back(error);
			continue;
		}
		variant.stateMask = 0;
		parsedRecipe.assets.push_back({ part, variant });
	}
}
if (document.contains("roles") && document["roles"].is_object()) {
for (const auto& [name, value] : document["roles"].items()) {
Lotte::Gui::ThemeTextRole role = Lotte::Gui::ThemeTextRole::Body;
if (!Lotte::Gui::parseThemeTextRole(name, role)) {
result.problems.push_back("theme: unknown text role '" + name + "'");
continue;
}
if (!value.is_object()) continue;
const Lotte::Gui::ThemeTextStyleDefinition style = readTextStyle(value);
result.definition.roles[static_cast<std::size_t>(role)] = style;
parsedRecipe.roles[static_cast<std::size_t>(role)] = style;
}
}

if (document.contains("sounds") && document["sounds"].is_object()) {
	for (const auto& [name, value] : document["sounds"].items()) {
		Lotte::Gui::ThemeSoundRole role = Lotte::Gui::ThemeSoundRole::Click;
		if (!Lotte::Gui::parseThemeSoundRole(name, role)) {
			result.problems.push_back("theme: unknown sound role '" + name + "'");
			continue;
		}
		if (!value.is_string()) {
			result.problems.push_back("theme: sound role '" + name + "' must be a string");
			continue;
		}
		result.definition.sounds[static_cast<std::size_t>(role)] = value.get<std::string>();
	}
}

const bool hasRecipeElements = std::any_of(parsedRecipe.elements.begin(), parsedRecipe.elements.end(),
[](const auto& entry) { return entry.has_value(); });
if (hasRecipeElements) {
const auto preservedSounds = result.definition.sounds;
const auto preservedStyleClasses = result.definition.styleClasses;
parsedRecipe.name = result.definition.name;
result.recipe = Lotte::Gui::mergeGuiThemeRecipes(defaults, parsedRecipe);
result.hasRecipe = true;
std::vector<std::string> materialProblems;
result.definition = Lotte::Gui::materializeGuiThemeRecipe(result.recipe,
result.definition.atlases, &materialProblems);
result.definition.sounds = preservedSounds;
result.definition.styleClasses = preservedStyleClasses;
result.problems.insert(result.problems.end(), materialProblems.begin(), materialProblems.end());
}

for (std::string& problem : Lotte::Gui::validate(result.definition)) {
result.problems.push_back(std::move(problem));
}
result.ok = result.problems.empty();
return result;
}

} // namespace Sandbox
