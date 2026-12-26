#ifndef LTETOOLTIP_HPP
#define LTETOOLTIP_HPP
/**
 * @file LteToolTip.hpp
 * @brief A timed hint that follows the widget under the pointer.
 *
 * A tooltip is not a menu: it has no rows, takes no input, and disappears on its own. Reusing the
 * pop-up host would have meant teaching it a click-through mode and a clock; a scene-owned widget
 * with the highest z-index gets both without touching the stack, and the answer to "does this
 * overlap a menu" is simply "the tooltip is painted after it".
 *
 * @section lte_tooltip_model The model
 *
 * `Widget::toolTip()` carries the text; this class carries the clock and the geometry. The scene
 * tells it which widget is under the pointer (`hover`) on every motion, ticks it (`tick`) on every
 * frame, and it decides:
 *
 * - wait `initialDelay` while the pointer rests on a widget with a hint;
 * - show the text above the widget (below when there is no room above), clamped to the window;
 * - hide after `autoPopDelay`, and do not reshow for that same widget until the pointer leaves it -
 *   a hint that reappears while the user is reading something else is noise;
 * - when the pointer moves to another hinted widget within `reshowDelay`, wait only `reshowDelay`.
 *
 * @section lte_tooltip_click Click-through
 *
 * The tooltip is a root widget with a z-index above the pop-up host (`2000`), but it is not modal:
 * `onClick()` hides it and returns **false**, and the scene calls every root widget under the
 * pointer, so the press still reaches the control underneath. The scene also hides it on any press,
 * key or wheel event, because a hint that survives input is a hint in the way.
 *
 * @section lte_tooltip_theme Theme
 *
 * The body is `ThemeElement::ToolTip` and the caption `ThemeTextRole::ToolTip`, the two elements
 * the reference toolkit's own tooltip uses. The fallback is `ToolTipStyle`.
 *
 * @section lte_tooltip_deferred Deferred
 *
 * - Per-widget delays beyond the uniform initial/reshow/auto-pop trio, and a fully themed balloon
 *   skin beyond the flat tail. The title line, icon column, balloon tail and `ShowAlways` are here;
 *   "always" means "ignore the auto-pop timer", because a scene is not a window manager with an
 *   inactive state to bypass.
 *
 * @section lte_tooltip_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the hint text | `Widget::toolTip()` | a tooltip registry |
 * | text measurement and painting | `TextMeasurer` / `TextPainter` | a second text path |
 * | the frame and caption style | `ThemeElement::ToolTip`, `ThemeTextRole::ToolTip` | a tooltip-only theme enum |
 * | the clock | `tick()` from the scene's update | a timer thread |
 * | the top layer | `Widget` z-index above `PopupHost` | a second window |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/GFX/LteClipSpaceConventions.hpp>
#include <Lotte/Gui/Core/LteGuiRenderer.hpp>
#include <Lotte/Gui/Controls/LteLabel.hpp>
#include <Lotte/Gui/Core/LteTheme.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <Lotte/Text/LteMml.hpp>
#include <glm/glm.hpp>
#include <optional>
#include <string>
#include <vector>

namespace Lotte {
namespace Gui {

/** @brief One key-value stat row inside a rich @ref Lotte::Gui::ToolTipCard. */
struct ToolTipStatRow {
	/** @brief Left-aligned stat label (e.g. `"Damage"`). */
	std::string label;
	/** @brief Right-aligned stat value (e.g. `"14-22"`). */
	std::string value;
	/** @brief Colour applied to @ref value. */
	glm::fvec4 valueColour { 0.92f, 0.92f, 0.88f, 1.0f };
};

/** @brief Rich multi-section tooltip card supporting MML body text, stats, icon, and comparison. */
struct ToolTipCard {
	/** @brief Card title line. */
	std::string title;
	/** @brief Rarity or semantic title colour. */
	glm::fvec4 titleColour { 1.0f, 0.96f, 0.80f, 1.0f };
	/** @brief Optional subtitle/category line below the title. */
	std::string subtitle;
	/** @brief Subtitle text colour. */
	glm::fvec4 subtitleColour { 0.72f, 0.74f, 0.80f, 1.0f };
	/** @brief Optional header icon binding. */
	GuiTextureBinding headerIcon {};
	/** @brief Normalized UV rectangle within @ref headerIcon. */
	TextureCoordDuo headerIconUv {};
	/** @brief Square header icon size in pixels. */
	float headerIconSize = 28.0f;
	/** @brief Optional rich body markup parsed with @ref Lotte::Text::MmlParser. */
	std::string bodyMml;
	/** @brief Optional key-value stat rows. */
	std::vector<ToolTipStatRow> stats;
	/** @brief Optional footer line (e.g. value/weight or action hint). */
	std::string footer;
	/** @brief Footer text colour. */
	glm::fvec4 footerColour { 0.65f, 0.68f, 0.72f, 1.0f };
};

