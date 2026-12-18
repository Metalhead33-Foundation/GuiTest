#ifndef LTEERRORPROVIDER_HPP
#define LTEERRORPROVIDER_HPP
/**
 * @file LteErrorProvider.hpp
 * @brief Per-widget validation errors and the decoration that points at them.
 *
 * A validation message needs three places to land: the widget's own state (so the tooltip and the
 * accessibility tree can read it), a visible mark next to the control, and a notification the host
 * can hook to enable a Save button or count problems. Splitting those three across every control
 * would duplicate the same bookkeeping; `ErrorProvider` is that bookkeeping in one object, and the
 * controls stay unaware of it.
 *
 * @section lte_error_provider_where Where the state lives
 *
 * The message is written to @ref Lotte::Gui::Widget::setErrorText, not kept in a second map here:
 * `Widget::errorText()` is the single copy, `hasError()` drives the tooltip override and the
 * `Invalid` accessibility state, and the provider only remembers *which* widgets it is responsible
 * for. That is why `errorText(field)` reads the widget and why a widget that refuses an edit on
 * its own (a grid cell) has its message reported the same way.
 *
 * @section lte_error_provider_paint Painting is a host-invoked pass
 *
 * @ref Lotte::Gui::ErrorProvider::render draws the badge beside each invalid widget and the
 * underline along its bottom edge. Like @ref Lotte::Gui::FocusRouter::renderFocusRing, the scene
 * calls it after widget painting rather than each control growing an invalid-border branch: one
 * style struct, one geometry, and any widget type can be marked. The fallback style is a red badge
 * with a white exclamation mark; @ref Lotte::Gui::ErrorProvider::applyColourTokens adopts the
 * appearance's error colour so the mark follows the theme and high contrast.
 *
 * @section lte_error_provider_lifetime Lifetime
 *
 * The provider holds non-owning widget pointers, exactly like a focus router's roots. Clear or
 * replace an entry before destroying the widget it names.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Lotte/Gui/Core/LteThemeColorScheme.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <Elvavena/Util/Core/ElvSignal.hpp>
#include <glm/glm.hpp>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief Which side of an invalid widget the badge sits on. */
enum class ErrorIndicatorSide : std::uint8_t {
	Left,  /**< The badge sits before the widget's left edge. */
	Right, /**< The badge sits after the widget's right edge; the default. */
	Count  /**< Number of sides; not a valid side. */
};

/// @brief Stable name of a side (`"left"`, `"right"`), or an empty string when invalid.
MH_LOTTE_API const char* errorIndicatorSideName(ErrorIndicatorSide side) noexcept;
/// @brief Parses a side name; false and @ref ErrorIndicatorSide::Right when unknown.
MH_LOTTE_API bool parseErrorIndicatorSide(std::string_view name, ErrorIndicatorSide& side) noexcept;

/** @brief The look and geometry of the error decoration. */
struct ErrorProviderStyle {
	/** @brief Badge, underline and fallback error-text colour. */
	glm::fvec4 indicator { 0.86f, 0.22f, 0.22f, 1.0f };
	/** @brief Colour of the exclamation mark inside the badge. */
	glm::fvec4 mark { 1.0f, 1.0f, 1.0f, 1.0f };
	/** @brief Side length of the square badge in pixels; zero hides the badge. */
	float badgeSize = 14.0f;
	/** @brief Gap between the widget's edge and the badge in pixels. */
	float padding = 3.0f;
	/** @brief Which side of the widget the badge sits on. */
	ErrorIndicatorSide side = ErrorIndicatorSide::Right;
	/** @brief True draws the underline along the widget's bottom edge. */
	bool underline = true;
	/** @brief Height of the underline in pixels; zero hides it. */
	float underlineWidth = 2.0f;
};

/** @brief One tracked field and the message it currently carries. */
struct ErrorEntry {
	/** @brief The invalid widget; borrowed, not owned. */
	const Widget* widget = nullptr;
	/** @brief The message the widget carries. */
	std::string message;
};

/**
 * @brief Holds the set of widgets with validation errors and draws their marks.
 *
 * The provider is not a widget: it takes part in no layout, no hit testing and no focus chain. A
 * scene calls @ref render after painting, the same way it calls the focus router's ring pass, and
 * that is the whole of its visual footprint.
 */
