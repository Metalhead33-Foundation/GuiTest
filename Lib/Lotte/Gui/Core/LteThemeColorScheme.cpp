#include <Lotte/Gui/Core/LteThemeColorScheme.hpp>
#include <Elvavena/Util/Math/ElvMathUtil.hpp>
#include <algorithm>
#include <array>
#include <string>

namespace Lotte {
namespace Gui {

namespace {

/// @brief Names in the same order as the @ref ThemeColorMode enumerators.
constexpr std::array<const char*, static_cast<std::size_t>(ThemeColorMode::Count)> ColorModeNames = {
	"classic", "system", "dark"
};

/// @brief Builds a display-encoded colour from a `0xRRGGBB` literal.
Text::Colour hexColour(std::uint32_t rgb, float alpha = 1.0f) noexcept
{
	return Text::Colour(Elv::Util::fromUnorm8(static_cast<std::uint8_t>((rgb >> 16) & 0xffu)),
		Elv::Util::fromUnorm8(static_cast<std::uint8_t>((rgb >> 8) & 0xffu)),
		Elv::Util::fromUnorm8(static_cast<std::uint8_t>(rgb & 0xffu)), alpha);
}

/// @brief The light desktop token set: a light background, dark text.
ThemeColourTokens classicTokens() noexcept
{
	return ThemeColourTokens { hexColour(0xf0f0f0), hexColour(0xffffff), hexColour(0x1a1a1a),
		hexColour(0x595959), hexColour(0x0057b8), hexColour(0xb3261e) };
}

/// @brief The dark desktop token set: a dark background, light text.
ThemeColourTokens darkTokens() noexcept
{
	return ThemeColourTokens { hexColour(0x1e1e1e), hexColour(0x2b2b2b), hexColour(0xf0f0f0),
		hexColour(0xb0b0b0), hexColour(0x4cc2ff), hexColour(0xff6b6b) };
}

/// @brief The high-contrast token set: black surfaces, white text, a bright accent.
ThemeColourTokens highContrastTokens() noexcept
{
	return ThemeColourTokens { hexColour(0x000000), hexColour(0x000000), hexColour(0xffffff),
		hexColour(0xd9d9d9), hexColour(0xffff00), hexColour(0xff5555) };
}

/// @brief The surface token a text role is assumed to sit on.
Text::Colour roleBackingSurface(ThemeTextRole role, const ThemeColourTokens& tokens) noexcept
{
	switch (role) {
		case ThemeTextRole::Label:
		case ThemeTextRole::Placeholder:
		case ThemeTextRole::ToolTip:
			return tokens.surface;
		case ThemeTextRole::Body:
		case ThemeTextRole::Heading:
		case ThemeTextRole::WindowTitle:
			return tokens.background;
		case ThemeTextRole::Count:
		default:
			return tokens.background;
	}
}

/// @brief Repairs one text style against @p backing and reports when the floor was not reached.
void repairTextStyle(ThemeTextStyleDefinition& style, const Text::Colour& backing,
	bool highContrast, const std::string& label, std::vector<std::string>* problems)
{
	const Text::TextAttributes attributes = toTextAttributes(style);
	const float required = requiredTextContrast(attributes, highContrast);
	const Text::Colour repaired = ensureContrast(style.colour, backing, required);
	if (problems != nullptr && contrastRatio(repaired, backing) + 0.01f < required) {
		problems->push_back(
			label + ": the text colour cannot reach the required contrast on the scheme surface");
	}
	style.colour = repaired;
}

/// @brief Whether the appearance asserts a surface on the theme's behalf and repairs its text.
///
/// `Classic` is the theme as authored - the document's own surfaces are its surfaces, and this
/// layer has no reason to disagree with them. `Dark` and high contrast do assert a surface, so
/// they are the modes that repair.
bool assertsSurface(const ThemeAppearance& resolved) noexcept
{
	return resolved.highContrast || resolved.mode == ThemeColorMode::Dark;
}

} // namespace

const char* themeColorModeName(ThemeColorMode mode) noexcept
{
	const auto index = static_cast<std::size_t>(mode);
	return index < ColorModeNames.size() ? ColorModeNames[index] : "";
}

bool parseThemeColorMode(std::string_view name, ThemeColorMode& mode) noexcept
{
	for (std::size_t index = 0; index < ColorModeNames.size(); ++index) {
		if (name == ColorModeNames[index]) {
			mode = static_cast<ThemeColorMode>(index);
			return true;
		}
	}
	return false;
}

ThemeAppearance resolveThemeAppearance(ThemeAppearance requested,
	const SystemThemePreference& system) noexcept
{
	ThemeAppearance resolved = requested;
	if (resolved.mode == ThemeColorMode::System) {
		resolved.mode = system.prefersDark ? ThemeColorMode::Dark : ThemeColorMode::Classic;
	} else if (resolved.mode != ThemeColorMode::Dark) {
		// Anything that is not a real mode (including `Count`) is the authored look.
		resolved.mode = ThemeColorMode::Classic;
	}
	resolved.highContrast = resolved.highContrast || system.highContrast;
	return resolved;
}

ThemeColourTokens themeColourTokens(const ThemeAppearance& resolved) noexcept
{
	if (resolved.highContrast) {
		return highContrastTokens();
	}
	return resolved.mode == ThemeColorMode::Dark ? darkTokens() : classicTokens();
}

ThemeMetricTokens themeMetricTokens(const ThemeAppearance& resolved) noexcept
{
	ThemeMetricTokens tokens;
	if (resolved.highContrast) {
		tokens.borderWidth = 2.0f;
		tokens.focusInset = 4.0f;
		tokens.focusDash = 3.0f;
		tokens.minimumControlSize = 28.0f;
	}
	return tokens;
}

ThemeMetricTokens scaledMetricTokens(const ThemeMetricTokens& tokens, const DpiScale& scale) noexcept
{
	const float device = normaliseDpiScale(scale).device;
	ThemeMetricTokens scaled;
	scaled.borderWidth = static_cast<float>(dpiLogicalToPixels(tokens.borderWidth, device));
	scaled.focusInset = static_cast<float>(dpiLogicalToPixels(tokens.focusInset, device));
	scaled.focusDash = static_cast<float>(dpiLogicalToPixels(tokens.focusDash, device));
	scaled.minimumControlSize =
		static_cast<float>(dpiLogicalToPixels(tokens.minimumControlSize, device));
	return scaled;
}

void applyThemeAppearance(ThemeDefinition& definition, const ThemeAppearance& appearance,
	std::vector<std::string>* problems)
{
	// A bare definition carries no system knowledge; `System` falls back to the authored look.
	const ThemeAppearance resolved = resolveThemeAppearance(appearance, SystemThemePreference {});
	if (!assertsSurface(resolved)) {
		return;
	}
	const ThemeColourTokens tokens = themeColourTokens(resolved);
	const ThemeMetricTokens metrics = themeMetricTokens(resolved);
	for (std::size_t index = 0; index < definition.roles.size(); ++index) {
		if (!definition.roles[index].has_value()) {
			continue;
		}
		const auto role = static_cast<ThemeTextRole>(index);
		repairTextStyle(*definition.roles[index], roleBackingSurface(role, tokens),
			resolved.highContrast, std::string("role '") + themeTextRoleName(role) + "'", problems);
	}
	for (std::size_t index = 0; index < definition.elements.size(); ++index) {
		if (!definition.elements[index].has_value()) {
			continue;
		}
		ThemeElementDefinition& element = *definition.elements[index];
		if (resolved.highContrast) {
			element.metrics.borderWidth = std::max(element.metrics.borderWidth, metrics.borderWidth);
		}
		if (element.textStyle.has_value()) {
			const auto kind = static_cast<ThemeElement>(index);
			repairTextStyle(*element.textStyle, tokens.surface, resolved.highContrast,
				std::string("element '") + themeElementName(kind) + "'", problems);
		}
	}
}

AppearanceTheme::AppearanceTheme(const Theme& baseTheme, const ThemeAppearance& appearance)
	: base(baseTheme),
	  resolvedAppearance(resolveThemeAppearance(appearance, SystemThemePreference {})),
	  colourTokens_(themeColourTokens(resolvedAppearance)),
	  metricTokens_(themeMetricTokens(resolvedAppearance))
{
}

std::string_view AppearanceTheme::name() const
{
	return base.name();
}

std::optional<ThemeSkin> AppearanceTheme::skin(ThemeElement element, WidgetState state) const
{
	return base.skin(element, state);
}

std::optional<ThemeSkin> AppearanceTheme::skin(ThemeElement element, std::string_view styleClass,
	WidgetState state) const
{
	return base.skin(element, styleClass, state);
}

Text::TextAttributes AppearanceTheme::textStyle(ThemeTextRole role, WidgetState state) const
{
	Text::TextAttributes style = base.textStyle(role, state);
	if (assertsSurface(resolvedAppearance)) {
		style.colour = ensureContrast(style.colour, roleBackingSurface(role, colourTokens_),
			requiredTextContrast(style, resolvedAppearance.highContrast));
	}
	return style;
}

std::optional<Text::TextAttributes> AppearanceTheme::elementTextStyle(ThemeElement element,
	WidgetState state) const
{
	std::optional<Text::TextAttributes> style = base.elementTextStyle(element, state);
	if (!style.has_value() || !assertsSurface(resolvedAppearance)) {
		return style;
	}
	style->colour = ensureContrast(style->colour, colourTokens_.surface,
		requiredTextContrast(*style, resolvedAppearance.highContrast));
	return style;
}

std::optional<Text::TextAttributes> AppearanceTheme::elementTextStyle(ThemeElement element,
	std::string_view styleClass, WidgetState state) const
{
	std::optional<Text::TextAttributes> style = base.elementTextStyle(element, styleClass, state);
	if (!style.has_value() || !assertsSurface(resolvedAppearance)) {
		return style;
	}
	style->colour = ensureContrast(style->colour, colourTokens_.surface,
		requiredTextContrast(*style, resolvedAppearance.highContrast));
	return style;
}

ThemeMetrics AppearanceTheme::metrics(ThemeElement element) const
{
	ThemeMetrics answer = base.metrics(element);
	if (resolvedAppearance.highContrast) {
		answer.borderWidth = std::max(answer.borderWidth, metricTokens_.borderWidth);
	}
	return answer;
}

ThemeMetrics AppearanceTheme::metrics(ThemeElement element, std::string_view styleClass) const
{
	ThemeMetrics answer = base.metrics(element, styleClass);
	if (resolvedAppearance.highContrast) {
		answer.borderWidth = std::max(answer.borderWidth, metricTokens_.borderWidth);
	}
	return answer;
}

std::string_view AppearanceTheme::soundCue(ThemeSoundRole role) const
{
	return base.soundCue(role);
}

} // namespace Gui
} // namespace Lotte

