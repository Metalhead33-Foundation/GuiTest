/**
 * @file ThemeAppearanceTests.cpp
 * @brief CPU tests for the WCAG contrast solver and the Classic/System/Dark appearance layer.
 *
 * The numbers are the published WCAG 2.1 reference points (black on white is 21:1, `#767676` on
 * white sits just above 4.5:1); the rest pin properties the resolver relies on - the solver keeps
 * an already compliant colour, repairs a failing one, preserves alpha, and a disabled caption
 * stays legible against the surface it is drawn on.
 */
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <Lotte/Gui/Controls/LteButton.hpp>
#include <Lotte/Gui/Core/LteThemeColorScheme.hpp>
#include <Lotte/Gui/Core/LteThemeContrast.hpp>
#include <Lotte/Gui/Core/LteThemeDefinition.hpp>
#include <glm/glm.hpp>
#include <cmath>
#include <string_view>
#include <vector>

namespace {

using namespace Lotte::Gui;

/// @brief A button that exposes the protected caption colour for the disabled-state test.
class ExposedButton final : public Button {
public:
	using Button::Button;
	glm::fvec4 captionColour() const noexcept { return Button::captionColour(); }
};

/// @brief The surface token a role is documented to be measured against.
Lotte::Text::Colour backingFor(ThemeTextRole role, const ThemeColourTokens& tokens)
{
	switch (role) {
		case ThemeTextRole::Label:
		case ThemeTextRole::Placeholder:
		case ThemeTextRole::ToolTip:
			return tokens.surface;
		default:
			return tokens.background;
	}
}

} // namespace

TEST_CASE("WCAG contrast matches the published reference values", "[theme][contrast]")
{
	const Lotte::Text::Colour white(1.0f, 1.0f, 1.0f, 1.0f);
	const Lotte::Text::Colour black(0.0f, 0.0f, 0.0f, 1.0f);
	CHECK(contrastRatio(white, black) == Catch::Approx(21.0f).margin(0.01f));
	CHECK(contrastRatio(black, white) == Catch::Approx(contrastRatio(white, black)));
	CHECK(contrastRatio(white, white) == Catch::Approx(1.0f));
	CHECK(relativeLuminance(white) == Catch::Approx(1.0f));
	CHECK(relativeLuminance(black) == Catch::Approx(0.0f));
	// `#767676` on white is the WCAG 1.4.3 boundary colour: just over 4.5:1.
	const Lotte::Text::Colour boundary(
		118.0f / 255.0f, 118.0f / 255.0f, 118.0f / 255.0f, 1.0f);
	CHECK(contrastRatio(boundary, white) == Catch::Approx(4.54f).margin(0.02f));
	CHECK(contrastRatio(boundary, white) >= minimumNormalTextContrast);
	// Alpha does not enter luminance.
	CHECK(relativeLuminance(Lotte::Text::Colour(1.0f, 1.0f, 1.0f, 0.2f)) == Catch::Approx(1.0f));
	// The transfer function is the sRGB one, not a raw value.
	CHECK(lineariseColourChannel(0.0f) == Catch::Approx(0.0f));
	CHECK(lineariseColourChannel(0.5f) == Catch::Approx(0.2140f).margin(0.002f));
	CHECK(lineariseColourChannel(1.0f) == Catch::Approx(1.0f));
}

TEST_CASE("Large text follows the WCAG size thresholds", "[theme][contrast]")
{
	Lotte::Text::TextAttributes style;
	style.size = 16.0f;
	CHECK_FALSE(isLargeText(style));
	CHECK(requiredTextContrast(style) == Catch::Approx(minimumNormalTextContrast));
	style.size = 24.0f;
	CHECK(isLargeText(style));
	CHECK(requiredTextContrast(style) == Catch::Approx(minimumLargeTextContrast));
	// 18 px bold is not yet large; 18.67 px bold is.
	style.size = 18.0f;
	style.weight = Lotte::Text::FontWeight::Bold;
	CHECK_FALSE(isLargeText(style));
	style.size = 19.0f;
	CHECK(isLargeText(style));
	// The legacy bold flag counts through the effective weight.
	style.bold = true;
	style.weight = Lotte::Text::FontWeight::Normal;
	CHECK(isLargeText(style));
	// High contrast raises both thresholds.
	style.size = 16.0f;
	style.bold = false;
	style.weight = Lotte::Text::FontWeight::Normal;
	CHECK(requiredTextContrast(style, true) == Catch::Approx(minimumHighContrastTextContrast));
	style.size = 30.0f;
	CHECK(requiredTextContrast(style, true)
		  == Catch::Approx(minimumHighContrastLargeTextContrast));
}

