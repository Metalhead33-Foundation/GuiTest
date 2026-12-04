#include <Lotte/Gui/Controls/LteLabel.hpp>
#include <utility>

namespace Lotte {
namespace Gui {

Label::Label() = default;

Label::Label(std::string text)
{
	setText(std::move(text));
}

void Label::setText(std::string value)
{
	labelText = std::move(value);
	contentKind = LabelContent::Text;
	if (sizesToContent) {
		adjustSize();
	}
}

void Label::setAutoSize(bool value)
{
	sizesToContent = value;
	if (value) {
		adjustSize();
	}
}

glm::fvec2 Label::preferredSize() const
{
	// A label has no padding of its own: its text *is* its content, and the box a caller gives it is
	// the slack around that. Without a measurer the honest answer is the size it already has.
	if (!measurer || contentKind != LabelContent::Text || labelText.empty()) {
		return size();
	}
	return glm::max(measurer(labelText, textAttributes), glm::fvec2(0.0f));
}

void Label::adjustSize()
{
	const glm::fvec2 corner = glm::min(topLeft(), bottomRight());
	const glm::fvec2 wanted = preferredSize();
	setPosition(corner, corner + wanted);
}

void Label::setAtlasRect(const TextureCoordDuo& region) noexcept
{
	atlasRegion = region;
	contentKind = LabelContent::Texture;
}

void Label::clearAtlasRect() noexcept
{
	atlasRegion = TextureCoordDuo { glm::fvec2(0.0f), glm::fvec2(1.0f) };
}

bool Label::onClick(const glm::fvec2& offset, std::uint8_t button, std::uint8_t state,
					std::uint8_t clicks)
{
	(void)offset;
	(void)button;
	(void)state;
	(void)clicks;
	// A label is display-only: the event belongs to whatever is under it.
	return false;
}

void Label::render(GuiRenderer& renderer)
{
	if (hidden()) {
		return;
	}
	switch (contentKind) {
	case LabelContent::Empty:
		return;
	case LabelContent::Colour: {
		ColouredQuad quad;
		quad.topLeft = topLeft();
		quad.bottomRight = bottomRight();
		quad.colour = fillColour;
		renderer.render(quad);
		return;
	}
	case LabelContent::Texture: {
		ColouredTexturedQuad quad;
		quad.topLeft = topLeft();
		quad.bottomRight = bottomRight();
		quad.uv[0] = atlasRegion.first;
		quad.uv[1] = atlasRegion.second;
		quad.binding = textureBinding;
		quad.colour = fillColour;
		renderer.render(quad);
		return;
	}
	case LabelContent::Text: {
		// The block is rebuilt every frame: the rectangle and the alignment can change without
		// the text changing, and a stale box is exactly the bug a caption in a dragged window
		// would show.
		lastBlock.text = labelText;
		lastBlock.attributes = textAttributes;
		lastBlock.topLeft = topLeft();
		lastBlock.bottomRight = bottomRight();
		lastBlock.align = textAlign;
		if (textPainter) {
			textPainter(lastBlock, renderer);
		}
		return;
	}
	}
}

void Label::iterateOverChildren(const ChildIterator& iterator)
{
	(void)iterator;
}

void Label::iterateOverChildren(const ConstChildIterator& iterator) const
{
	(void)iterator;
}

void Label::timedUpdate(float deltaSeconds)
{
	(void)deltaSeconds;
	// TODO(animated labels): an animated texture needs a frame table and a clock; both belong to
	// the node that owns the animation, not to this primitive (see Lotte/README.md).
}

} // namespace Gui
} // namespace Lotte
