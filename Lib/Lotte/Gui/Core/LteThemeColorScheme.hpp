#ifndef LTETHEMECOLORSCHEME_HPP
#define LTETHEMECOLORSCHEME_HPP
/**
 * @file LteThemeColorScheme.hpp
 * @brief Classic/System/Dark colour modes, high contrast, and the tokens an appearance resolves to.
 *
 * A theme document is an explicit look: stone faces, gold trim, cream text. That is the right form
 * for a designed skin, and it is not enough for a production application, which also has to honour
 * three things a document cannot decide on its own:
 *
 * - **the user's colour mode** - a fixed look (`Classic`), the look the system prefers
 *   (`System`), or dark (`Dark`);
 * - **high contrast**, which raises what "readable" means to WCAG's enhanced thresholds and makes
 *   borders and focus indicators heavier;
 * - **legibility in every state**, including the disabled one a theme never styles.
 *
 * @section lte_theme_colour_scheme_surface Appearance is a surface assumption, plus repair
 *
 * Resolution does not repaint a theme. `AppearanceTheme` and `applyThemeAppearance()` treat the
 * resolved mode as *the surface the theme is assumed to sit on*, take the scheme's token colours
 * as that surface, and repair only the text colours that do not meet their required contrast
 * ratio against it (`LteThemeContrast.hpp`). A light-authored theme therefore becomes light text
 * under `Dark`; a theme authored for dark stone is left exactly as designed. Nothing is repainted
 * that already reads correctly, which is what keeps a designed skin recognisable across modes.
 *
 * `Classic` is the theme as authored: the document's own surfaces are its surfaces, so no surface
 * is assumed on its behalf and no text is repaired. `Dark` and high contrast are the two modes
 * that assert a surface - and therefore the two that repair.
 *
 * What this layer deliberately does not do yet is re-palette the *procedural atlas* - its materials
 * are generated pixels, not definition colours - so a dark mode changes definition colours and
 * metrics, not the stone. That is recorded as a TODO in `Lotte/README.md`.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Core/LteDpiScale.hpp>
#include <Lotte/Gui/Core/LteThemeContrast.hpp>
#include <Lotte/Gui/Core/LteThemeDefinition.hpp>
#include <cstdint>
#include <string_view>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief Which colour mode the theme should be resolved for. */
enum class ThemeColorMode : std::uint8_t {
	Classic, /**< The theme as authored; no surface is assumed on its behalf. */
	System,  /**< Follow the host's system preference; never survives resolution. */
	Dark,    /**< Resolve for a dark surface. */
	Count    /**< Number of modes; not a valid mode. */
};

/** @brief Stable file/JSON name of a colour mode. */
MH_LOTTE_API const char* themeColorModeName(ThemeColorMode mode) noexcept;
/** @brief Resolves a colour mode from its stable name. */
MH_LOTTE_API bool parseThemeColorMode(std::string_view name, ThemeColorMode& mode) noexcept;

/** @brief What the host knows about the operating system's appearance, if anything. */
struct SystemThemePreference {
	/** @brief True when the system's application appearance is dark. */
	bool prefersDark = false;
	/** @brief True when the system asks for a high-contrast presentation. */
	bool highContrast = false;
};

/** @brief The appearance a theme is resolved for after `System` has been resolved. */
struct ThemeAppearance {
	/** @brief Colour mode; never @ref ThemeColorMode::System after resolution. */
	ThemeColorMode mode = ThemeColorMode::Classic;
	/** @brief Whether the enhanced contrast thresholds and metric tokens apply. */
	bool highContrast = false;

	/** @brief Compares every field. */
	bool operator==(const ThemeAppearance&) const = default;
};

/**
 * @brief Resolves a requested appearance against the host's system preference.
 * @param requested Appearance the application asked for.
 * @param system What the host knows about the system.
 * @return @p requested with `System` turned into `Dark` or `Classic`, and @p highContrast true
 *         when either the request or the system asked for it.
 */