TEST_CASE("A failing foreground is repaired to the nearest compliant luminance", "[theme][contrast]")
{
	const Lotte::Text::Colour white(1.0f, 1.0f, 1.0f, 1.0f);
	// A ratio at or below 1 is no requirement at all.
	const Lotte::Text::Colour compliant(0.9f, 0.9f, 0.9f, 0.5f);
	CHECK(ensureContrast(compliant, white, 0.0f) == compliant);
	// An already compliant foreground is returned untouched, alpha included.
	const Lotte::Text::Colour dark(0.05f, 0.05f, 0.05f, 1.0f);
	CHECK(ensureContrast(dark, white, minimumNormalTextContrast) == dark);
	// A failing light grey on white is darkened until it meets 4.5:1.
	const Lotte::Text::Colour lightGrey(0.85f, 0.85f, 0.85f, 0.4f);
	const Lotte::Text::Colour repaired = ensureContrast(lightGrey, white, minimumNormalTextContrast);
	CHECK(contrastRatio(repaired, white) >= minimumNormalTextContrast);
	CHECK(relativeLuminance(repaired) < relativeLuminance(lightGrey));
	CHECK(repaired.a == Catch::Approx(0.4f));
	// On a dark surface a failing dark colour is lifted, not pushed darker.
	const Lotte::Text::Colour darkSurface(0.1f, 0.1f, 0.1f, 1.0f);
	const Lotte::Text::Colour darkText(0.2f, 0.2f, 0.2f, 1.0f);
	const Lotte::Text::Colour lifted = ensureContrast(darkText, darkSurface, minimumNormalTextContrast);
	CHECK(contrastRatio(lifted, darkSurface) >= minimumNormalTextContrast);
	CHECK(relativeLuminance(lifted) > relativeLuminance(darkText));
	// Deterministic.
	CHECK(ensureContrast(lightGrey, white, minimumNormalTextContrast) == repaired);
	// Hue survives: a light red darkens to a red, not to grey.
	const Lotte::Text::Colour lightRed(1.0f, 0.5f, 0.5f, 1.0f);
	const Lotte::Text::Colour darkenedRed = ensureContrast(lightRed, white, minimumNormalTextContrast);
	CHECK(contrastRatio(darkenedRed, white) >= minimumNormalTextContrast);
	CHECK(darkenedRed.r > darkenedRed.g);
	CHECK(darkenedRed.r > darkenedRed.b);
	// A mid-grey background can make a ratio unattainable: the solver returns the better extreme
	// and never a colour that is worse than white or black.
	const Lotte::Text::Colour midGrey(0.5f, 0.5f, 0.5f, 1.0f);
	const Lotte::Text::Colour best =
		ensureContrast(Lotte::Text::Colour(0.45f, 0.45f, 0.45f, 1.0f), midGrey,
			minimumHighContrastTextContrast);
	const float bestRatio = contrastRatio(best, midGrey);
	CHECK(bestRatio < minimumHighContrastTextContrast);
	CHECK(bestRatio >= contrastRatio(white, midGrey) - 0.001f);
	CHECK(bestRatio >= contrastRatio(Lotte::Text::Colour(0.0f, 0.0f, 0.0f, 1.0f), midGrey) - 0.001f);
}

