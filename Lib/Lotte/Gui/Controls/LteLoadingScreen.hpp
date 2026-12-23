#ifndef LTELOADINGSCREEN_HPP
#define LTELOADINGSCREEN_HPP
/**
 * @file LteLoadingScreen.hpp
 * @brief A full-window loading cover: a card, a title, a status line, a bar and a percentage.
 *
 * The progress bar is a display primitive, not a loading policy. The screen deliberately owns
 * the *presentation* of a progress value and the few labels around it, while the caller owns
 * what the value means (asset reads, texture decode, mesh build, GPU upload). That keeps a
 * long first-load visible without putting a second progress model in the GUI layer.
 *
 * The screen is a widget so it can be added to the ordinary GUI tree, and it paints an opaque
 * surface so the menu underneath is not readable while a level is being prepared. Children are
 * ordinary labels and a @ref Lotte::Gui::ProgressBar; the scene's text painter/measurer reaches
 * them through @c iterateOverChildren(), and the theme reaches the bar through @c setTheme().
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/Gui/Controls/LteLabel.hpp>
#include <Lotte/Gui/Controls/LteProgressBar.hpp>
#include <Lotte/Gui/Core/LteTheme.hpp>
#include <Lotte/Gui/Core/LteWidget.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <string>

namespace Lotte {
namespace Gui {

/** @brief Fallback colours for a load cover. */
struct LoadingScreenStyle {
	/** @brief Opaque full-window backdrop. */
	glm::fvec4 backdrop { 0.035f, 0.043f, 0.060f, 1.0f };
	/** @brief Card fill. */
	glm::fvec4 panel { 0.075f, 0.087f, 0.115f, 1.0f };
	/** @brief Card border and bar frame. */
	glm::fvec4 border { 0.28f, 0.32f, 0.42f, 1.0f };
	/** @brief Space between the card edge and its content. */
	float padding = 24.0f;
	/** @brief Preferred card size in pixels, clamped to the window. */
	glm::fvec2 cardSize { 560.0f, 196.0f };
};

/** @brief A display-only loading cover. */
class MH_LOTTE_API LoadingScreen : public Widget {
public:
	/** @brief Creates a screen on `[0, 1]` with an empty status. */
	LoadingScreen();

	/// @name Progress and copy
	///@{
	/** @brief Sets the fraction in `[0, 1]`; the text is updated immediately. */
	void setProgress(float fraction);
	/** @brief The last fraction. */
	float progress() const noexcept { return progressValue; }
	/** @brief Replaces the title shown on the card. */
	void setTitle(std::string value);
	/** @brief The title. */
	const std::string& title() const noexcept { return titleLabel_.text(); }
	/** @brief Replaces the status line (for example `Decoding textures 12/29`). */
	void setStatus(std::string value);
	/** @brief The status line. */
	const std::string& status() const noexcept { return statusLabel_.text(); }
	/** @brief Replaces the small detail line under the bar. */
	void setDetail(std::string value);
	/** @brief The detail line. */
	const std::string& detail() const noexcept { return detailLabel_.text(); }
	/** @brief The percentage caption, e.g. `42%`. */
	const std::string& percentageText() const noexcept { return percentageLabel_.text(); }
	///@}

	/// @name Composition
	///@{
	/** @brief The bar, for a caller that wants to choose its orientation/style. */
	ProgressBar& bar() noexcept { return bar_; }
	/** @brief The bar. */
	const ProgressBar& bar() const noexcept { return bar_; }
	/** @brief The title label, for attributes or a custom painter. */
	Label& titleLabel() noexcept { return titleLabel_; }
	/** @brief The status label. */
	Label& statusLabel() noexcept { return statusLabel_; }
	/** @brief The detail label. */
	Label& detailLabel() noexcept { return detailLabel_; }
	/** @brief The percentage label. */
	Label& percentageLabel() noexcept { return percentageLabel_; }
	/** @brief Installs a painter on every text label. */
	void setTextPainter(const TextPainter& painter);
	/** @brief Installs a measurer on every text label. */
	void setTextMeasurer(const TextMeasurer& measurer);
	/** @brief Draws the bar through a theme's progress parts. */
	void setTheme(const Theme* theme) noexcept;
	/** @brief The fallback look. */
	const LoadingScreenStyle& loadingStyle() const noexcept { return style; }
	/** @brief Replaces the fallback look. */
	void setLoadingStyle(const LoadingScreenStyle& value) noexcept;
	///@}

	/// @name Widget
	///@{
	/** @brief Consumes clicks: the loading cover is modal while it is visible. */
	bool onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
		std::uint8_t clicks) override;
	/** @brief Paints the backdrop, the card and the bar; labels are in the GUI render list. */
	void render(GuiRenderer& renderer) override;
	/** @brief Places the card content inside the current rectangle. */
	void layout() override;
	/** @brief Invokes @p iterator for the labels and the bar. */
	void iterateOverChildren(const ChildIterator& iterator) override;
	/** @brief Invokes @p iterator for the labels and the bar. */
	void iterateOverChildren(const ConstChildIterator& iterator) const override;
	///@}

protected:
	/** @brief No animation; the caller drives the progress value. */
	void timedUpdate(float deltaSeconds) override;

private:
	/** @brief Recomputes the percentage caption. */
	void refreshPercentage();

	ProgressBar bar_;
	Label titleLabel_;
	Label statusLabel_;
	Label detailLabel_;
	Label percentageLabel_;
	LoadingScreenStyle style;
	float progressValue = 0.0f;
	const Theme* themedTheme = nullptr;
};

} // namespace Gui
} // namespace Lotte

#endif // LTELOADINGSCREEN_HPP