/** @brief The look and the clock a tooltip falls back to. */
struct ToolTipStyle {
	/** @brief Body fill. */
	glm::fvec4 background { 0.12f, 0.13f, 0.17f, 0.96f };
	/** @brief Frame colour and width when the theme has no `tool_tip` skin. */
	glm::fvec4 frame { 0.62f, 0.58f, 0.42f, 1.0f };
	float frameWidth = 1.0f;
	/** @brief Caption colour. */
	glm::fvec4 text { 0.92f, 0.92f, 0.88f, 1.0f };
	/** @brief Title-line colour; the title is also drawn bold. */
	glm::fvec4 titleText { 1.00f, 0.96f, 0.80f, 1.0f };
	/** @brief Air between the title line and the caption, in pixels. */
	float titleGap = 2.0f;
	/** @brief True draws a triangular tail towards the hinted widget. */
	bool balloon = false;
	/** @brief Height of the balloon tail, in pixels. */
	float tailHeight = 6.0f;
	/** @brief Base width of the balloon tail, in pixels. */
	float tailWidth = 14.0f;
	/** @brief Square size of the icon column, in pixels. */
	float iconSize = 16.0f;
	/** @brief Gap between the icon and the text, in pixels. */
	float iconGap = 6.0f;
	/** @brief Icon column background for @ref Lotte::Gui::ToolTipIcon::Info. */
	glm::fvec4 infoColour { 0.20f, 0.48f, 0.86f, 1.0f };
	/** @brief Icon column background for @ref Lotte::Gui::ToolTipIcon::Warning. */
	glm::fvec4 warningColour { 0.86f, 0.62f, 0.12f, 1.0f };
	/** @brief Icon column background for @ref Lotte::Gui::ToolTipIcon::Error. */
	glm::fvec4 errorColour { 0.80f, 0.20f, 0.20f, 1.0f };
	/** @brief Colour of the "i"/"!" glyph drawn on the icon square. */
	glm::fvec4 iconText { 1.0f, 1.0f, 1.0f, 1.0f };
	/** @brief Air between the frame and the caption, in pixels. */
	glm::fvec2 padding { 8.0f, 4.0f };
	/** @brief Gap between the hinted widget and the tooltip, in pixels. */
	float offset = 8.0f;
	/** @brief Smallest body width, in pixels. */
	float minimumWidth = 48.0f;
	/** @brief Smallest body height, in pixels. */
	float minimumHeight = 22.0f;
	/**
	 * @brief Widest body in pixels; the text is wrapped to fit.
	 *
	 * Zero disables wrapping (one line, however wide). The wrap happens at spaces first and then
	 * inside a word that is wider than the body, so a long path or identifier cannot overflow.
	 */
	float maximumWidth = 360.0f;
	/** @brief Seconds the pointer must rest before the hint appears. */
	float initialDelay = 0.5f;
	/** @brief Seconds the hint stays before it hides itself. */
	float autoPopDelay = 5.0f;
	/** @brief Seconds to wait before a hint reappears after leaving and re-entering. */
	float reshowDelay = 0.1f;

	/** @brief Returns a copy with pixel dimensions scaled by @p factor. */
	[[nodiscard]] ToolTipStyle scaled(float factor) const noexcept
	{
		const float k = factor > 0.0f ? factor : 1.0f;
		ToolTipStyle out = *this;
		out.frameWidth *= k;
		out.titleGap *= k;
		out.tailHeight *= k;
		out.tailWidth *= k;
		out.iconSize *= k;
		out.iconGap *= k;
		out.padding *= k;
		out.offset *= k;
		out.minimumWidth *= k;
		out.minimumHeight *= k;
		out.maximumWidth *= k;
		return out;
	}
};

/**
 * @brief The scene's one tooltip: text, clock and placement.
 *
 * A scene owns one and adds it as a root child with a z-index above the pop-up host. It is never a
 * Tab stop and never consumes input; the only public methods a host needs are @ref hover, @ref tick
 * and @ref hide.
 */
class MH_LOTTE_API ToolTip : public Widget
{
public:
	/** @brief Creates a hidden tooltip with no target. */
	ToolTip();