TEST_CASE("Disabled text stays legible and still looks disabled", "[theme][contrast]")
{
	const Lotte::Text::Colour surface(0.10f, 0.11f, 0.14f, 1.0f);
	const Lotte::Text::Colour enabled(0.95f, 0.91f, 0.79f, 1.0f);
	const Lotte::Text::Colour disabled = disabledForeground(enabled, surface);
	CHECK(contrastRatio(disabled, surface) >= minimumDisabledTextContrast);
	CHECK(disabled != enabled);
	CHECK(disabled.a == Catch::Approx(enabled.a));
	// On a light surface, and from a colour that was already low-contrast, the floor still holds.
	const Lotte::Text::Colour lightSurface(0.94f, 0.94f, 0.94f, 1.0f);
	const Lotte::Text::Colour lower = disabledForeground(
		Lotte::Text::Colour(0.80f, 0.80f, 0.80f, 1.0f), lightSurface);
	CHECK(contrastRatio(lower, lightSurface) >= minimumDisabledTextContrast);
	// blendTowards clamps and interpolates alpha too.
	const Lotte::Text::Colour half =
		blendTowards(Lotte::Text::Colour(0.0f), Lotte::Text::Colour(1.0f), 0.5f);
	CHECK(half.r == Catch::Approx(0.5f));
	CHECK(blendTowards(Lotte::Text::Colour(0.2f), Lotte::Text::Colour(0.8f), 2.0f).r
		  == Catch::Approx(0.8f));
	// disabledTint is the renderer's old 0.55/0.75 dim as a named rule.
	const Lotte::Text::Colour tint(1.0f, 0.8f, 0.6f, 1.0f);
	const Lotte::Text::Colour dimmed = disabledTint(tint);
	CHECK(dimmed.r == Catch::Approx(0.55f).margin(0.001f));
	CHECK(dimmed.g == Catch::Approx(0.44f).margin(0.001f));
	CHECK(dimmed.b == Catch::Approx(0.33f).margin(0.001f));
	CHECK(dimmed.a == Catch::Approx(0.75f));
}

TEST_CASE("Colour modes resolve against the system preference", "[theme][appearance]")
{
	ThemeColorMode mode = ThemeColorMode::Count;
	CHECK(parseThemeColorMode("dark", mode));
	CHECK(mode == ThemeColorMode::Dark);
	CHECK(std::string_view(themeColorModeName(ThemeColorMode::Classic)) == "classic");
	CHECK_FALSE(parseThemeColorMode("DARK", mode));
	CHECK_FALSE(parseThemeColorMode("high", mode));

	// Classic and Dark pass through; System follows the host.
	CHECK(resolveThemeAppearance(ThemeAppearance { ThemeColorMode::Classic, false },
			  SystemThemePreference { true, false }).mode == ThemeColorMode::Classic);
	CHECK(resolveThemeAppearance(ThemeAppearance { ThemeColorMode::Dark, false },
			  SystemThemePreference { false, false }).mode == ThemeColorMode::Dark);
	CHECK(resolveThemeAppearance(ThemeAppearance { ThemeColorMode::System, false },
			  SystemThemePreference { true, false }).mode == ThemeColorMode::Dark);
	CHECK(resolveThemeAppearance(ThemeAppearance { ThemeColorMode::System, false },
			  SystemThemePreference { false, false }).mode == ThemeColorMode::Classic);
	// High contrast is the OR of the request and the system.
	CHECK(resolveThemeAppearance(ThemeAppearance { ThemeColorMode::Classic, false },
			  SystemThemePreference { false, true }).highContrast);
	CHECK(resolveThemeAppearance(ThemeAppearance { ThemeColorMode::Classic, true },
			  SystemThemePreference { false, false }).highContrast);
	// `Count` is not a mode: it resolves to the authored look.
	CHECK(resolveThemeAppearance(ThemeAppearance { ThemeColorMode::Count, false },
			  SystemThemePreference { true, false }).mode == ThemeColorMode::Classic);
}

TEST_CASE("Every built-in token set meets its own contrast floor", "[theme][appearance]")
{
	const ThemeAppearance appearances[] = {
		ThemeAppearance { ThemeColorMode::Classic, false },
		ThemeAppearance { ThemeColorMode::Dark, false },
		ThemeAppearance { ThemeColorMode::Classic, true },
	};
	for (const ThemeAppearance& appearance : appearances) {
		const ThemeColourTokens tokens = themeColourTokens(appearance);
		CHECK(contrastRatio(tokens.text, tokens.background) >= minimumHighContrastTextContrast);
		CHECK(contrastRatio(tokens.text, tokens.surface) >= minimumHighContrastTextContrast);
		CHECK(contrastRatio(tokens.textMuted, tokens.background) >= minimumNormalTextContrast);
		CHECK(contrastRatio(tokens.accent, tokens.background) >= minimumNormalTextContrast);
		CHECK(contrastRatio(tokens.accent, tokens.surface) >= minimumComponentContrast);
	}
	// Dark really is darker than classic.
	const ThemeAppearance dark { ThemeColorMode::Dark, false };
	const ThemeAppearance classic { ThemeColorMode::Classic, false };
	CHECK(relativeLuminance(themeColourTokens(dark).background)
		  < relativeLuminance(themeColourTokens(classic).background));
	// High contrast ignores the mode and uses the black/white set.
	CHECK(relativeLuminance(themeColourTokens(ThemeAppearance { ThemeColorMode::Dark, true }).background)
		  == Catch::Approx(0.0f));
}