MH_LOTTE_API ThemeAppearance resolveThemeAppearance(ThemeAppearance requested,
	const SystemThemePreference& system) noexcept;

/** @brief The semantic colour tokens an appearance assumes a theme sits on. */
struct ThemeColourTokens {
	/** @brief Window/page background. */
	Text::Colour background;
	/** @brief Control faces, input fields and the surfaces captions sit on. */
	Text::Colour surface;
	/** @brief Primary foreground. */
	Text::Colour text;
	/** @brief Secondary foreground: placeholder hints and muted captions. */
	Text::Colour textMuted;
	/** @brief Focus ring, selection and link accent. */
	Text::Colour accent;
	/** @brief Validation error indicator and error text. */
	Text::Colour error;
};

/**
 * @brief The built-in colour tokens of an appearance.
 * @param resolved Resolved appearance (see @ref resolveThemeAppearance).
 * @return The high-contrast set when @ref ThemeAppearance::highContrast is set, otherwise the
 *         dark or light desktop set for the resolved mode.
 *
 * Each built-in set meets its own thresholds: text on background and surface at 7:1 or better,
 * muted text against the background and accent against the background at 4.5:1 or better, error
 * against the surface and background at 4.5:1 or better.
 */
MH_LOTTE_API ThemeColourTokens themeColourTokens(const ThemeAppearance& resolved) noexcept;

/**
 * @brief Logical metric tokens an appearance resolves to, in logical pixels.
 *
 * These are the metric half of an appearance: a painter that works in pixels - the focus ring, a
 * generated bevel - asks for tokens and scales them with @ref scaledMetricTokens. Layout metrics
 * stay in canvas units on `ThemeMetrics`; these exist for the pixel-space consumers.
 */
struct ThemeMetricTokens {
	/** @brief Minimum border/stroke width in logical pixels. */
	float borderWidth = 1.0f;
	/** @brief Focus-ring inset in logical pixels. */
	float focusInset = 3.0f;
	/** @brief Focus-ring dash length in logical pixels. */
	float focusDash = 3.0f;
	/** @brief Minimum control size in logical pixels. */
	float minimumControlSize = 24.0f;
};

/**
 * @brief The built-in metric tokens of an appearance.
 * @param resolved Resolved appearance.
 * @return The high-contrast tokens (heavier border, wider ring inset) when high contrast is set,
 *         the normal tokens otherwise.
 */
MH_LOTTE_API ThemeMetricTokens themeMetricTokens(const ThemeAppearance& resolved) noexcept;

/**
 * @brief Converts logical metric tokens to physical pixels.
 * @param tokens Logical tokens (see @ref themeMetricTokens).
 * @param scale Display scale in force.
 * @return The tokens rounded through @ref dpiLogicalToPixels, so a one-unit border never becomes
 *         zero pixels at a fractional display scale.
 */
MH_LOTTE_API ThemeMetricTokens scaledMetricTokens(const ThemeMetricTokens& tokens,
	const DpiScale& scale) noexcept;

/**
 * @brief Bakes an appearance into a definition: assumes its surface and repairs failing text.
 * @param definition Definition to update in place.
 * @param appearance Requested appearance; `System` is resolved as `Classic` here, because a bare
 *        definition carries no system knowledge - a host that has one calls
 *        @ref resolveThemeAppearance first.
 * @param problems Receives one line per text style whose ratio still falls short; may be null.
 *
 * Every text style in the definition - the semantic roles and each element's `text` block - is
 * measured against the token surface it is assumed to sit on (roles that belong to a control face
 * against @ref ThemeColourTokens::surface, page-level roles against
 * @ref ThemeColourTokens::background) and, when the authored colour does not meet its required
 * ratio (see `requiredTextContrast`), replaced by the nearest compliant colour. Under high contrast
 * every element's `ThemeMetrics::borderWidth` is raised to at least the high-contrast border token.
 * A colour that already reads correctly is left untouched, which is what keeps the theme's design
 * recognisable across modes. Under `Classic` the definition is left exactly as authored: that mode
 * asserts no surface, so there is nothing to measure the text against.
 *
 * @note This is the *data* form, for a tool that inspects or exports a resolved definition. A
 *       definition that carries CSS declaration blocks must have them resolved first
 *       (`resolveThemeCssInPlace`), and `DefinitionTheme` resolves them again when it is built -
 *       so a runtime host should wrap the theme in @ref AppearanceTheme instead, which sees the
 *       CSS-resolved styles and cannot be overwritten by construction order.
 */