class MH_LOTTE_API ErrorProvider {
public:
	/** @brief Creates an empty provider with the fallback style. */
	ErrorProvider() = default;
	ErrorProvider(const ErrorProvider&) = delete;
	ErrorProvider& operator=(const ErrorProvider&) = delete;

	///@name Errors
	///@{
	/**
	 * @brief Sets @p field's error message, or clears it when @p message is empty.
	 *
	 * The message is written to the widget's own @ref Widget::setErrorText; the provider records
	 * the widget so @ref render and @ref errors see it. A call that does not change the message
	 * emits nothing.
	 */
	void setError(Widget& field, std::string message);
	/** @brief Clears @p field's error, if the provider or the widget carries one. */
	void clearError(Widget& field);
	/** @brief Clears every tracked widget's error, in tracking order. */
	void clear();
	/**
	 * @brief The error message @p field carries, whether or not this provider set it.
	 * @return The widget's own error text; empty when the widget is valid.
	 */
	const std::string& errorText(const Widget& field) const noexcept { return field.errorText(); }
	/** @brief True when this provider is tracking @p field with an error. */
	bool tracks(const Widget& field) const noexcept;
	/** @brief True when at least one tracked widget holds an error. */
	bool hasErrors() const noexcept { return !tracked.empty(); }
	/** @brief Number of tracked widgets. */
	std::size_t errorCount() const noexcept { return tracked.size(); }
	/** @brief Tracked widgets with their messages, in first-error order. */
	std::vector<ErrorEntry> errors() const;
	///@}

	///@name Appearance
	///@{
	/** @brief The style the decoration is drawn with. */
	const ErrorProviderStyle& providerStyle() const noexcept { return style; }
	/** @brief Replaces the style. */
	void setStyle(const ErrorProviderStyle& value) noexcept { style = value; }
	/**
	 * @brief Adopts an appearance's error colour as the indicator colour.
	 *
	 * The rest of the style stays; this is the one-line hook a scene needs after resolving an
	 * appearance so the badge and underline follow light, dark and high contrast.
	 */
	void applyColourTokens(const ThemeColourTokens& tokens) noexcept;

	/**
	 * @brief Draws the badge and underline for every visible tracked widget.
	 * @param renderer Renderer the scene paints widgets with.
	 *
	 * Widgets with @ref Widget::visible() false draw nothing. A badge is a `badgeSize` square on
	 * the configured side, vertically centred on the widget's normalised rectangle, and the
	 * underline is `underlineWidth` tall along that rectangle's bottom inside edge.
	 */
	void render(GuiRenderer& renderer) const;
	/** @brief Blink period in seconds; `0` keeps the badge always visible. */
	void setBlinkInterval(double seconds) noexcept;
	/// @brief Blink period in seconds.
	[[nodiscard]] double blinkInterval() const noexcept { return blinkSeconds; }
	/// @brief Advances the blink clock (host frame tick).
	void advance(double seconds) noexcept;
	/// @brief Resets the blink clock to zero.
	void resetBlink() noexcept { blinkElapsed = 0.0; }
	/// @brief True while the badge icon is in its visible blink phase.
	[[nodiscard]] bool iconVisible() const noexcept;
	/**
	 * @brief The badge's top-left corner for an invalid @p field, in scene pixels.
	 *
	 * Exposed so a host that wants a second mark computes the same rectangle the built-in pass
	 * uses.
	 */
	glm::fvec2 badgeTopLeft(const Widget& field) const noexcept;
	///@}

	/**
	 * @brief Emitted when a tracked widget gained or lost its error.
	 *
	 * The message follows the widget: `field.errorText()` after the call is the new reason.
	 */
	Elv::Util::Signal<Widget*, bool> errorChanged;

private:
	/** @brief Tracked widgets, in first-error order. */
	std::vector<Widget*> tracked;
	/** @brief Look of the decoration. */
	ErrorProviderStyle style;
	/** @brief Blink period in seconds; `<= 0` disables blinking. */
	double blinkSeconds = 0.0;
	/** @brief Time accumulated by @ref advance. */
	double blinkElapsed = 0.0;
};

} // namespace Gui
} // namespace Lotte

#endif // LTEERRORPROVIDER_HPP