TEST_CASE("Metric tokens are logical and scale through the DPI rounding rule", "[theme][appearance]")
{
	const ThemeAppearance normal { ThemeColorMode::Classic, false };
	const ThemeAppearance high { ThemeColorMode::Classic, true };
	const ThemeMetricTokens normalTokens = themeMetricTokens(normal);
	const ThemeMetricTokens highTokens = themeMetricTokens(high);
	CHECK(highTokens.borderWidth > normalTokens.borderWidth);
	CHECK(highTokens.focusInset > normalTokens.focusInset);
	CHECK(highTokens.minimumControlSize >= normalTokens.minimumControlSize);
	// At 1.5x a 2 logical-pixel high-contrast border is 3 physical pixels.
	const ThemeMetricTokens scaled = scaledMetricTokens(highTokens, DpiScale { 1.5f, 1.0f });
	CHECK(scaled.borderWidth == Catch::Approx(3.0f));
	CHECK(scaled.focusInset == Catch::Approx(6.0f));
	// A one-unit token never collapses to zero at a fractional display scale.
	const ThemeMetricTokens unit { 1.0f, 1.0f, 1.0f, 1.0f };
	CHECK(scaledMetricTokens(unit, DpiScale { 1.25f, 1.0f }).borderWidth >= 1.0f);
}

TEST_CASE("Applying an appearance assumes a surface and repairs only failing text", "[theme][appearance]")
{
	ThemeDefinition definition;
	definition.name = "synthetic";
	// A theme authored for a light desktop: dark body text, a large heading, a low-contrast
	// placeholder and a dark button caption on a 1 px border.
	ThemeTextStyleDefinition body;
	body.size = 16.0f;
	body.colour = Lotte::Text::Colour(0.1f, 0.1f, 0.1f, 1.0f);
	definition.roles[static_cast<std::size_t>(ThemeTextRole::Body)] = body;
	ThemeTextStyleDefinition heading;
	heading.size = 32.0f;
	heading.colour = Lotte::Text::Colour(0.3f, 0.3f, 0.3f, 1.0f);
	definition.roles[static_cast<std::size_t>(ThemeTextRole::Heading)] = heading;
	ThemeTextStyleDefinition placeholder;
	placeholder.size = 14.0f;
	placeholder.colour = Lotte::Text::Colour(0.8f, 0.8f, 0.8f, 1.0f);
	definition.roles[static_cast<std::size_t>(ThemeTextRole::Placeholder)] = placeholder;
	ThemeElementDefinition button;
	button.metrics.borderWidth = 1.0f;
	ThemeTextStyleDefinition caption;
	caption.size = 20.0f;
	caption.colour = Lotte::Text::Colour(0.2f, 0.2f, 0.2f, 1.0f);
	button.textStyle = caption;
	definition.elements[static_cast<std::size_t>(ThemeElement::Button)] = button;

	// Classic: the theme as authored - nothing is repainted, not even the low-contrast
	// placeholder, because Classic asserts no surface to measure it against.
	ThemeDefinition classic = definition;
	std::vector<std::string> classicProblems;
	applyThemeAppearance(classic, ThemeAppearance { ThemeColorMode::Classic, false },
		&classicProblems);
	CHECK(classicProblems.empty());
	CHECK(classic.roles[static_cast<std::size_t>(ThemeTextRole::Body)]->colour
		  == definition.roles[static_cast<std::size_t>(ThemeTextRole::Body)]->colour);
	CHECK(classic.roles[static_cast<std::size_t>(ThemeTextRole::Heading)]->colour
		  == definition.roles[static_cast<std::size_t>(ThemeTextRole::Heading)]->colour);
	CHECK(classic.roles[static_cast<std::size_t>(ThemeTextRole::Placeholder)]->colour
		  == definition.roles[static_cast<std::size_t>(ThemeTextRole::Placeholder)]->colour);
	CHECK(classic.elements[static_cast<std::size_t>(ThemeElement::Button)]->textStyle->colour
		  == definition.elements[static_cast<std::size_t>(ThemeElement::Button)]->textStyle->colour);
	CHECK(classic.elements[static_cast<std::size_t>(ThemeElement::Button)]->metrics.borderWidth
		  == Catch::Approx(1.0f));

	// Dark: the same light-authored colours now sit on a dark surface, so the failing ones lift.
	ThemeDefinition dark = definition;
	std::vector<std::string> darkProblems;
	applyThemeAppearance(dark, ThemeAppearance { ThemeColorMode::Dark, false }, &darkProblems);
	CHECK(darkProblems.empty());
	const ThemeColourTokens darkTokens =
		themeColourTokens(ThemeAppearance { ThemeColorMode::Dark, false });
	for (const ThemeTextRole role : { ThemeTextRole::Body, ThemeTextRole::Heading,
			 ThemeTextRole::Placeholder }) {
		const ThemeTextStyleDefinition& style = *dark.roles[static_cast<std::size_t>(role)];
		const float required = requiredTextContrast(toTextAttributes(style), false);
		CHECK(contrastRatio(style.colour, backingFor(role, darkTokens)) >= required);
	}
	CHECK(relativeLuminance(dark.roles[static_cast<std::size_t>(ThemeTextRole::Body)]->colour)
		  > relativeLuminance(definition.roles[static_cast<std::size_t>(ThemeTextRole::Body)]->colour));
	const ThemeTextStyleDefinition& darkCaption =
		*dark.elements[static_cast<std::size_t>(ThemeElement::Button)]->textStyle;
	CHECK(contrastRatio(darkCaption.colour, darkTokens.surface) >= minimumNormalTextContrast);
}

