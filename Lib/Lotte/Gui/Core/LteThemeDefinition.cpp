#include "Lotte/Gui/Core/LteThemeDefinition.hpp"
#include "Lotte/Gui/Core/LteThemeCss.hpp"
#include <algorithm>
#include <array>

namespace Lotte {
namespace Gui {

namespace {

/// @brief Names in the same order as the @ref ThemeElement enumerators.
constexpr std::array<const char*, ThemeElementCount> ElementNames = {
	"window_background", "window_border", "window_corner_top_left",
	"window_corner_top_right", "window_corner_bottom_left", "window_corner_bottom_right",
	"panel", "button", "push_button", "tool_button", "check_box", "tick_box",
	"radio_button", "text_box", "spin_box", "combo_box", "combo_box_arrow", "slider_track",
	"slider_thumb",
	"slider_track_plain", "slider_wedge_track", "slider_fill",
	"slider_track_vertical", "slider_track_vertical_plain", "slider_detent_horizontal",
	"slider_detent_vertical",
	"dial", "dial_tick", "dial_needle", "progress_track", "progress_fill", "scroll_track", "scroll_thumb", "scroll_area",
	"tab_bar", "tab_page", "tab_widget", "table_view", "table_header", "window_title_bar",
	"tool_tip", "menu_bar", "menu", "menu_item"
};

/// @brief Names in the same order as the @ref ThemeTextRole enumerators.
constexpr std::array<const char*, ThemeTextRoleCount> RoleNames = {
	"body", "label", "heading", "window_title", "placeholder", "tool_tip"
};

/// @brief Names in the same order as the @ref ThemeSoundRole enumerators.
constexpr std::array<const char*, ThemeSoundRoleCount> SoundRoleNames = {
	"hover", "click", "confirm", "cancel", "toggle", "slider_tick",
	"tab_switch", "window_open", "window_close", "error", "item_pickup", "item_drop"
};

/// @brief Names in the same order as the @ref ThemeAtlasSource enumerators.
constexpr std::array<const char*, 2> AtlasSourceNames = {"file", "procedural"};

/// @brief Names in the same order as the @ref ThemeAtlasRecipe enumerators.
constexpr std::array<const char*, static_cast<std::size_t>(ThemeAtlasRecipe::Count)> RecipeNames = {
	"crpg_stone", "parchment", "tactical_military", "scifi_holo"
};

/// @brief Names in the same order as the @ref ThemeSkinLayerKind enumerators.
constexpr std::array<const char*, 4> LayerKindNames = {
	"nine_slice", "tiled_fill", "corner_ornaments", "tint_fill"
};

/// @brief Names in the same order as the @ref GuiBlendMode enumerators.
constexpr std::array<const char*, 4> BlendModeNames = {
	"alpha", "premultiplied", "additive", "multiply"
};

/// @brief Number of set bits in a state mask, used to rank variants.
int stateBitCount(WidgetState state) noexcept
{
	int count = 0;
	while (state != 0) {
		count += static_cast<int>(state & 1u);
		state >>= 1u;
	}
	return count;
}

/// @brief Builds the `ThemeSkin` of a definition once its atlas is known.
std::optional<ThemeSkin> makeSkin(const ThemeSkinDefinition& source, const ThemeAtlasBinding& atlas)
{
	if (source.rect.isEmpty() || atlas.pixelSize.x <= 0.0f || atlas.pixelSize.y <= 0.0f) {
		return std::nullopt;
	}
	// The definition stores pixels because that is what an artist edits; the renderer
	// wants normalized UVs, so the conversion happens here, once per query.
	ThemeSkin skin;
	skin.binding = atlas.binding;
	const glm::fvec2 origin(static_cast<float>(source.rect.x), static_cast<float>(source.rect.y));
	const glm::fvec2 extent(static_cast<float>(source.rect.width),
							static_cast<float>(source.rect.height));
	skin.uv[0] = origin / atlas.pixelSize;
	skin.uv[1] = (origin + extent) / atlas.pixelSize;
	skin.tint = source.tint;
	skin.slice = source.slice;
	skin.sourceSize = extent;
	skin.blendMode = source.blendMode;
	return skin;
}

/// @brief Resolves one skin layer definition against the texture resolver.
std::optional<ThemeSkinLayer> makeSkinLayer(const ThemeSkinLayerDefinition& source,
											const ThemeTextureResolver& resolver)
{
	ThemeSkinLayer layer;
	layer.kind = source.kind;
	layer.blendMode = source.blendMode;
	layer.tint = source.tint;
	layer.slice = source.slice;
	layer.inset = source.inset;
	layer.ornamentSize = source.ornamentSize;
	layer.tileHorizontal = source.tileHorizontal;
	layer.tileVertical = source.tileVertical;
	if (source.kind == ThemeSkinLayerKind::TintFill) {
		return layer;
	}
	if (!resolver || source.atlas.empty()) {
		return std::nullopt;
	}
	const std::optional<ThemeAtlasBinding> atlas = resolver(source.atlas);
	if (!atlas.has_value() || atlas->pixelSize.x <= 0.0f || atlas->pixelSize.y <= 0.0f) {
		return std::nullopt;
	}
	ThemeRect rect = source.rect;
	if (source.part.has_value()) {
		const std::optional<ThemeRect> partRect =
			atlas->partRect ? atlas->partRect(*source.part) : std::nullopt;
		if (!partRect.has_value()) {
			return std::nullopt;
		}
		rect = *partRect;
	}
	if (rect.isEmpty()) {
		return std::nullopt;
	}
	const glm::fvec2 origin(static_cast<float>(rect.x), static_cast<float>(rect.y));
	const glm::fvec2 extent(static_cast<float>(rect.width), static_cast<float>(rect.height));
	layer.binding = atlas->binding;
	layer.uv[0] = origin / atlas->pixelSize;
	layer.uv[1] = (origin + extent) / atlas->pixelSize;
	layer.sourceSize = extent;
	if (source.part.has_value() && atlas->partTransform) {
		if (const std::optional<ThemePartTransform> transform = atlas->partTransform(*source.part)) {
			layer.flipHorizontal = transform->flipHorizontal;
			layer.flipVertical = transform->flipVertical;
			if (transform->tileHorizontal) layer.tileHorizontal = true;
			if (transform->tileVertical) layer.tileVertical = true;
			layer.sliceMirrorHorizontal = transform->sliceMirrorHorizontal;
			layer.sliceMirrorVertical = transform->sliceMirrorVertical;
		}
	}
	return layer;
}

/// @brief Resolves the best matching skin variant of one element definition.
std::optional<ThemeSkin> resolveElementSkin(const ThemeElementDefinition* definition,
											WidgetState state,
											const ThemeTextureResolver& resolver)
{
	if (definition == nullptr || definition->skins.empty()) {
		return std::nullopt;
	}
	const ThemeSkinVariant* best = nullptr;
	int bestBits = -1;
	for (const ThemeSkinVariant& variant : definition->skins) {
		if ((state & variant.stateMask) != variant.stateMask) continue;
		const int bits = stateBitCount(variant.stateMask);
		if (bits > bestBits) {
			best = &variant;
			bestBits = bits;
		}
	}
	if (best == nullptr) return std::nullopt;

	std::optional<ThemeSkin> skin;
	const bool hasBase = !best->skin.atlas.empty()
		&& (!best->skin.rect.isEmpty() || best->skin.part.has_value());
	if (hasBase && resolver) {
		const std::optional<ThemeAtlasBinding> atlas = resolver(best->skin.atlas);
		if (atlas.has_value()) {
			ThemeSkinDefinition resolved = best->skin;
			if (resolved.part.has_value()) {
				const std::optional<ThemeRect> rect =
					atlas->partRect ? atlas->partRect(*resolved.part) : std::nullopt;
				if (rect.has_value()) {
					resolved.rect = *rect;
				}
			}
			skin = makeSkin(resolved, *atlas);
			if (skin.has_value() && resolved.part.has_value() && atlas->partTransform) {
				if (const std::optional<ThemePartTransform> transform = atlas->partTransform(*resolved.part)) {
					skin->flipHorizontal = transform->flipHorizontal;
					skin->flipVertical = transform->flipVertical;
					skin->tileHorizontal = transform->tileHorizontal;
					skin->tileVertical = transform->tileVertical;
					skin->sliceMirrorHorizontal = transform->sliceMirrorHorizontal;
					skin->sliceMirrorVertical = transform->sliceMirrorVertical;
				}
			}
		}
	}

	if (!best->skin.layers.empty()) {
		if (!skin.has_value()) {
			skin = ThemeSkin{};
			skin->blendMode = best->skin.blendMode;
			skin->tint = best->skin.tint;
		}
		for (const ThemeSkinLayerDefinition& layerDef : best->skin.layers) {
			if (std::optional<ThemeSkinLayer> layer = makeSkinLayer(layerDef, resolver)) {
				skin->layers.push_back(std::move(*layer));
			}
		}
		if (skin->binding.texture == 0u && skin->layers.empty()) {
			return std::nullopt;
		}
	}
	return skin;
}

/// @brief Appends one validation message.
void addProblem(std::vector<std::string>& problems, std::string message)
{
	problems.push_back(std::move(message));
}

void validateElementDefinition(const ThemeDefinition& definition,
							   const std::string& elementName,
							   const ThemeElementDefinition& element,
							   std::vector<std::string>& problems)
{
	for (const ThemeSkinVariant& variant : element.skins) {
		const bool hasLayers = !variant.skin.layers.empty();
		if (!hasLayers) {
			if (variant.skin.atlas.empty()) {
				addProblem(problems, "theme: '" + elementName + "' has a skin without an atlas");
			} else if (definition.findAtlas(variant.skin.atlas) == nullptr) {
				addProblem(problems, "theme: '" + elementName + "' references unknown atlas '" +
										variant.skin.atlas + "'");
			}
			if (variant.skin.rect.isEmpty() && !variant.skin.part.has_value()) {
				addProblem(problems, "theme: '" + elementName +
										 "' has a skin with neither a rectangle nor a part");
			}
		} else if (!variant.skin.atlas.empty()
				   && definition.findAtlas(variant.skin.atlas) == nullptr) {
			addProblem(problems, "theme: '" + elementName + "' references unknown atlas '" +
									variant.skin.atlas + "'");
		}
		for (const ThemeSkinLayerDefinition& layer : variant.skin.layers) {
			if (layer.kind == ThemeSkinLayerKind::TintFill) {
				continue;
			}
			if (layer.atlas.empty()) {
				addProblem(problems, "theme: '" + elementName + "' has a layer without an atlas");
			} else if (definition.findAtlas(layer.atlas) == nullptr) {
				addProblem(problems, "theme: '" + elementName + "' layer references unknown atlas '" +
										layer.atlas + "'");
			}
			if (layer.rect.isEmpty() && !layer.part.has_value()) {
				addProblem(problems, "theme: '" + elementName +
										 "' has a layer with neither a rectangle nor a part");
			}
		}
	}
	if (element.textStyle.has_value() && element.textStyle->size <= 0.0f) {
		addProblem(problems, "theme: '" + elementName + "' has a non-positive text size");
	}
}

} // namespace

const char* themeElementName(ThemeElement element) noexcept
{
	const auto index = static_cast<std::size_t>(element);
	return index < ElementNames.size() ? ElementNames[index] : "";
}

bool parseThemeElement(std::string_view name, ThemeElement& element) noexcept
{
	for (std::size_t index = 0; index < ElementNames.size(); ++index) {
		if (name == ElementNames[index]) {
			element = static_cast<ThemeElement>(index);
			return true;
		}
	}
	return false;
}

const char* themeTextRoleName(ThemeTextRole role) noexcept
{
	const auto index = static_cast<std::size_t>(role);
	return index < RoleNames.size() ? RoleNames[index] : "";
}

bool parseThemeTextRole(std::string_view name, ThemeTextRole& role) noexcept
{
	for (std::size_t index = 0; index < RoleNames.size(); ++index) {
		if (name == RoleNames[index]) {
			role = static_cast<ThemeTextRole>(index);
			return true;
		}
	}
	return false;
}

const char* themeSoundRoleName(ThemeSoundRole role) noexcept
{
	const auto index = static_cast<std::size_t>(role);
	return index < SoundRoleNames.size() ? SoundRoleNames[index] : "";
}

bool parseThemeSoundRole(std::string_view name, ThemeSoundRole& role) noexcept
{
	for (std::size_t index = 0; index < SoundRoleNames.size(); ++index) {
		if (name == SoundRoleNames[index]) {
			role = static_cast<ThemeSoundRole>(index);
			return true;
		}
	}
	return false;
}

const char* themeAtlasSourceName(ThemeAtlasSource source) noexcept
{
	const auto index = static_cast<std::size_t>(source);
	return index < AtlasSourceNames.size() ? AtlasSourceNames[index] : "";
}

bool parseThemeAtlasSource(std::string_view name, ThemeAtlasSource& source) noexcept
{
	for (std::size_t index = 0; index < AtlasSourceNames.size(); ++index) {
		if (name == AtlasSourceNames[index]) {
			source = static_cast<ThemeAtlasSource>(index);
			return true;
		}
	}
	return false;
}

const char* themeAtlasRecipeName(ThemeAtlasRecipe recipe) noexcept
{
	const auto index = static_cast<std::size_t>(recipe);
	return index < RecipeNames.size() ? RecipeNames[index] : "";
}

bool parseThemeAtlasRecipe(std::string_view name, ThemeAtlasRecipe& recipe) noexcept
{
	for (std::size_t index = 0; index < RecipeNames.size(); ++index) {
		if (name == RecipeNames[index]) {
			recipe = static_cast<ThemeAtlasRecipe>(index);
			return true;
		}
	}
	return false;
}

const char* themeSkinLayerKindName(ThemeSkinLayerKind kind) noexcept
{
	const auto index = static_cast<std::size_t>(kind);
	return index < LayerKindNames.size() ? LayerKindNames[index] : "";
}

bool parseThemeSkinLayerKind(std::string_view name, ThemeSkinLayerKind& kind) noexcept
{
	for (std::size_t index = 0; index < LayerKindNames.size(); ++index) {
		if (name == LayerKindNames[index]) {
			kind = static_cast<ThemeSkinLayerKind>(index);
			return true;
		}
	}
	return false;
}

const char* guiBlendModeName(GuiBlendMode mode) noexcept
{
	const auto index = static_cast<std::size_t>(mode);
	return index < BlendModeNames.size() ? BlendModeNames[index] : "";
}

bool parseGuiBlendMode(std::string_view name, GuiBlendMode& mode) noexcept
{
	for (std::size_t index = 0; index < BlendModeNames.size(); ++index) {
		if (name == BlendModeNames[index]) {
			mode = static_cast<GuiBlendMode>(index);
			return true;
		}
	}
	return false;
}

Text::TextAttributes toTextAttributes(const ThemeTextStyleDefinition& style)
{
	Text::TextAttributes attributes;
	attributes.familyName = style.face;
	attributes.weight = style.weight;
	attributes.bold = Text::fontWeightIsBold(style.weight);
	attributes.size = style.size;
	attributes.colour = style.colour;
	attributes.italic = style.italic;
	attributes.underline = style.underline;
	attributes.strikethrough = style.strikethrough;
	attributes.shadowColour = style.shadowColour;
	attributes.shadowOffset = style.shadowOffset;
	attributes.shadowSoftness = style.shadowSoftness;
	attributes.outlineColour = style.outlineColour;
	attributes.outlineWidth = style.outlineWidth;
	return attributes;
}

const ThemeAtlasDefinition* ThemeDefinition::findAtlas(std::string_view alias) const noexcept
{
	for (const ThemeAtlasDefinition& atlas : atlases) {
		if (atlas.alias == alias) return &atlas;
	}
	return nullptr;
}

const ThemeElementDefinition* ThemeDefinition::findElement(ThemeElement element) const noexcept
{
	const auto index = static_cast<std::size_t>(element);
	if (index >= elements.size()) return nullptr;
	return elements[index].has_value() ? &*elements[index] : nullptr;
}

const ThemeElementDefinition* ThemeDefinition::findElement(ThemeElement element,
														   std::string_view styleClass) const noexcept
{
	if (styleClass.empty()) {
		return nullptr;
	}
	for (const ThemeStyleClassEntry& entry : styleClasses) {
		if (entry.element == element && entry.styleClass == styleClass) {
			return &entry.definition;
		}
	}
	return nullptr;
}

const ThemeTextStyleDefinition* ThemeDefinition::findRole(ThemeTextRole role) const noexcept
{
	const auto index = static_cast<std::size_t>(role);
	if (index >= roles.size()) return nullptr;
	return roles[index].has_value() ? &*roles[index] : nullptr;
}

std::string_view ThemeDefinition::findSound(ThemeSoundRole role) const noexcept
{
	const auto index = static_cast<std::size_t>(role);
	return index < sounds.size() ? std::string_view(sounds[index]) : std::string_view{};
}

DefinitionTheme::DefinitionTheme(ThemeDefinition definition, ThemeTextureResolver resolver)
	: data(std::move(definition)), textureResolver(std::move(resolver))
{
	// CSS is resolved once, here: a widget asks for its text style every frame, and a
	// libcss parse per frame would be absurd. A block that does not parse is reported by
	// `validate()` and leaves the explicit fields in place.
	resolveThemeCssInPlace(data, nullptr);
}

std::string_view DefinitionTheme::name() const
{
	return data.name;
}

std::optional<ThemeSkin> DefinitionTheme::skin(ThemeElement element, WidgetState state) const
{
	return resolveElementSkin(data.findElement(element), state, textureResolver);
}

std::optional<ThemeSkin> DefinitionTheme::skin(ThemeElement element, std::string_view styleClass,
											   WidgetState state) const
{
	if (!styleClass.empty()) {
		if (const ThemeElementDefinition* overrideDef = data.findElement(element, styleClass)) {
			if (std::optional<ThemeSkin> resolved =
					resolveElementSkin(overrideDef, state, textureResolver)) {
				return resolved;
			}
		}
	}
	return skin(element, state);
}

Text::TextAttributes DefinitionTheme::textStyle(ThemeTextRole role, WidgetState state) const
{
	// The state is part of the Theme contract for themes that distinguish a disabled
	// label; the data form keeps one style per role, so it is accepted and ignored.
	(void)state;
	const ThemeTextStyleDefinition* style = data.findRole(role);
	if (style == nullptr) return Text::TextAttributes{};
	return toTextAttributes(*style);
}

ThemeMetrics DefinitionTheme::metrics(ThemeElement element) const
{
	const ThemeElementDefinition* definition = data.findElement(element);
	return definition != nullptr ? definition->metrics : ThemeMetrics{};
}

ThemeMetrics DefinitionTheme::metrics(ThemeElement element, std::string_view styleClass) const
{
	if (!styleClass.empty()) {
		if (const ThemeElementDefinition* overrideDef = data.findElement(element, styleClass)) {
			return overrideDef->metrics;
		}
	}
	return metrics(element);
}

std::string_view DefinitionTheme::soundCue(ThemeSoundRole role) const
{
	return data.findSound(role);
}

std::optional<Text::TextAttributes> DefinitionTheme::elementTextStyle(ThemeElement element,
																	  WidgetState state) const
{
	(void)state;
	const ThemeElementDefinition* definition = data.findElement(element);
	if (definition == nullptr || !definition->textStyle.has_value()) {
		return std::nullopt;
	}
	return toTextAttributes(*definition->textStyle);
}

std::optional<Text::TextAttributes> DefinitionTheme::elementTextStyle(ThemeElement element,
																	  std::string_view styleClass,
																	  WidgetState state) const
{
	if (!styleClass.empty()) {
		if (const ThemeElementDefinition* overrideDef = data.findElement(element, styleClass)) {
			if (overrideDef->textStyle.has_value()) {
				return toTextAttributes(*overrideDef->textStyle);
			}
		}
	}
	return elementTextStyle(element, state);
}

std::vector<std::string> validate(const ThemeDefinition& definition)
{
	std::vector<std::string> problems;
	std::vector<std::string_view> aliases;
	for (const ThemeAtlasDefinition& atlas : definition.atlases) {
		if (atlas.alias.empty()) {
			addProblem(problems, "theme: an atlas has no alias");
			continue;
		}
		if (std::find(aliases.begin(), aliases.end(), atlas.alias) != aliases.end()) {
			addProblem(problems, "theme: duplicate atlas alias '" + atlas.alias + "'");
		}
		aliases.push_back(atlas.alias);
		if (atlas.source == ThemeAtlasSource::File && atlas.path.empty()) {
			addProblem(problems, "theme: file atlas '" + atlas.alias + "' has no path");
		}
		if (atlas.source == ThemeAtlasSource::Procedural && atlas.proceduralScalePercent == 0) {
			addProblem(problems,
					"theme: procedural atlas '" + atlas.alias + "' has a zero scale");
		}
	}

	for (std::size_t index = 0; index < definition.elements.size(); ++index) {
		const std::optional<ThemeElementDefinition>& element = definition.elements[index];
		if (!element.has_value()) continue;
		validateElementDefinition(definition,
								  themeElementName(static_cast<ThemeElement>(index)),
								  *element, problems);
	}
	for (std::size_t i = 0; i < definition.styleClasses.size(); ++i) {
		const ThemeStyleClassEntry& entry = definition.styleClasses[i];
		const std::string qualified = std::string(themeElementName(entry.element))
			+ "." + entry.styleClass;
		if (entry.styleClass.empty()) {
			addProblem(problems, "theme: style class on '"
				+ std::string(themeElementName(entry.element)) + "' is empty");
			continue;
		}
		for (std::size_t j = 0; j < i; ++j) {
			if (definition.styleClasses[j].element == entry.element
				&& definition.styleClasses[j].styleClass == entry.styleClass) {
				addProblem(problems, "theme: duplicate style class '" + qualified + "'");
				break;
			}
		}
		validateElementDefinition(definition, qualified, entry.definition, problems);
	}

	// A block libcss rejects is a problem in the document, not in a widget, so it belongs
	// in the same list as a dangling atlas alias.
	{
		ThemeDefinition probe = definition;
		std::vector<std::string> cssProblems;
		resolveThemeCssInPlace(probe, &cssProblems);
		problems.insert(problems.end(), cssProblems.begin(), cssProblems.end());
	}

	for (std::size_t index = 0; index < definition.roles.size(); ++index) {
		const std::optional<ThemeTextStyleDefinition>& role = definition.roles[index];
		if (role.has_value() && role->size <= 0.0f) {
			addProblem(problems, "theme: text role '" +
									std::string(themeTextRoleName(static_cast<ThemeTextRole>(index))) +
									"' has a non-positive size");
		}
	}
	return problems;
}

} // namespace Gui
} // namespace Lotte
