#include <Lotte/Gui/Controls/LteLabel.hpp>
#include <algorithm>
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
	clearAnimation();
	atlasRegion = region;
	contentKind = LabelContent::Texture;
}

void Label::clearAtlasRect() noexcept
{
	clearAnimation();
	atlasRegion = TextureCoordDuo { glm::fvec2(0.0f), glm::fvec2(1.0f) };
}

void Label::setAnimation(std::vector<TextureCoordDuo> frames, float secondsPerFrame, bool loop)
{
	graphStateLink.disconnect();
	graphFrameLink.disconnect();
	graphFinishedLink.disconnect();
	labelGraph.reset();
	animationFrames = std::move(frames);
	animationFrameDuration = std::max(secondsPerFrame, 0.001f);
	animationLoop = loop;
	animationFrameIndex = 0;
	animationClock = 0.0f;
	animationClockRunning = false;
	contentKind = LabelContent::Texture;
}

void Label::setAnimationGraph(std::shared_ptr<LabelAnimationGraph> graph)
{
	clearAnimation();
	labelGraph = std::move(graph);
	if (!labelGraph) {
		return;
	}
	contentKind = LabelContent::Texture;
	graphFrameLink = Elv::Util::ScopedConnection<int>(
		labelGraph->frameChanged.connect([this](int frame) { frameChanged.emit(frame); }));
	graphStateLink = Elv::Util::ScopedConnection<std::string>(
		labelGraph->stateChanged.connect([this](std::string state) {
			animationStateChanged.emit(state);
		}));
	graphFinishedLink = Elv::Util::ScopedConnection<std::string>(
		labelGraph->stateFinished.connect([this](std::string) { animationFinished.emit(); }));
}

void Label::clearAnimation()
{
	graphStateLink.disconnect();
	graphFrameLink.disconnect();
	graphFinishedLink.disconnect();
	labelGraph.reset();
	const bool hadFrame = animationFrameIndex != 0;
	animationFrames.clear();
	animationFrameIndex = 0;
	animationClock = 0.0f;
	animationClockRunning = false;
	if (hadFrame) {
		frameChanged.emit(0);
	}
}

void Label::playAnimation()
{
	if (labelGraph) {
		labelGraph->play();
		return;
	}
	if (animationFrames.empty()) {
		return;
	}
	if (!animationLoop && animationFrameIndex >= int(animationFrames.size()) - 1) {
		animationFrameIndex = 0;
		animationClock = 0.0f;
		frameChanged.emit(animationFrameIndex);
	}
	animationClockRunning = true;
}

void Label::pauseAnimation() noexcept
{
	if (labelGraph) {
		labelGraph->pause();
		return;
	}
	animationClockRunning = false;
}

void Label::stopAnimation() noexcept
{
	if (labelGraph) {
		labelGraph->stop();
		return;
	}
	const bool hadFrame = animationFrameIndex != 0;
	animationClockRunning = false;
	animationFrameIndex = 0;
	animationClock = 0.0f;
	if (hadFrame) {
		frameChanged.emit(0);
	}
}

void Label::setAnimationFrameSeconds(float value) noexcept
{
	animationFrameDuration = std::max(value, 0.001f);
}

bool Label::animationPlaying() const noexcept
{
	return labelGraph ? labelGraph->playing() : animationClockRunning;
}

int Label::animationFrame() const noexcept
{
	if (labelGraph) {
		return labelGraph->frame();
	}
	return animationFrames.empty() ? -1 : animationFrameIndex;
}

void Label::setAnimationFrame(int frame) noexcept
{
	if (animationFrames.empty() || frame < 0 || frame >= int(animationFrames.size())) {
		return;
	}
	animationFrameIndex = frame;
	animationClock = 0.0f;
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
		TextureCoordDuo region = atlasRegion;
		if (labelGraph && labelGraph->currentFrame() != nullptr) {
			region = *labelGraph->currentFrame();
		} else if (!animationFrames.empty()) {
			region = animationFrames[std::size_t(animationFrameIndex)];
		}
		ColouredTexturedQuad quad;
		quad.topLeft = topLeft();
		quad.bottomRight = bottomRight();
		quad.uv[0] = region.first;
		quad.uv[1] = region.second;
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
	if (labelGraph) {
		labelGraph->advance(deltaSeconds);
		return;
	}
	if (!animationClockRunning || animationFrames.empty() || deltaSeconds <= 0.0f) {
		return;
	}
	animationClock += deltaSeconds;
	while (animationClock >= animationFrameDuration) {
		animationClock -= animationFrameDuration;
		if (animationFrameIndex + 1 < int(animationFrames.size())) {
			++animationFrameIndex;
			frameChanged.emit(animationFrameIndex);
		} else if (animationLoop) {
			animationFrameIndex = 0;
			frameChanged.emit(animationFrameIndex);
		} else {
			animationClock = 0.0f;
			animationClockRunning = false;
			animationFinished.emit();
			return;
		}
	}
}

AccessibleRole Label::accessibleRole() const noexcept
{
	return AccessibleRole::Label;
}

AccessibleInfo Label::accessibleInfo() const
{
	AccessibleInfo info = Widget::accessibleInfo();
	info.role = accessibleRole();
	if (contentKind == LabelContent::Text) {
		info.name = labelText;
	}
	return info;
}

} // namespace Gui
} // namespace Lotte
