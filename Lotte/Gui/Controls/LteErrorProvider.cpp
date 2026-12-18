#include <Lotte/Gui/Controls/LteErrorProvider.hpp>
#include <cmath>
#include <algorithm>
#include <array>
#include <utility>

namespace Lotte {
namespace Gui {

namespace {

/// @brief Names in the same order as the @ref ErrorIndicatorSide enumerators.
constexpr std::array<const char*, static_cast<std::size_t>(ErrorIndicatorSide::Count)> SideNames = {
	"left", "right"
};

/// @brief Normalised top-left and bottom-right corners of @p widget.
void normalisedRect(const Widget& widget, glm::fvec2& topLeft, glm::fvec2& bottomRight) noexcept
{
	topLeft = glm::min(widget.topLeft(), widget.bottomRight());
	bottomRight = glm::max(widget.topLeft(), widget.bottomRight());
}

} // namespace

const char* errorIndicatorSideName(ErrorIndicatorSide side) noexcept
{
	const auto index = static_cast<std::size_t>(side);
	return index < SideNames.size() ? SideNames[index] : "";
}

bool parseErrorIndicatorSide(std::string_view name, ErrorIndicatorSide& side) noexcept
{
	for (std::size_t index = 0; index < SideNames.size(); ++index) {
		if (name == SideNames[index]) {
			side = static_cast<ErrorIndicatorSide>(index);
			return true;
		}
	}
	side = ErrorIndicatorSide::Right;
	return false;
}

void ErrorProvider::setError(Widget& field, std::string message)
{
	if (message.empty()) {
		clearError(field);
		return;
	}
	const bool trackedNow = tracks(field);
	if (field.errorText() == message) {
		if (!trackedNow) {
			// The widget already carried this message (set by its own editing rules); adopt it
			// so the decoration and error list include it.
			tracked.push_back(&field);
			errorChanged(&field, true);
		}
		return;
	}
	field.setErrorText(std::move(message));
	if (!trackedNow) {
		tracked.push_back(&field);
	}
	errorChanged(&field, true);
}

void ErrorProvider::clearError(Widget& field)
{
	const auto found = std::find(tracked.begin(), tracked.end(), &field);
	const bool wasTracked = found != tracked.end();
	if (wasTracked) {
		tracked.erase(found);
	}
	const bool hadText = field.hasError();
	if (!wasTracked && !hadText) {
		return;
	}
	field.clearErrorText();
	errorChanged(&field, false);
}

void ErrorProvider::clear()
{
	// Snapshot the widgets first: a listener on errorChanged may add or remove entries while the
	// loop runs, and it must not invalidate the iteration it is being notified from.
	const std::vector<Widget*> fields = tracked;
	tracked.clear();
	for (Widget* field : fields) {
		if (field == nullptr) {
			continue;
		}
		field->clearErrorText();
		errorChanged(field, false);
	}
}

bool ErrorProvider::tracks(const Widget& field) const noexcept
{
	return std::find(tracked.begin(), tracked.end(), &field) != tracked.end();
}

std::vector<ErrorEntry> ErrorProvider::errors() const
{
	std::vector<ErrorEntry> out;
	out.reserve(tracked.size());
	for (const Widget* field : tracked) {
		if (field != nullptr) {
			out.push_back(ErrorEntry { field, field->errorText() });
		}
	}
	return out;
}

void ErrorProvider::applyColourTokens(const ThemeColourTokens& tokens) noexcept
{
	style.indicator = tokens.error;
}

glm::fvec2 ErrorProvider::badgeTopLeft(const Widget& field) const noexcept
{
	glm::fvec2 topLeft {};
	glm::fvec2 bottomRight {};
	normalisedRect(field, topLeft, bottomRight);
	const float size = std::max(style.badgeSize, 0.0f);
	const float centreY = (topLeft.y + bottomRight.y) * 0.5f;
	const float x = style.side == ErrorIndicatorSide::Left
		? topLeft.x - style.padding - size
		: bottomRight.x + style.padding;
	return glm::fvec2(x, centreY - size * 0.5f);
}

void ErrorProvider::render(GuiRenderer& renderer) const
{
	for (const Widget* field : tracked) {
		if (field == nullptr || !field->visible()) {
			continue;
		}
		glm::fvec2 topLeft {};
		glm::fvec2 bottomRight {};
		normalisedRect(*field, topLeft, bottomRight);
		if (style.underline && style.underlineWidth > 0.0f) {
			ColouredQuad underline;
			underline.topLeft = glm::fvec2(topLeft.x, bottomRight.y - style.underlineWidth);
			underline.bottomRight = bottomRight;
			underline.colour = style.indicator;
			renderer.render(underline);
		}
		const float size = style.badgeSize;
		if (size <= 0.0f || !iconVisible()) {
			continue;
		}
		const glm::fvec2 badge = badgeTopLeft(*field);
		ColouredQuad background;
		background.topLeft = badge;
		background.bottomRight = badge + glm::fvec2(size);
		background.colour = style.indicator;
		renderer.render(background);
		// The exclamation mark is a bar and a dot sized from the badge, so a restyled badge keeps
		// the glyph proportional without a texture or a font.
		const float halfWidth = std::max(size * 0.09f, 0.5f);
		const float centreX = badge.x + size * 0.5f;
		ColouredQuad bar;
		bar.topLeft = glm::fvec2(centreX - halfWidth, badge.y + size * 0.20f);
		bar.bottomRight = glm::fvec2(centreX + halfWidth, badge.y + size * 0.60f);
		bar.colour = style.mark;
		renderer.render(bar);
		ColouredQuad dot;
		dot.topLeft = glm::fvec2(centreX - halfWidth, badge.y + size * 0.70f);
		dot.bottomRight = glm::fvec2(centreX + halfWidth, badge.y + size * 0.84f);
		dot.colour = style.mark;
		renderer.render(dot);
	}
}

void ErrorProvider::setBlinkInterval(double seconds) noexcept
{
	blinkSeconds = seconds > 0.0 ? seconds : 0.0;
}

void ErrorProvider::advance(double seconds) noexcept
{
	if (seconds > 0.0)
		blinkElapsed += seconds;
}

bool ErrorProvider::iconVisible() const noexcept
{
	if (blinkSeconds <= 0.0)
		return true;
	const double phase = std::fmod(blinkElapsed, blinkSeconds * 2.0);
	return phase < blinkSeconds;
}

} // namespace Gui
} // namespace Lotte