	/// @name The hint
	///@{
	/** @brief The text currently shown, or an empty string. */
	const std::string& text() const noexcept { return shownText; }
	/** @brief The title line currently shown, or an empty string. */
	const std::string& title() const noexcept { return shownTitle; }
	/** @brief True when the shown hint ignores the auto-pop timer. */
	bool isShowAlways() const noexcept { return shownAlways; }
	/** @brief The icon shown beside the title, or `NoIcon`. */
	ToolTipIcon icon() const noexcept { return shownIcon; }
	/** @brief True when the shown hint has a balloon tail. */
	bool isBalloon() const noexcept { return shownBalloon; }
	/** @brief True while the body is on screen. */
	bool isShown() const noexcept { return visible(); }
	/** @brief The hinted widget, or null. */
	Widget* target() const noexcept { return hoverTarget; }
	///@}

	/// @name The clock
	///@{
	/** @brief Tells the tooltip which widget the pointer is on; null means "nowhere". */
	void hover(Widget* widget);
	/** @brief Advances the timer by @p deltaSeconds and shows or hides as needed. */
	void tick(float deltaSeconds);
	/** @brief Hides immediately and forgets the pending delay. */
	void hide();
	/**
	 * @brief Immediately displays a rich MML tooltip card (and optional side-by-side comparison).
	 * @param primary Main item/entity card anchored against `[anchorTopLeft, anchorBottomRight]`.
	 * @param anchorTopLeft Top-left pixel corner of the anchor widget/slot.
	 * @param anchorBottomRight Bottom-right pixel corner of the anchor widget/slot.
	 * @param comparison Optional secondary card (e.g. equipped item) placed beside @p primary.
	 */
	void showCard(const ToolTipCard& primary,
		      const glm::fvec2& anchorTopLeft,
		      const glm::fvec2& anchorBottomRight,
		      const std::optional<ToolTipCard>& comparison = std::nullopt);
	/** @brief Clears any active rich card and hides the tooltip. */
	void clearCard();
	/** @brief True while a rich @ref ToolTipCard is displayed. */
	bool hasRichCard() const noexcept { return richCardActive_; }
	/** @brief Installs an optional inline action-prompt resolver for rich card `bodyMml`. */
	void setActionResolver(Text::MmlParser::ActionResolver resolver)
	{
		actionResolver_ = std::move(resolver);
	}
	/** @brief Pixel bounds of the primary rich card when active. */
	Gfx::PixelRect primaryCardRect() const noexcept { return primaryCardRect_; }
	/** @brief Pixel bounds of the comparison rich card when active. */
	Gfx::PixelRect comparisonCardRect() const noexcept { return comparisonCardRect_; }
	///@}

	/// @name Geometry and bounds
	///@{
	/** @brief The area the tooltip may be placed in - the window, in practice. */
	void setBounds(const glm::fvec2& topLeft, const glm::fvec2& bottomRight);
	/** @brief The area the tooltip may be placed in, as `[topLeft, bottomRight]`. */
	const glm::fvec2* bounds() const noexcept { return boundPair; }
	///@}

	/// @name Appearance
	///@{
	/** @brief The fallback look and clock. */
	const ToolTipStyle& toolTipStyle() const noexcept { return style; }
	/** @brief Replaces the fallback look and clock. */
	void setToolTipStyle(const ToolTipStyle& value) noexcept { style = value; }
	/** @brief Installs the caption painter. */
	void setTextPainter(TextPainter value) noexcept { textPainter = std::move(value); }
	/** @brief The caption painter. */
	const TextPainter& painter() const noexcept { return textPainter; }
	/** @brief Installs the measurer that sizes the body. */
	void setTextMeasurer(TextMeasurer value) noexcept { measurer = std::move(value); }
	/** @brief The measurer in force. */
	const TextMeasurer& textMeasurer() const noexcept { return measurer; }
	/** @brief Draws through a theme's `tool_tip` element and `tool_tip` text role. */
	void setTheme(const Theme* theme) noexcept { themedTheme = theme; }
	/** @brief The theme in force, or null. */
	const Theme* themedBy() const noexcept { return themedTheme; }
	///@}

	/// @name Accessibility
	///@{
	/** @brief ToolTip role. */
	AccessibleRole accessibleRole() const noexcept override;
	/** @brief Title (or text) as name, text as value. */
	AccessibleInfo accessibleInfo() const override;
	///@}