TEST_CASE("High contrast raises the text floor and the border token", "[theme][appearance]")
{
	ThemeDefinition definition;
	ThemeTextStyleDefinition label;
	label.size = 16.0f;
	label.colour = Lotte::Text::Colour(0.45f, 0.45f, 0.45f, 1.0f);
	definition.roles[static_cast<std::size_t>(ThemeTextRole::Label)] = label;
	ThemeElementDefinition button;
	button.metrics.borderWidth = 0.0f;
	ThemeTextStyleDefinition caption;
	caption.size = 30.0f; // large: the enhanced large-text threshold applies
	caption.colour = Lotte::Text::Colour(0.42f, 0.42f, 0.42f, 1.0f);
	button.textStyle = caption;
	definition.elements[static_cast<std::size_t>(ThemeElement::Button)] = button;

	ThemeDefinition high = definition;
	std::vector<std::string> problems;
	applyThemeAppearance(high, ThemeAppearance { ThemeColorMode::Classic, true }, &problems);
	CHECK(problems.empty());
	const ThemeColourTokens tokens =
		themeColourTokens(ThemeAppearance { ThemeColorMode::Classic, true });
	const ThemeTextStyleDefinition& repairedLabel =
		*high.roles[static_cast<std::size_t>(ThemeTextRole::Label)];
	CHECK(contrastRatio(repairedLabel.colour, tokens.surface)
		  >= minimumHighContrastTextContrast);
	const ThemeTextStyleDefinition& repairedCaption =
		*high.elements[static_cast<std::size_t>(ThemeElement::Button)]->textStyle;
	CHECK(contrastRatio(repairedCaption.colour, tokens.surface)
		  >= minimumHighContrastLargeTextContrast);
	// Large text is repaired to its own (lower) enhanced floor, not to the normal-text one.
	CHECK(contrastRatio(repairedCaption.colour, tokens.surface)
		  < minimumHighContrastTextContrast);
	// A zero border is raised to the high-contrast token; a heavier one is never shrunk.
	CHECK(high.elements[static_cast<std::size_t>(ThemeElement::Button)]->metrics.borderWidth
		  >= themeMetricTokens(ThemeAppearance { ThemeColorMode::Classic, true }).borderWidth);
	ThemeDefinition heavier = definition;
	heavier.elements[static_cast<std::size_t>(ThemeElement::Button)]->metrics.borderWidth = 3.0f;
	applyThemeAppearance(heavier, ThemeAppearance { ThemeColorMode::Classic, true });
	CHECK(heavier.elements[static_cast<std::size_t>(ThemeElement::Button)]->metrics.borderWidth
		  == Catch::Approx(3.0f));
}