MH_LOTTE_API void applyThemeAppearance(ThemeDefinition& definition, const ThemeAppearance& appearance,
	std::vector<std::string>* problems = nullptr);

/**
 * @brief A @ref Theme that applies an appearance on top of a CSS-resolved base theme.
 *
 * The runtime form of the appearance layer: every query is delegated to @p base and, when the
 * appearance asserts a surface (`Dark` or high contrast), the text and metric answers are resolved
 * against the scheme's surface. `Classic` delegates unchanged. Because it wraps a finished theme
 * it sees the styles CSS produced, which is what makes it independent of construction order.
 *
 * @note The base theme must outlive this wrapper; the wrapper holds a reference, not a copy.
 */
class MH_LOTTE_API AppearanceTheme final : public Theme {
public:
	/**
	 * @brief Wraps @p base for @p appearance.
	 * @param base Theme that answers the authored look; must outlive this object.
	 * @param appearance Requested appearance; `System` resolves as `Classic` (call
	 *        @ref resolveThemeAppearance first when a system preference is known).
	 */
	AppearanceTheme(const Theme& base, const ThemeAppearance& appearance);

	/// @name Theme
	///@{
	/** @brief The base theme's name. */
	std::string_view name() const override;
	/** @brief Delegates to the base theme; appearance does not change skins. */
	std::optional<ThemeSkin> skin(ThemeElement element, WidgetState state) const override;
	std::optional<ThemeSkin> skin(ThemeElement element, std::string_view styleClass,
		WidgetState state) const override;
	/** @brief The base role style, repaired against its assumed surface when it fails. */
	Text::TextAttributes textStyle(ThemeTextRole role, WidgetState state) const override;
	/** @brief The base caption style, repaired against the scheme surface when it fails. */
	std::optional<Text::TextAttributes> elementTextStyle(ThemeElement element,
		WidgetState state) const override;
	std::optional<Text::TextAttributes> elementTextStyle(ThemeElement element,
		std::string_view styleClass, WidgetState state) const override;
	/** @brief The base metrics, with the border raised to the high-contrast token if needed. */
	ThemeMetrics metrics(ThemeElement element) const override;
	ThemeMetrics metrics(ThemeElement element, std::string_view styleClass) const override;
	/** @brief Delegates sound cue lookup to the base theme. */
	std::string_view soundCue(ThemeSoundRole role) const override;
	///@}

	/** @brief The resolved appearance this wrapper applies. */
	const ThemeAppearance& appearance() const noexcept { return resolvedAppearance; }
	/** @brief The colour tokens the resolved appearance assumes. */
	const ThemeColourTokens& colourTokens() const noexcept { return colourTokens_; }

private:
	/** @brief The wrapped theme; a reference so the base's lifetime stays the caller's. */
	const Theme& base;
	/** @brief The appearance in force, with `System` already resolved. */
	ThemeAppearance resolvedAppearance;
	/** @brief The assumed surface tokens. */
	ThemeColourTokens colourTokens_;
	/** @brief The logical metric tokens. */
	ThemeMetricTokens metricTokens_;
};

} // namespace Gui
} // namespace Lotte

#endif // LTETHEMECOLORSCHEME_HPP