	/// @name Widget
	///@{
	/** @brief Hides and returns false, so the press still reaches the control underneath. */
	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
				 std::uint8_t clicks) override;
	/** @brief A tooltip never takes focus. */
	bool selectable() const noexcept override { return false; }
	/** @brief A tooltip never wants a focus ring. */
	bool wantsFocusRing() const noexcept override { return false; }
	/** @brief Draws the body and the caption while shown. */
	void render(GuiRenderer& renderer) override;
	/** @brief Leaves: the tooltip has no children. */
	void iterateOverChildren(const ChildIterator& iterator) override;
	/** @brief Leaves: the tooltip has no children. */
	void iterateOverChildren(const ConstChildIterator& iterator) const override;
	/** @brief An idle tooltip takes no part in rendering. */
	bool visible() const noexcept override { return phase == Phase::Shown && !hidden(); }
	///@}


protected:
	/** @brief The scene ticks @ref tick; this hook stays empty so a generic update cannot double it. */
	void timedUpdate(float deltaSeconds) override { (void)deltaSeconds; }

private:
	/** @brief The three states the clock moves between. */
	enum class Phase {
		Idle,    /**< No hint pending. */
		Waiting, /**< The pointer is resting; the initial delay is running. */
		Shown    /**< The body is on screen. */
	};

	/** @brief Shows the hint for @ref hoverTarget. */
	void show();
	/** @brief Hides the body and records the target for the reshow delay. */
	void hideInternal();

	/** @brief Hint text copied when the body is shown. */
	std::string shownText;
	/** @brief Title line copied when the body is shown. */
	std::string shownTitle;
	/** @brief Height of the title line, for the caption below it. */
	float shownTitleHeight = 0.0f;
	/** @brief Gap between the title and the caption at show time. */
	float shownTitleGap = 0.0f;
	/** @brief Whether the shown hint ignores the auto-pop timer. */
	bool shownAlways = false;
	/** @brief The mark shown beside the title. */
	ToolTipIcon shownIcon = ToolTipIcon::NoIcon;
	/** @brief Whether the shown hint draws a tail. */
	bool shownBalloon = false;
	/** @brief True when the body sits above the widget and the tail points down. */
	bool shownBodyAbove = true;
	/** @brief Base centre of the tail, in window pixels. */
	float shownTailX = 0.0f;
	/** @brief Height of the body without the tail. */
	float shownBodyHeight = 0.0f;
	/** @brief Auto-pop delay resolved for the shown hint. */
	float shownAutoPopDelay = 0.0f;
	/** @brief The widget the pointer is on, or null. */
	Widget* hoverTarget = nullptr;
	/** @brief The last widget that had a hint, for the reshow delay. */
	Widget* lastTarget = nullptr;
	/** @brief The widget whose auto-popped hint stays suppressed until the pointer leaves it. */
	Widget* suppressedTarget = nullptr;
	/** @brief The clock's state. */
	Phase phase = Phase::Idle;
	/** @brief Seconds spent waiting for the current hint. */
	float waitElapsed = 0.0f;
	/** @brief The delay the current wait uses (initial or reshow). */
	float waitLimit = 0.0f;
	/** @brief Seconds the body has been on screen. */
	float shownElapsed = 0.0f;
	/** @brief Seconds since the last hide, for the reshow delay. */
	float cooling = 0.0f;
	/** @brief The placement area, as `[topLeft, bottomRight]`. */
	glm::fvec2 boundPair[2] = { glm::fvec2(0.0f), glm::fvec2(0.0f) };
	/** @brief Fallback look and clock. */
	ToolTipStyle style;
	/** @brief The caption painter. */
	TextPainter textPainter;
	/** @brief The body measurer. */
	TextMeasurer measurer;
	/** @brief Theme in force, or null. */
	const Theme* themedTheme = nullptr;
	/** @brief Optional action resolver used when parsing rich card MML. */
	Text::MmlParser::ActionResolver actionResolver_;
	/** @brief True when displaying a rich card via @ref showCard(). */
	bool richCardActive_ = false;
	/** @brief Primary rich card payload. */
	ToolTipCard primaryCard_;
	/** @brief Optional side-by-side comparison card payload. */
	std::optional<ToolTipCard> comparisonCard_;
	/** @brief Computed pixel bounds for the primary rich card. */
	Gfx::PixelRect primaryCardRect_ {};
	/** @brief Computed pixel bounds for the comparison rich card. */
	Gfx::PixelRect comparisonCardRect_ {};
};

} // namespace Gui
} // namespace Lotte

#endif // LTETOOLTIP_HPP