TEST_CASE("The appearance wrapper repairs styles the base theme resolved", "[theme][appearance]")
{
	// A light-authored base theme: dark text that fails on a dark surface.
	ThemeDefinition definition;
	ThemeTextStyleDefinition label;
	label.size = 16.0f;
	label.colour = Lotte::Text::Colour(0.15f, 0.15f, 0.15f, 1.0f);
	definition.roles[static_cast<std::size_t>(ThemeTextRole::Label)] = label;
	ThemeElementDefinition button;
	button.metrics.borderWidth = 0.5f;
	ThemeTextStyleDefinition caption;
	caption.size = 16.0f;
	caption.colour = Lotte::Text::Colour(0.2f, 0.2f, 0.2f, 1.0f);
	button.textStyle = caption;
	definition.elements[static_cast<std::size_t>(ThemeElement::Button)] = button;
	const DefinitionTheme base(definition);

	// Classic delegates unchanged: the authored colours and metrics come back as they are.
	const AppearanceTheme classic(base, ThemeAppearance { ThemeColorMode::Classic, false });
	CHECK(classic.textStyle(ThemeTextRole::Label, 0u).colour == label.colour);
	CHECK(classic.metrics(ThemeElement::Button).borderWidth == Catch::Approx(0.5f));

	// Dark repairs both the role and the element caption; high contrast raises the border too.
	const AppearanceTheme dark(base, ThemeAppearance { ThemeColorMode::Dark, false });
	CHECK(contrastRatio(dark.textStyle(ThemeTextRole::Label, 0u).colour,
			  dark.colourTokens().surface) >= minimumNormalTextContrast);
	const auto darkCaption = dark.elementTextStyle(ThemeElement::Button, 0u);
	REQUIRE(darkCaption.has_value());
	CHECK(contrastRatio(darkCaption->colour, dark.colourTokens().surface)
		  >= minimumNormalTextContrast);
	const AppearanceTheme high(base, ThemeAppearance { ThemeColorMode::Classic, true });
	CHECK(high.metrics(ThemeElement::Button).borderWidth
		  >= themeMetricTokens(ThemeAppearance { ThemeColorMode::Classic, true }).borderWidth);
	CHECK(contrastRatio(high.textStyle(ThemeTextRole::Label, 0u).colour,
			  high.colourTokens().surface) >= minimumHighContrastTextContrast);
	// A base theme with no opinion stays with no opinion.
	CHECK_FALSE(high.elementTextStyle(ThemeElement::CheckBox, 0u).has_value());
}

TEST_CASE("A themed disabled button keeps its caption legible", "[theme][appearance]")
{
	ThemeDefinition definition;
	ThemeTextStyleDefinition label;
	label.size = 16.0f;
	label.colour = Lotte::Text::Colour(0.95f, 0.91f, 0.79f, 1.0f);
	definition.roles[static_cast<std::size_t>(ThemeTextRole::Label)] = label;
	const DefinitionTheme theme(definition);

	ExposedButton button;
	ButtonStyle style = button.buttonStyle();
	style.faceDisabled = Lotte::Text::Colour(0.16f, 0.16f, 0.18f, 1.0f);
	button.setButtonStyle(style);
	button.setTheme(&theme, ThemeElement::PushButton);
	button.setEnabled(false);
	const glm::fvec4 caption = button.captionColour();
	// Legible against the disabled face, and dimmer than the theme's enabled label colour.
	CHECK(contrastRatio(caption, style.faceDisabled) >= minimumDisabledTextContrast);
	CHECK(caption != label.colour);
	CHECK(relativeLuminance(caption) < relativeLuminance(label.colour));
	// An unthemed button keeps its style's explicit disabled grey.
	ExposedButton flat;
	flat.setEnabled(false);
	CHECK(flat.captionColour() == flat.buttonStyle().textDisabled);
}
