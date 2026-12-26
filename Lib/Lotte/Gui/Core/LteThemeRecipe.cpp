#include "Lotte/Gui/Core/LteThemeRecipe.hpp"
#include <algorithm>

namespace Lotte {
namespace Gui {

namespace {

constexpr std::array<const char*, static_cast<std::size_t>(GuiRecipeKind::Count)> KindNames = {
	"panel", "button", "slot", "title_plate", "checkbox", "slider_track", "slider_track_vertical",
	"slider_wedge_track", "slider_wedge_fill", "slider_thumb", "slider_detent",
	"dial_face", "dial_tick", "dial_needle", "bar", "radio", "arrow", "triangle",
	"scroll_track", "scroll_thumb", "tab", "frame_text", "slot_group", "border_strip",
	"gem_tile", "parchment", "window_corner", "tab_widget"
};

constexpr std::array<const char*, static_cast<std::size_t>(GuiRecipeMaterial::Count)> MaterialNames = {
	"stone_blue", "stone_deep", "stone_grey", "stone_rim", "steel", "stone_navy",
	"stone_void", "stone_slot", "parchment", "gold", "gem"
};

ThemeSlice sliceOf(float all) noexcept { ThemeSlice s; s.left = s.top = s.right = s.bottom = all; return s; }
ThemeSlice sliceOf(float l, float t, float r, float b) noexcept
{
	ThemeSlice s; s.left = l; s.top = t; s.right = r; s.bottom = b; return s;
}

WidgetState stateBit(WidgetStateFlag flag) noexcept
{
	return static_cast<WidgetState>(flag);
}

GuiRecipeVariant variantOf(WidgetState mask, GuiRecipeKind kind, GuiRecipeMaterial material,
std::string token, ThemeSlice slice = {}, glm::fvec4 tint = glm::fvec4(1.0f))
{
	GuiRecipeVariant v;
	v.stateMask = mask;
	v.kind = kind;
	v.material = material;
	v.variant = std::move(token);
	v.slice = slice;
	v.tint = tint;
	return v;
}

void addElement(GuiThemeRecipe& recipe, ThemeElement element, GuiRecipeVariant base,
		std::vector<GuiRecipeVariant> extras = {}, ThemeMetrics metrics = {})
{
	GuiThemeElementRecipe entry;
	entry.variants.push_back(std::move(base));
	for (GuiRecipeVariant& extra : extras) entry.variants.push_back(std::move(extra));
	entry.metrics = metrics;
	recipe.elements[static_cast<std::size_t>(element)] = std::move(entry);
}


} // namespace

const char* guiRecipeKindName(GuiRecipeKind kind) noexcept
{
	const auto index = static_cast<std::size_t>(kind);
	return index < KindNames.size() ? KindNames[index] : "";
}

bool parseGuiRecipeKind(std::string_view name, GuiRecipeKind& kind) noexcept
{
	for (std::size_t index = 0; index < KindNames.size(); ++index) {
		if (name == KindNames[index]) {
			kind = static_cast<GuiRecipeKind>(index);
			return true;
		}
	}
	return false;
}

const char* guiRecipeMaterialName(GuiRecipeMaterial material) noexcept
{
	const auto index = static_cast<std::size_t>(material);
	return index < MaterialNames.size() ? MaterialNames[index] : "";
}

bool parseGuiRecipeMaterial(std::string_view name, GuiRecipeMaterial& material) noexcept
{
	for (std::size_t index = 0; index < MaterialNames.size(); ++index) {
		if (name == MaterialNames[index]) {
			material = static_cast<GuiRecipeMaterial>(index);
			return true;
		}
	}
	return false;
}

bool resolveGuiRecipe(const GuiRecipeVariant& recipe, Procedural::GuiAtlasPart& part, std::string* problem)
{
	auto fail = [&](std::string message) {
		if (problem != nullptr) *problem = std::move(message);
		return false;
	};
	const std::string& v = recipe.variant;
	switch (recipe.kind) {
	case GuiRecipeKind::Panel: part = Procedural::GuiAtlasPart::Panel; return true;
	case GuiRecipeKind::Button:
		if (v.empty() || v == "idle") part = Procedural::GuiAtlasPart::ButtonIdle;
		else if (v == "hover") part = Procedural::GuiAtlasPart::ButtonHover;
		else if (v == "pressed") part = Procedural::GuiAtlasPart::ButtonPressed;
		else if (v == "disabled") part = Procedural::GuiAtlasPart::ButtonDisabled;
		else return fail("button recipe has unknown state variant '" + v + "'");
		return true;
	case GuiRecipeKind::Slot: part = Procedural::GuiAtlasPart::Slot; return true;
	case GuiRecipeKind::TitlePlate: part = Procedural::GuiAtlasPart::TitlePlate; return true;
	case GuiRecipeKind::Checkbox:
		if (v.empty() || v == "empty" || v == "idle") part = Procedural::GuiAtlasPart::CheckboxEmpty;
		else if (v == "checked" || v == "clicked") part = Procedural::GuiAtlasPart::CheckboxChecked;
		else return fail("checkbox recipe has unknown variant '" + v + "'");
		return true;
	case GuiRecipeKind::SliderTrack:
		if (v.empty() || v == "gold") part = Procedural::GuiAtlasPart::SliderTrack;
		else if (v == "plain") part = Procedural::GuiAtlasPart::SliderTrackPlain;
		else return fail("slider_track recipe has unknown variant '" + v + "'");
		return true;
	case GuiRecipeKind::SliderTrackVertical:
		if (v.empty() || v == "gold") part = Procedural::GuiAtlasPart::SliderTrackVertical;
		else if (v == "plain") part = Procedural::GuiAtlasPart::SliderTrackVerticalPlain;
		else return fail("slider_track_vertical recipe has unknown variant '" + v + "'");
		return true;
	case GuiRecipeKind::SliderWedgeTrack: part = Procedural::GuiAtlasPart::SliderWedgeTrack; return true;
	case GuiRecipeKind::SliderWedgeFill: part = Procedural::GuiAtlasPart::SliderWedgeFill; return true;
	case GuiRecipeKind::SliderThumb: part = Procedural::GuiAtlasPart::SliderThumb; return true;
	case GuiRecipeKind::SliderDetent:
		if (v.empty() || v == "horizontal") part = Procedural::GuiAtlasPart::SliderDetentHorizontal;
		else if (v == "vertical") part = Procedural::GuiAtlasPart::SliderDetentVertical;
		else return fail("slider_detent recipe has unknown orientation '" + v + "'");
		return true;
	case GuiRecipeKind::DialFace: part = Procedural::GuiAtlasPart::DialFace; return true;
	case GuiRecipeKind::DialTick: part = Procedural::GuiAtlasPart::DialTick; return true;
	case GuiRecipeKind::DialNeedle: part = Procedural::GuiAtlasPart::DialNeedle; return true;
	case GuiRecipeKind::Bar: part = Procedural::GuiAtlasPart::Bar; return true;
	case GuiRecipeKind::Radio:
		if (v.empty() || v == "empty" || v == "idle") part = Procedural::GuiAtlasPart::RadioEmpty;
		else if (v == "checked" || v == "clicked") part = Procedural::GuiAtlasPart::RadioChecked;
		else return fail("radio recipe has unknown variant '" + v + "'");
		return true;
	case GuiRecipeKind::Arrow:
		if (v.empty() || v == "up") part = Procedural::GuiAtlasPart::ArrowUp;
		else if (v == "down") part = Procedural::GuiAtlasPart::ArrowDown;
		else return fail("arrow recipe has unknown direction '" + v + "'");
		return true;
	case GuiRecipeKind::Triangle:
		if (v.empty() || v == "down") part = Procedural::GuiAtlasPart::TriDown;
		else if (v == "up") part = Procedural::GuiAtlasPart::TriUp;
		else return fail("triangle recipe has unknown direction '" + v + "'");
		return true;
	case GuiRecipeKind::ScrollTrack: part = Procedural::GuiAtlasPart::ScrollTrack; return true;
	case GuiRecipeKind::ScrollThumb: part = Procedural::GuiAtlasPart::ScrollThumb; return true;
	case GuiRecipeKind::Tab:
		if (v.empty() || v == "inactive") part = Procedural::GuiAtlasPart::TabInactive;
		else if (v == "active") part = Procedural::GuiAtlasPart::TabActive;
		else return fail("tab recipe has unknown variant '" + v + "'");
		return true;
	case GuiRecipeKind::FrameText: part = Procedural::GuiAtlasPart::FrameText; return true;
	case GuiRecipeKind::SlotGroup: part = Procedural::GuiAtlasPart::SlotGroup; return true;
	case GuiRecipeKind::BorderStrip: part = Procedural::GuiAtlasPart::BorderStrip; return true;
	case GuiRecipeKind::GemTile: part = Procedural::GuiAtlasPart::GemTile; return true;
	case GuiRecipeKind::Parchment: part = Procedural::GuiAtlasPart::Parchment; return true;
	case GuiRecipeKind::WindowCorner: part = Procedural::GuiAtlasPart::WindowCorner; return true;
	case GuiRecipeKind::TabWidget:
		if (v.empty() || v == "active") part = Procedural::GuiAtlasPart::TabActive;
		else if (v == "inactive") part = Procedural::GuiAtlasPart::TabInactive;
		else return fail("tab_widget recipe has unknown variant '" + v + "'");
		return true;
	case GuiRecipeKind::Count: break;
	}
	return fail("unknown recipe kind");
}

bool guiThemeElementIsRecipeExcluded(ThemeElement element) noexcept
{
	return element == ThemeElement::MenuBar || element == ThemeElement::Menu
		|| element == ThemeElement::MenuItem || element == ThemeElement::ProgressTrack
		|| element == ThemeElement::ProgressFill;
}

GuiThemeRecipe defaultGuiThemeRecipe()
{
	GuiThemeRecipe recipe;
	recipe.name = "default";
	const WidgetState hover = stateBit(WidgetStateFlag::InMouseFocus);
	const WidgetState pressed = stateBit(WidgetStateFlag::Clicked);
	const WidgetState expanded = stateBit(WidgetStateFlag::Expanded);

	addElement(recipe, ThemeElement::WindowBackground,
variantOf(0, GuiRecipeKind::Panel, GuiRecipeMaterial::BlueStone, "", sliceOf(16)));
	addElement(recipe, ThemeElement::WindowBorder,
variantOf(0, GuiRecipeKind::BorderStrip, GuiRecipeMaterial::DeepStone, "", sliceOf(16)));
	for (ThemeElement corner : { ThemeElement::WindowCornerTopLeft, ThemeElement::WindowCornerTopRight,
ThemeElement::WindowCornerBottomLeft, ThemeElement::WindowCornerBottomRight }) {
		addElement(recipe, corner,
variantOf(0, GuiRecipeKind::WindowCorner, GuiRecipeMaterial::DeepStone, "", {}));
	}
	addElement(recipe, ThemeElement::Panel,
variantOf(0, GuiRecipeKind::Panel, GuiRecipeMaterial::BlueStone, "", sliceOf(22)));
	addElement(recipe, ThemeElement::Button,
variantOf(0, GuiRecipeKind::Button, GuiRecipeMaterial::GreyStone, "idle", sliceOf(12)),
{ variantOf(hover, GuiRecipeKind::Button, GuiRecipeMaterial::RimStone, "hover", sliceOf(12)),
  variantOf(pressed, GuiRecipeKind::Button, GuiRecipeMaterial::GreyStone, "pressed", sliceOf(12)) });
	addElement(recipe, ThemeElement::PushButton,
variantOf(0, GuiRecipeKind::Button, GuiRecipeMaterial::GreyStone, "idle", sliceOf(12)),
{ variantOf(hover, GuiRecipeKind::Button, GuiRecipeMaterial::RimStone, "hover", sliceOf(12)),
  variantOf(pressed, GuiRecipeKind::Button, GuiRecipeMaterial::GreyStone, "pressed", sliceOf(12)) });
	addElement(recipe, ThemeElement::ToolButton,
variantOf(0, GuiRecipeKind::GemTile, GuiRecipeMaterial::RimStone, "", sliceOf(10)),
{ variantOf(hover, GuiRecipeKind::Button, GuiRecipeMaterial::RimStone, "hover", sliceOf(10)) });
	addElement(recipe, ThemeElement::CheckBox,
variantOf(0, GuiRecipeKind::Checkbox, GuiRecipeMaterial::Steel, "empty"),
{ variantOf(pressed, GuiRecipeKind::Checkbox, GuiRecipeMaterial::Gold, "checked") });
	addElement(recipe, ThemeElement::TickBox,
variantOf(0, GuiRecipeKind::Checkbox, GuiRecipeMaterial::Steel, "empty"),
{ variantOf(pressed, GuiRecipeKind::Checkbox, GuiRecipeMaterial::Gold, "checked") });
	addElement(recipe, ThemeElement::RadioButton,
variantOf(0, GuiRecipeKind::Radio, GuiRecipeMaterial::Steel, "empty"),
{ variantOf(pressed, GuiRecipeKind::Radio, GuiRecipeMaterial::Gem, "checked") });
	addElement(recipe, ThemeElement::TextBox,
variantOf(0, GuiRecipeKind::FrameText, GuiRecipeMaterial::BlueStone, "", sliceOf(14)));
	addElement(recipe, ThemeElement::SpinBox,
variantOf(0, GuiRecipeKind::Bar, GuiRecipeMaterial::BlueStone, "", sliceOf(10)),
{ variantOf(hover, GuiRecipeKind::Arrow, GuiRecipeMaterial::Steel, "up", {}) });
	addElement(recipe, ThemeElement::ComboBox,
variantOf(0, GuiRecipeKind::Bar, GuiRecipeMaterial::BlueStone, "", sliceOf(13)));
	addElement(recipe, ThemeElement::ComboBoxArrow,
variantOf(0, GuiRecipeKind::Triangle, GuiRecipeMaterial::Steel, "down"),
{ variantOf(expanded, GuiRecipeKind::Triangle, GuiRecipeMaterial::Steel, "up") });
	addElement(recipe, ThemeElement::SliderTrack,
variantOf(0, GuiRecipeKind::SliderTrack, GuiRecipeMaterial::DeepStone, "gold", sliceOf(16, 12, 16, 12)));
	addElement(recipe, ThemeElement::SliderThumb,
variantOf(0, GuiRecipeKind::SliderThumb, GuiRecipeMaterial::Gem, ""));
	addElement(recipe, ThemeElement::SliderTrackPlain,
variantOf(0, GuiRecipeKind::SliderTrack, GuiRecipeMaterial::DeepStone, "plain", sliceOf(16, 12, 16, 12)));
	addElement(recipe, ThemeElement::SliderTrackWedge,
variantOf(0, GuiRecipeKind::SliderWedgeTrack, GuiRecipeMaterial::DeepStone, ""));
	addElement(recipe, ThemeElement::SliderFill,
variantOf(0, GuiRecipeKind::SliderWedgeFill, GuiRecipeMaterial::Gold, ""));
	addElement(recipe, ThemeElement::SliderTrackVertical,
variantOf(0, GuiRecipeKind::SliderTrackVertical, GuiRecipeMaterial::DeepStone, "gold", sliceOf(12, 16, 12, 16)));
	addElement(recipe, ThemeElement::SliderTrackVerticalPlain,
variantOf(0, GuiRecipeKind::SliderTrackVertical, GuiRecipeMaterial::DeepStone, "plain", sliceOf(12, 16, 12, 16)));
	addElement(recipe, ThemeElement::SliderDetentHorizontal,
variantOf(0, GuiRecipeKind::SliderDetent, GuiRecipeMaterial::DeepStone, "horizontal"));
	addElement(recipe, ThemeElement::SliderDetentVertical,
variantOf(0, GuiRecipeKind::SliderDetent, GuiRecipeMaterial::DeepStone, "vertical"));
	addElement(recipe, ThemeElement::Dial,
variantOf(0, GuiRecipeKind::DialFace, GuiRecipeMaterial::BlueStone, ""));
	addElement(recipe, ThemeElement::DialTick,
variantOf(0, GuiRecipeKind::DialTick, GuiRecipeMaterial::DeepStone, ""));
	addElement(recipe, ThemeElement::DialNeedle,
variantOf(0, GuiRecipeKind::DialNeedle, GuiRecipeMaterial::Gold, ""));
	addElement(recipe, ThemeElement::ScrollTrack,
variantOf(0, GuiRecipeKind::ScrollTrack, GuiRecipeMaterial::DeepStone, "", sliceOf(8)));
	addElement(recipe, ThemeElement::ScrollThumb,
variantOf(0, GuiRecipeKind::ScrollThumb, GuiRecipeMaterial::RimStone, ""));
	addElement(recipe, ThemeElement::ScrollArea,
variantOf(0, GuiRecipeKind::SlotGroup, GuiRecipeMaterial::BlueStone, "", sliceOf(16)));
	addElement(recipe, ThemeElement::TabBar,
variantOf(0, GuiRecipeKind::Tab, GuiRecipeMaterial::Navy, "inactive"),
{ variantOf(hover, GuiRecipeKind::Tab, GuiRecipeMaterial::DeepStone, "active") });
	addElement(recipe, ThemeElement::TabPage,
variantOf(0, GuiRecipeKind::Panel, GuiRecipeMaterial::BlueStone, "", sliceOf(12)));
	addElement(recipe, ThemeElement::TabWidget,
variantOf(0, GuiRecipeKind::TabWidget, GuiRecipeMaterial::DeepStone, "active"));
	addElement(recipe, ThemeElement::TableView,
variantOf(0, GuiRecipeKind::FrameText, GuiRecipeMaterial::BlueStone, "", sliceOf(14)));
	addElement(recipe, ThemeElement::TableHeader,
variantOf(0, GuiRecipeKind::TitlePlate, GuiRecipeMaterial::DeepStone, "", sliceOf(10)));
	addElement(recipe, ThemeElement::WindowTitleBar,
variantOf(0, GuiRecipeKind::TitlePlate, GuiRecipeMaterial::DeepStone, "", sliceOf(30, 14, 30, 14)));
	addElement(recipe, ThemeElement::ToolTip,
variantOf(0, GuiRecipeKind::Bar, GuiRecipeMaterial::BlueStone, "", sliceOf(10)));

	// Export-only library assets the GUI has generated but does not currently map.
	recipe.assets.push_back({ Procedural::GuiAtlasPart::Slot, variantOf(0, GuiRecipeKind::Slot, GuiRecipeMaterial::RimStone, "") });
	recipe.assets.push_back({ Procedural::GuiAtlasPart::Parchment, variantOf(0, GuiRecipeKind::Parchment, GuiRecipeMaterial::Parchment, "") });
	recipe.assets.push_back({ Procedural::GuiAtlasPart::ButtonDisabled, variantOf(0, GuiRecipeKind::Button, GuiRecipeMaterial::GreyStone, "disabled", sliceOf(12)) });
	recipe.assets.push_back({ Procedural::GuiAtlasPart::ArrowDown, variantOf(0, GuiRecipeKind::Arrow, GuiRecipeMaterial::Steel, "down") });
	return recipe;
}

GuiThemeRecipe mergeGuiThemeRecipes(const GuiThemeRecipe& defaults, const GuiThemeRecipe& overrideRecipe)
{
	GuiThemeRecipe merged = defaults;
	if (!overrideRecipe.name.empty()) merged.name = overrideRecipe.name;
	for (std::size_t index = 0; index < merged.elements.size(); ++index) {
		if (overrideRecipe.elements[index].has_value()) {
			merged.elements[index] = overrideRecipe.elements[index];
		}
	}
	for (std::size_t index = 0; index < merged.roles.size(); ++index) {
		if (overrideRecipe.roles[index].has_value()) merged.roles[index] = overrideRecipe.roles[index];
	}
	for (const auto& asset : overrideRecipe.assets) {
		bool replaced = false;
		for (auto& existing : merged.assets) {
			if (existing.first == asset.first) { existing.second = asset.second; replaced = true; break; }
		}
		if (!replaced) merged.assets.push_back(asset);
	}
	return merged;
}

ThemeDefinition materializeGuiThemeRecipe(const GuiThemeRecipe& recipe,
		const std::vector<ThemeAtlasDefinition>& atlases, std::vector<std::string>* problems)
{
	ThemeDefinition definition;
	definition.name = recipe.name;
	definition.atlases = atlases;
	std::string atlasAlias;
	for (const ThemeAtlasDefinition& atlas : atlases) {
		if (!atlas.alias.empty() && atlas.source == ThemeAtlasSource::Procedural) { atlasAlias = atlas.alias; break; }
		if (atlasAlias.empty() && !atlas.alias.empty()) atlasAlias = atlas.alias;
	}
	if (atlasAlias.empty()) atlasAlias = "PROC";

	for (std::size_t index = 0; index < recipe.elements.size(); ++index) {
		const std::optional<GuiThemeElementRecipe>& source = recipe.elements[index];
		if (!source.has_value()) continue;
		const ThemeElement element = static_cast<ThemeElement>(index);
		ThemeElementDefinition entry;
		entry.metrics = source->metrics;
		entry.textStyle = source->textStyle;
		for (const GuiRecipeVariant& variant : source->variants) {
			ThemeSkinVariant skinVariant;
			skinVariant.stateMask = variant.stateMask;
			skinVariant.skin.atlas = atlasAlias;
			Procedural::GuiAtlasPart part = Procedural::GuiAtlasPart::Panel;
			std::string problem;
			if (!resolveGuiRecipe(variant, part, &problem)) {
				if (problems != nullptr) {
					problems->push_back("theme recipe '" + std::string(themeElementName(element))
					+ "': " + problem);
				}
				continue;
			}
			skinVariant.skin.part = part;
			skinVariant.skin.slice = variant.slice;
			skinVariant.skin.tint = variant.tint;
			entry.skins.push_back(std::move(skinVariant));
		}
		definition.elements[index] = std::move(entry);
	}
	definition.roles = recipe.roles;
	return definition;
}

GuiThemeRecipe guiThemeRecipeFor(ThemeAtlasRecipe recipe)
{
	GuiThemeRecipe out = defaultGuiThemeRecipe();
	auto makeRole = [](const char* face, float size, Text::Colour colour,
					   Text::FontWeight weight = Text::DefaultFontWeight) {
		ThemeTextStyleDefinition style;
		style.face = face;
		style.size = size;
		style.colour = colour;
		style.weight = weight;
		return style;
	};
	switch (recipe) {
	case ThemeAtlasRecipe::CrpgStone:
	case ThemeAtlasRecipe::Count:
		out.name = "crpg_stone";
		return out;
	case ThemeAtlasRecipe::Parchment: {
		out.name = "parchment";
		const glm::fvec4 warmTint(1.06f, 0.98f, 0.84f, 1.0f);
		for (auto& elem : out.elements) {
			if (!elem.has_value()) continue;
			elem->metrics.cornerRadius = 4.0f;
			for (auto& v : elem->variants) v.tint *= warmTint;
		}
		if (auto& panel = out.elements[static_cast<std::size_t>(ThemeElement::Panel)]) {
			panel->variants.front().kind = GuiRecipeKind::Parchment;
			panel->variants.front().material = GuiRecipeMaterial::Parchment;
		}
		out.roles[static_cast<std::size_t>(ThemeTextRole::Body)] =
			makeRole("serif", 18.0f, Text::Colour(0.18f, 0.12f, 0.06f, 1.0f));
		out.roles[static_cast<std::size_t>(ThemeTextRole::Label)] =
			makeRole("serif", 16.0f, Text::Colour(0.24f, 0.15f, 0.07f, 1.0f));
		out.roles[static_cast<std::size_t>(ThemeTextRole::Heading)] =
			makeRole("serif", 26.0f, Text::Colour(0.46f, 0.12f, 0.08f, 1.0f), Text::FontWeight::Bold);
		out.roles[static_cast<std::size_t>(ThemeTextRole::WindowTitle)] =
			makeRole("serif", 20.0f, Text::Colour(0.32f, 0.18f, 0.06f, 1.0f), Text::FontWeight::Bold);
		out.roles[static_cast<std::size_t>(ThemeTextRole::Placeholder)] =
			makeRole("serif", 15.0f, Text::Colour(0.48f, 0.38f, 0.28f, 0.85f));
		out.roles[static_cast<std::size_t>(ThemeTextRole::ToolTip)] =
			makeRole("serif", 15.0f, Text::Colour(0.20f, 0.13f, 0.06f, 1.0f));
		return out;
	}
	case ThemeAtlasRecipe::TacticalMilitary: {
		out.name = "tactical_military";
		const glm::fvec4 oliveTint(0.84f, 0.94f, 0.78f, 1.0f);
		for (auto& elem : out.elements) {
			if (!elem.has_value()) continue;
			elem->metrics.cornerRadius = 0.0f;
			elem->metrics.borderWidth = 1.5f;
			for (auto& v : elem->variants) v.tint *= oliveTint;
		}
		out.roles[static_cast<std::size_t>(ThemeTextRole::Body)] =
			makeRole("mono", 15.0f, Text::Colour(0.76f, 0.92f, 0.68f, 1.0f));
		out.roles[static_cast<std::size_t>(ThemeTextRole::Label)] =
			makeRole("mono", 14.0f, Text::Colour(0.88f, 0.86f, 0.54f, 1.0f));
		out.roles[static_cast<std::size_t>(ThemeTextRole::Heading)] =
			makeRole("mono", 22.0f, Text::Colour(0.95f, 0.74f, 0.24f, 1.0f), Text::FontWeight::Bold);
		out.roles[static_cast<std::size_t>(ThemeTextRole::WindowTitle)] =
			makeRole("mono", 16.0f, Text::Colour(0.80f, 0.95f, 0.66f, 1.0f), Text::FontWeight::Bold);
		out.roles[static_cast<std::size_t>(ThemeTextRole::Placeholder)] =
			makeRole("mono", 13.0f, Text::Colour(0.52f, 0.64f, 0.48f, 0.85f));
		out.roles[static_cast<std::size_t>(ThemeTextRole::ToolTip)] =
			makeRole("mono", 13.0f, Text::Colour(0.84f, 0.96f, 0.74f, 1.0f));
		return out;
	}
	case ThemeAtlasRecipe::SciFiHolo: {
		out.name = "scifi_holo";
		const glm::fvec4 holoTint(0.58f, 0.96f, 1.12f, 0.92f);
		for (auto& elem : out.elements) {
			if (!elem.has_value()) continue;
			elem->metrics.cornerRadius = 2.0f;
			elem->metrics.borderWidth = 1.0f;
			for (auto& v : elem->variants) v.tint *= holoTint;
		}
		out.roles[static_cast<std::size_t>(ThemeTextRole::Body)] =
			makeRole("sans", 16.0f, Text::Colour(0.72f, 0.94f, 1.0f, 1.0f));
		out.roles[static_cast<std::size_t>(ThemeTextRole::Label)] =
			makeRole("sans", 15.0f, Text::Colour(0.54f, 0.90f, 1.0f, 1.0f));
		out.roles[static_cast<std::size_t>(ThemeTextRole::Heading)] =
			makeRole("sans", 24.0f, Text::Colour(0.88f, 0.98f, 1.0f, 1.0f), Text::FontWeight::Bold);
		out.roles[static_cast<std::size_t>(ThemeTextRole::WindowTitle)] =
			makeRole("sans", 18.0f, Text::Colour(0.42f, 0.96f, 1.0f, 1.0f), Text::FontWeight::Bold);
		out.roles[static_cast<std::size_t>(ThemeTextRole::Placeholder)] =
			makeRole("sans", 14.0f, Text::Colour(0.40f, 0.68f, 0.80f, 0.85f));
		out.roles[static_cast<std::size_t>(ThemeTextRole::ToolTip)] =
			makeRole("sans", 14.0f, Text::Colour(0.76f, 0.96f, 1.0f, 1.0f));
		return out;
	}
	}
	return out;
}

ThemeDefinition makePresetThemeDefinition(ThemeAtlasRecipe recipe, std::uint32_t seed)
{
	ThemeAtlasDefinition atlas;
	atlas.alias = "PROC";
	atlas.source = ThemeAtlasSource::Procedural;
	atlas.recipe = recipe == ThemeAtlasRecipe::Count ? ThemeAtlasRecipe::CrpgStone : recipe;
	atlas.proceduralSeed = seed;
	atlas.proceduralScalePercent = 100;

	const GuiThemeRecipe builtRecipe = guiThemeRecipeFor(atlas.recipe);
	ThemeDefinition def = materializeGuiThemeRecipe(builtRecipe, { atlas }, nullptr);

	auto setSound = [&](ThemeSoundRole role, const char* cue) {
		def.sounds[static_cast<std::size_t>(role)] = cue;
	};
	switch (atlas.recipe) {
	case ThemeAtlasRecipe::Parchment:
		setSound(ThemeSoundRole::Hover, "sfx/ui_parchment_hover");
		setSound(ThemeSoundRole::Click, "sfx/ui_quill_click");
		setSound(ThemeSoundRole::Confirm, "sfx/ui_wax_seal");
		setSound(ThemeSoundRole::Cancel, "sfx/ui_page_turn");
		setSound(ThemeSoundRole::WindowOpen, "sfx/ui_book_open");
		setSound(ThemeSoundRole::WindowClose, "sfx/ui_book_close");
		setSound(ThemeSoundRole::Error, "sfx/ui_quill_scratch");
		break;
	case ThemeAtlasRecipe::TacticalMilitary:
		setSound(ThemeSoundRole::Hover, "sfx/ui_tac_tick");
		setSound(ThemeSoundRole::Click, "sfx/ui_tac_switch");
		setSound(ThemeSoundRole::Confirm, "sfx/ui_radio_ack");
		setSound(ThemeSoundRole::Cancel, "sfx/ui_radio_nack");
		setSound(ThemeSoundRole::WindowOpen, "sfx/ui_hud_deploy");
		setSound(ThemeSoundRole::WindowClose, "sfx/ui_hud_stow");
		setSound(ThemeSoundRole::Error, "sfx/ui_tac_buzz");
		break;
	case ThemeAtlasRecipe::SciFiHolo:
		setSound(ThemeSoundRole::Hover, "sfx/ui_holo_ping");
		setSound(ThemeSoundRole::Click, "sfx/ui_holo_select");
		setSound(ThemeSoundRole::Confirm, "sfx/ui_holo_confirm");
		setSound(ThemeSoundRole::Cancel, "sfx/ui_holo_dismiss");
		setSound(ThemeSoundRole::WindowOpen, "sfx/ui_holo_materialize");
		setSound(ThemeSoundRole::WindowClose, "sfx/ui_holo_fade");
		setSound(ThemeSoundRole::Error, "sfx/ui_holo_fault");
		break;
	case ThemeAtlasRecipe::CrpgStone:
	case ThemeAtlasRecipe::Count:
		setSound(ThemeSoundRole::Hover, "sfx/ui_stone_hover");
		setSound(ThemeSoundRole::Click, "sfx/ui_stone_click");
		setSound(ThemeSoundRole::Confirm, "sfx/ui_stone_confirm");
		setSound(ThemeSoundRole::Cancel, "sfx/ui_stone_cancel");
		setSound(ThemeSoundRole::WindowOpen, "sfx/ui_stone_open");
		setSound(ThemeSoundRole::WindowClose, "sfx/ui_stone_close");
		setSound(ThemeSoundRole::Error, "sfx/ui_stone_error");
		break;
	}

	const glm::fvec4 primaryTint =
		(atlas.recipe == ThemeAtlasRecipe::Parchment) ? glm::fvec4(1.12f, 0.88f, 0.42f, 1.0f)
		: (atlas.recipe == ThemeAtlasRecipe::TacticalMilitary) ? glm::fvec4(0.95f, 0.78f, 0.25f, 1.0f)
		: (atlas.recipe == ThemeAtlasRecipe::SciFiHolo) ? glm::fvec4(0.28f, 0.92f, 1.0f, 1.0f)
		: glm::fvec4(1.15f, 0.96f, 0.56f, 1.0f);

	// Button.primary
	{
		ThemeStyleClassEntry entry;
		entry.element = ThemeElement::Button;
		entry.styleClass = "primary";
		ThemeSkinVariant idle;
		idle.stateMask = 0;
		idle.skin.atlas = "PROC";
		idle.skin.part = Procedural::GuiAtlasPart::ButtonIdle;
		idle.skin.slice = sliceOf(12.0f);
		idle.skin.tint = primaryTint;
		ThemeSkinVariant hover = idle;
		hover.stateMask = static_cast<WidgetState>(WidgetStateFlag::InMouseFocus);
		hover.skin.part = Procedural::GuiAtlasPart::ButtonHover;
		ThemeSkinLayerDefinition sheen;
		sheen.kind = ThemeSkinLayerKind::TintFill;
		sheen.blendMode = GuiBlendMode::Additive;
		sheen.tint = glm::fvec4(primaryTint.x, primaryTint.y, primaryTint.z, 0.22f);
		hover.skin.layers.push_back(sheen);
		entry.definition.skins.push_back(std::move(idle));
		entry.definition.skins.push_back(std::move(hover));
		entry.definition.metrics.padding = glm::fvec2(14.0f, 8.0f);
		def.styleClasses.push_back(std::move(entry));
	}
	// Button.close
	{
		ThemeStyleClassEntry entry;
		entry.element = ThemeElement::Button;
		entry.styleClass = "close";
		ThemeSkinVariant idle;
		idle.skin.atlas = "PROC";
		idle.skin.part = Procedural::GuiAtlasPart::ButtonIdle;
		idle.skin.slice = sliceOf(12.0f);
		idle.skin.tint = glm::fvec4(0.95f, 0.34f, 0.30f, 1.0f);
		entry.definition.skins.push_back(std::move(idle));
		entry.definition.metrics.padding = glm::fvec2(4.0f, 4.0f);
		def.styleClasses.push_back(std::move(entry));
	}
	// Button.icon
	{
		ThemeStyleClassEntry entry;
		entry.element = ThemeElement::Button;
		entry.styleClass = "icon";
		ThemeSkinVariant idle;
		idle.skin.atlas = "PROC";
		idle.skin.part = Procedural::GuiAtlasPart::Slot;
		entry.definition.skins.push_back(std::move(idle));
		entry.definition.metrics.padding = glm::fvec2(2.0f, 2.0f);
		def.styleClasses.push_back(std::move(entry));
	}
	// Panel.parchment (composable multi-layer: tiled fill + 9-slice frame + corner ornaments)
	{
		ThemeStyleClassEntry entry;
		entry.element = ThemeElement::Panel;
		entry.styleClass = "parchment";
		ThemeSkinVariant base;
		ThemeSkinLayerDefinition fill;
		fill.kind = ThemeSkinLayerKind::TiledFill;
		fill.atlas = "PROC";
		fill.part = Procedural::GuiAtlasPart::Parchment;
		fill.tint = glm::fvec4(1.0f, 0.96f, 0.88f, 1.0f);
		ThemeSkinLayerDefinition border;
		border.kind = ThemeSkinLayerKind::NineSlice;
		border.atlas = "PROC";
		border.part = Procedural::GuiAtlasPart::BorderStrip;
		border.slice = sliceOf(16.0f, 8.0f, 16.0f, 8.0f);
		ThemeSkinLayerDefinition corners;
		corners.kind = ThemeSkinLayerKind::CornerOrnaments;
		corners.atlas = "PROC";
		corners.part = Procedural::GuiAtlasPart::WindowCorner;
		corners.ornamentSize = glm::fvec2(24.0f, 24.0f);
		base.skin.layers.push_back(std::move(fill));
		base.skin.layers.push_back(std::move(border));
		base.skin.layers.push_back(std::move(corners));
		entry.definition.skins.push_back(std::move(base));
		def.styleClasses.push_back(std::move(entry));
	}
	// Panel.holo (composable multi-layer: translucent tint + additive cyan sheen)
	{
		ThemeStyleClassEntry entry;
		entry.element = ThemeElement::Panel;
		entry.styleClass = "holo";
		ThemeSkinVariant base;
		ThemeSkinLayerDefinition body;
		body.kind = ThemeSkinLayerKind::TintFill;
		body.tint = glm::fvec4(0.04f, 0.16f, 0.24f, 0.78f);
		ThemeSkinLayerDefinition glow;
		glow.kind = ThemeSkinLayerKind::TintFill;
		glow.blendMode = GuiBlendMode::Additive;
		glow.tint = glm::fvec4(0.10f, 0.58f, 0.78f, 0.18f);
		glow.inset = glm::fvec4(-2.0f);
		base.skin.layers.push_back(std::move(body));
		base.skin.layers.push_back(std::move(glow));
		entry.definition.skins.push_back(std::move(base));
		entry.definition.metrics.borderWidth = 1.0f;
		def.styleClasses.push_back(std::move(entry));
	}
	return def;
}

} // namespace Gui
} // namespace Lotte
