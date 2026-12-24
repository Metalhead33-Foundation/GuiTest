#include <Lotte/Gui/Controls/LteLoadingScreen.hpp>
#include <algorithm>
#include <cmath>
#include <utility>

namespace Lotte {
namespace Gui {

LoadingScreen::LoadingScreen()
{
	setFlag<WidgetStateFlag::Enabled>(true);
	setZIndex(10000);
	bar_.setRange(0.0f, 1.0f);
	bar_.setValue(0.0f);
	bar_.setTheme(nullptr);

	Text::TextAttributes titleAttributes;
	titleAttributes.colour = glm::fvec4(0.92f, 0.94f, 1.0f, 1.0f);
	titleAttributes.size = 30.0f;
	titleLabel_.setText("Loading");
	titleLabel_.setAttributes(titleAttributes);
	titleLabel_.setAlign(LabelAlign::Left);

	Text::TextAttributes statusAttributes;
	statusAttributes.colour = glm::fvec4(0.72f, 0.76f, 0.85f, 1.0f);
	statusAttributes.size = 16.0f;
	statusLabel_.setText("Preparing assets...");
	statusLabel_.setAttributes(statusAttributes);
	statusLabel_.setAlign(LabelAlign::Left);

	Text::TextAttributes detailAttributes;
	detailAttributes.colour = glm::fvec4(0.55f, 0.60f, 0.70f, 1.0f);
	detailAttributes.size = 13.0f;
	detailLabel_.setAttributes(detailAttributes);
	detailLabel_.setAlign(LabelAlign::Left);

	Text::TextAttributes percentageAttributes;
	percentageAttributes.colour = glm::fvec4(0.92f, 0.94f, 1.0f, 1.0f);
	percentageAttributes.size = 18.0f;
	percentageLabel_.setAttributes(percentageAttributes);
	percentageLabel_.setAlign(LabelAlign::Right);
	refreshPercentage();
}

void LoadingScreen::setProgress(float fraction)
{
	progressValue = std::clamp(fraction, 0.0f, 1.0f);
	bar_.setValue(progressValue);
	refreshPercentage();
}

void LoadingScreen::setTitle(std::string value)
{
	titleLabel_.setText(std::move(value));
}

void LoadingScreen::setStatus(std::string value)
{
	statusLabel_.setText(std::move(value));
}

void LoadingScreen::setDetail(std::string value)
{
	detailLabel_.setText(std::move(value));
}

void LoadingScreen::setTextPainter(const TextPainter& painter)
{
	titleLabel_.setPainter(painter);
	statusLabel_.setPainter(painter);
	detailLabel_.setPainter(painter);
	percentageLabel_.setPainter(painter);
}

void LoadingScreen::setTextMeasurer(const TextMeasurer& measurer)
{
	titleLabel_.setTextMeasurer(measurer);
	statusLabel_.setTextMeasurer(measurer);
	detailLabel_.setTextMeasurer(measurer);
	percentageLabel_.setTextMeasurer(measurer);
}

void LoadingScreen::setTheme(const Theme* theme) noexcept
{
	themedTheme = theme;
	bar_.setTheme(theme);
}

void LoadingScreen::setLoadingStyle(const LoadingScreenStyle& value) noexcept
{
	style = value;
}

void LoadingScreen::refreshPercentage()
{
	percentageLabel_.setText(std::to_string(static_cast<int>(std::lround(progressValue * 100.0f)))
		+ "%");
}


bool LoadingScreen::onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
	std::uint8_t clicks)
{
	(void)offset;
	(void)button;
	(void)state;
	(void)clicks;
	return true;
}

void LoadingScreen::layout()
{
	const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
	const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());
	const glm::fvec2 area = glm::max(maximum - minimum, glm::fvec2(0.0f));
	if (area.x <= 0.0f || area.y <= 0.0f) {
		return;
	}

