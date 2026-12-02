#include <Lotte/Gui/LteGroupBox.hpp>
#include <algorithm>
#include <utility>

namespace Lotte {
namespace Gui {

GroupBox::GroupBox(std::string title)
{
	if (!title.empty()) {
		setTitle(std::move(title));
	}
}

void GroupBox::setTitle(std::string value)
{
	titleLabel_.setText(std::move(value));
	titleLabel_.setAlign(LabelAlign::Left);
}

void GroupBox::addChild(ChildPtr child)
{
	if (!child) {
		return;
	}
	const auto found = std::find(children_.begin(), children_.end(), child);
	if (found == children_.end()) {
		children_.push_back(std::move(child));
	}
}

bool GroupBox::removeChild(const Renderable* child)
{
	const auto found = std::find_if(children_.begin(), children_.end(),
									[child](const ChildPtr& entry) {
										return entry.get() == child;
									});
	if (found == children_.end()) {
		return false;
	}
	children_.erase(found);
	return true;
}

void GroupBox::clearChildren()
{
	children_.clear();
}

bool GroupBox::onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
					   std::uint8_t clicks)
{
	(void)offset;
	(void)button;
	(void)state;
	(void)clicks;
	// The frame is decoration; a click belongs to whichever child (or nothing) is under it.
	return false;
}

void GroupBox::render(GuiRenderer& renderer)
{
	if (hidden()) {
		return;
	}
	const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
	const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());
	if (maximum.x <= minimum.x || maximum.y <= minimum.y) {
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

	const auto skin = themedTheme != nullptr
		? themedTheme->skin(ThemeElement::Panel, state())
		: std::nullopt;
	if (skin) {
		ColouredTexturedQuad quad;
		quad.topLeft = minimum;
		quad.bottomRight = maximum;
		quad.uv[0] = skin->uv[0];
		quad.uv[1] = skin->uv[1];
		quad.binding = skin->binding;
		quad.colour = skin->tint;
		renderer.render(quad);
	} else {
		if (style.filled) {
			flat(minimum, maximum, style.background);
		}
		// A hairline frame: four quads, clamped to at least one pixel so it cannot vanish at a
		// fractional pixel size.
		const float line = std::max(style.lineWidth, 1.0f);
		flat(minimum, glm::fvec2(maximum.x, minimum.y + line), style.frame);
		flat(glm::fvec2(minimum.x, maximum.y - line), maximum, style.frame);
		flat(minimum, glm::fvec2(minimum.x + line, maximum.y), style.frame);
		flat(glm::fvec2(maximum.x - line, minimum.y), maximum, style.frame);
	}

	if (!titleLabel_.text().empty()) {
		const glm::fvec2 titleTopLeft = minimum + style.titleInset;
		titleLabel_.setPosition(titleTopLeft, glm::fvec2(maximum.x, titleTopLeft.y + 16.0f));
		titleLabel_.render(renderer);
	}
}

void GroupBox::iterateOverChildren(const ChildIterator& iterator)
{
	for (const ChildPtr& child : children_) {
		iterator(*child);
	}
}

void GroupBox::iterateOverChildren(const ConstChildIterator& iterator) const
{
	for (const ChildPtr& child : children_) {
		iterator(*child);
	}
}

void GroupBox::timedUpdate(float deltaSeconds)
{
	(void)deltaSeconds;
}

} // namespace Gui
} // namespace Lotte
