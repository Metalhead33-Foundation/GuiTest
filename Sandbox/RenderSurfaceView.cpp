#include "RenderSurfaceView.hpp"
#include <algorithm>
#include <cmath>
#include <utility>

namespace Sandbox {

RenderSurfaceView::RenderSurfaceView() = default;

RenderSurfaceView::RenderSurfaceView(std::shared_ptr<Lotte::Gfx::RenderSurface> surface)
	: renderSurface(std::move(surface))
{
	setFlipV(true);
}

void RenderSurfaceView::setSurface(std::shared_ptr<Lotte::Gfx::RenderSurface> value) noexcept
{
	renderSurface = std::move(value);
	lastRevision = 0u;
	if (!renderSurface) {
		setBinding(Lotte::Gui::GuiTextureBinding {});
	}
}

bool RenderSurfaceView::prepare()
{
	if (!renderSurface || !renderSurface->isValid()) {
		return false;
	}

	bool resized = false;
	if (resizeToWidget) {
		const glm::fvec2 minimum = glm::min(topLeft(), bottomRight());
		const glm::fvec2 maximum = glm::max(topLeft(), bottomRight());
		const auto wanted = glm::uvec2(
			static_cast<std::uint32_t>(std::max(1L, std::lround(maximum.x - minimum.x))),
			static_cast<std::uint32_t>(std::max(1L, std::lround(maximum.y - minimum.y))));
		if (renderSurface->size() != wanted) {
			renderSurface->resize(wanted);
			resized = true;
		}
	}

	const std::uint64_t revision = renderSurface->revision();
	const bool due = resized || liveSurface || lastRevision == 0u || revision != lastRevision;
	if (due) {
		renderSurface->render();
		lastRevision = renderSurface->revision();
	}

	Lotte::Gui::GuiTextureBinding binding;
	binding.texture = renderSurface->presentImage();
	setBinding(binding);
	setSourceSize(glm::fvec2(renderSurface->size()));
	setFlipV(true);
	return due;
}

} // namespace Sandbox