	const float padding = std::max(style.padding, 8.0f);
	const glm::fvec2 wanted = glm::max(style.cardSize, glm::fvec2(260.0f, 150.0f));
	const glm::fvec2 cardSize = glm::min(wanted, glm::max(area - glm::fvec2(32.0f), glm::fvec2(1.0f)));
	const glm::fvec2 cardTopLeft = minimum + (area - cardSize) * 0.5f;
	const glm::fvec2 cardBottomRight = cardTopLeft + cardSize;
	const float innerLeft = cardTopLeft.x + padding;
	const float innerRight = cardBottomRight.x - padding;
	const float titleTop = cardTopLeft.y + padding;
	const float titleHeight = 38.0f;
	const float statusTop = titleTop + titleHeight + 10.0f;
	const float statusHeight = 24.0f;
	const float barHeight = 28.0f;
	const float barTop = cardBottomRight.y - padding - barHeight - 22.0f;
	const float percentWidth = std::min(84.0f, std::max(cardSize.x * 0.2f, 48.0f));
	const float barRight = innerRight - percentWidth - 12.0f;

	titleLabel_.setPosition(glm::fvec2(innerLeft, titleTop),
		glm::fvec2(innerRight, titleTop + titleHeight));
	statusLabel_.setPosition(glm::fvec2(innerLeft, statusTop),
		glm::fvec2(innerRight, statusTop + statusHeight));
	detailLabel_.setPosition(glm::fvec2(innerLeft, barTop + barHeight + 4.0f),
		glm::fvec2(innerRight, cardBottomRight.y - padding));
	bar_.setPosition(glm::fvec2(innerLeft, barTop),
		glm::fvec2(std::max(barRight, innerLeft + 1.0f), barTop + barHeight));
	percentageLabel_.setPosition(glm::fvec2(barRight + 12.0f, barTop - 2.0f),
		glm::fvec2(innerRight, barTop + barHeight + 2.0f));
}

void LoadingScreen::render(GuiRenderer& renderer)
{
	if (hidden()) {
		return;
	}
	layout();
	const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
	const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());
	const glm::fvec2 area = maximum - minimum;
	if (area.x <= 0.0f || area.y <= 0.0f) {
		return;
	}

	const auto flat = [&renderer](const glm::fvec2& quadTopLeft,
		const glm::fvec2& quadBottomRight, const glm::fvec4& colour) {
		ColouredQuad quad;
		quad.topLeft = quadTopLeft;
		quad.bottomRight = quadBottomRight;
		quad.colour = colour;
		renderer.render(quad);
	};

	flat(minimum, maximum, style.backdrop);

	const glm::fvec2 wanted = glm::max(style.cardSize, glm::fvec2(260.0f, 150.0f));
	const glm::fvec2 cardSize = glm::min(wanted, glm::max(area - glm::fvec2(32.0f), glm::fvec2(1.0f)));
	const glm::fvec2 cardTopLeft = minimum + (area - cardSize) * 0.5f;
	const glm::fvec2 cardBottomRight = cardTopLeft + cardSize;
	flat(cardTopLeft, cardBottomRight, style.panel);
	const float line = 1.0f;
	flat(cardTopLeft, glm::fvec2(cardBottomRight.x, cardTopLeft.y + line), style.border);
	flat(glm::fvec2(cardTopLeft.x, cardBottomRight.y - line), cardBottomRight, style.border);
	flat(cardTopLeft, glm::fvec2(cardTopLeft.x + line, cardBottomRight.y), style.border);
	flat(glm::fvec2(cardBottomRight.x - line, cardTopLeft.y), cardBottomRight, style.border);
}

void LoadingScreen::iterateOverChildren(const ChildIterator& iterator)
{
	iterator(titleLabel_);
	iterator(statusLabel_);
	iterator(bar_);
	iterator(percentageLabel_);
	iterator(detailLabel_);
}

void LoadingScreen::iterateOverChildren(const ConstChildIterator& iterator) const
{
	iterator(titleLabel_);
	iterator(statusLabel_);
	iterator(bar_);
	iterator(percentageLabel_);
	iterator(detailLabel_);
}

void LoadingScreen::timedUpdate(float deltaSeconds)
{
	(void)deltaSeconds;
}

} // namespace Gui
} // namespace Lotte
