#include <Lotte/Gui/Controls/LteTextureView.hpp>
#include <algorithm>
#include <cmath>
#include <utility>

namespace Lotte {
namespace Gui {

const char* textureFitName(TextureFit fit) noexcept
{
	switch (fit) {
		case TextureFit::Stretch: return "stretch";
		case TextureFit::Contain: return "contain";
		case TextureFit::Cover: return "cover";
	}
	return nullptr;
}

TextureView::TextureView()
	: TextureView(GuiTextureBinding {})
{
}

TextureView::TextureView(GuiTextureBinding binding)
	: textureBinding(std::move(binding))
{
	window.first = glm::fvec2(0.0f, 0.0f);
	window.second = glm::fvec2(1.0f, 1.0f);
}

void TextureView::clearSourceWindow() noexcept
{
	window.first = glm::fvec2(0.0f, 0.0f);
	window.second = glm::fvec2(1.0f, 1.0f);
}

bool TextureView::onClick(const glm::fvec2& offset, std::uint8_t button,
						  std::uint8_t state, std::uint8_t clicks)
{
	(void)offset;
	(void)button;
	(void)state;
	(void)clicks;
	// An image view is content, not an action. A caller that needs interaction wraps it in a
	// button/composite or derives a control with an explicit contract.
	return false;
}

void TextureView::render(GuiRenderer& renderer)
{
	if (hidden() || textureBinding.texture == 0) {
		return;
	}
	const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
	const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());
	const float destinationWidth = maximum.x - minimum.x;
	const float destinationHeight = maximum.y - minimum.y;
	if (destinationWidth <= 0.0f || destinationHeight <= 0.0f) {
		return;
	}

	glm::fvec2 uv0 = window.first;
	glm::fvec2 uv1 = window.second;
	glm::fvec2 quadMinimum = minimum;
	glm::fvec2 quadMaximum = maximum;

	const float sourceWidth = std::abs((uv1.x - uv0.x) * sourcePixels.x);
	const float sourceHeight = std::abs((uv1.y - uv0.y) * sourcePixels.y);
	const float sourceAspect = sourceHeight > 0.0f ? sourceWidth / sourceHeight : 1.0f;
	const float destinationAspect = destinationWidth / destinationHeight;

	if (fitMode == TextureFit::Contain && sourceWidth > 0.0f && sourceHeight > 0.0f) {
		// Preserve the source aspect and centre the smaller rectangle in the widget.
		float fittedWidth = destinationWidth;
		float fittedHeight = destinationHeight;
		if (sourceAspect > destinationAspect) {
			fittedHeight = destinationWidth / sourceAspect;
		} else {
			fittedWidth = destinationHeight * sourceAspect;
		}
		const glm::fvec2 centre = (minimum + maximum) * 0.5f;
		quadMinimum = centre - glm::fvec2(fittedWidth, fittedHeight) * 0.5f;
		quadMaximum = centre + glm::fvec2(fittedWidth, fittedHeight) * 0.5f;
	} else if (fitMode == TextureFit::Cover && sourceWidth > 0.0f && sourceHeight > 0.0f) {
		// Fill the rectangle and crop the centre of the source window instead.
		if (sourceAspect > destinationAspect) {
			const float visible = destinationAspect / sourceAspect;
			const float span = uv1.x - uv0.x;
			const float inset = span * (1.0f - visible) * 0.5f;
			uv0.x += inset;
			uv1.x -= inset;
		} else {
			const float visible = sourceAspect / destinationAspect;
			const float span = uv1.y - uv0.y;
			const float inset = span * (1.0f - visible) * 0.5f;
			uv0.y += inset;
			uv1.y -= inset;
		}
	}

	ColouredTexturedQuad quad;
	quad.topLeft = quadMinimum;
	quad.bottomRight = quadMaximum;
	quad.uv[0] = glm::fvec2(uv0.x, flipVertical ? uv1.y : uv0.y);
	quad.uv[1] = glm::fvec2(uv1.x, flipVertical ? uv0.y : uv1.y);
	quad.binding = textureBinding;
	quad.colour = tintColour;
	renderer.render(quad);
}

void TextureView::iterateOverChildren(const ChildIterator& iterator)
{
	(void)iterator;
}

void TextureView::iterateOverChildren(const ConstChildIterator& iterator) const
{
	(void)iterator;
}

void TextureView::timedUpdate(float deltaSeconds)
{
	(void)deltaSeconds;
}

} // namespace Gui
} // namespace Lotte
