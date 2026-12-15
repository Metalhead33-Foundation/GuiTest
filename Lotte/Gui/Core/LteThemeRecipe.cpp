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

} // namespace Gui
} // namespace Lotte
