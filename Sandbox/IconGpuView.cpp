#include "IconGpuView.hpp"
#include "IconDemo.hpp"
#include <Lotte/GFX/LteKaldiContext.hpp>

namespace Sandbox {

std::shared_ptr<IconGpuView> IconGpuView::create(Lotte::Gfx::KaldiContext& context,
		std::uint32_t size, Lotte::Procedural::IconStyle style)
{
	auto view = std::make_shared<IconGpuView>();
	view->context_ = &context;
	view->size_ = std::max(32u, size);
	using namespace Lotte::Procedural;
	view->payloads_ = std::make_unique<IconPayloads>(64u, IconSdfFormat::MsdfaRgba8, 2u);
	const IconPalette palette = iconPalette(IconPaletteName::Crimson);
	view->settings_ = iconRenderSettings(style);
	view->settings_.size = view->size_;
	view->settings_.style = style;
	view->spec_.palette = palette;
	const IconGlyph glyphs[3] = { IconGlyph::Octagon, IconGlyph::Star5, IconGlyph::Circle };
	const IconLayerRole roles[3] = { IconLayerRole::Plate, IconLayerRole::Glyph,
		IconLayerRole::Detail };
	const IconMaterial materials[3] = { IconMaterial::Stone, IconMaterial::Gold,
		IconMaterial::Parchment };
	const float scales[3] = { 0.94f, 0.64f, 0.18f };
	for (int index = 0; index < 3; ++index) {
		IconLayerSpec layer;
		layer.field = view->payloads_->glyph(glyphs[index]).view();
		layer.role = roles[index];
		layer.scale = scales[index];
		layer.style = iconTexturedLayerStyle(roles[index], palette, view->settings_,
			materials[index], 7u);
		view->spec_.layers.push_back(layer);
	}
	try {
		view->renderer_ = IconGpuRenderer::create(context.resources(), view->size_, 128u, 8u,
			65536u);
	} catch (const std::exception& error) {
		view->error_ = error.what();
	}
	return view;
}

bool IconGpuView::isValid() const noexcept { return renderer_.isValid(); }

glm::uvec2 IconGpuView::size() const noexcept
{
	return renderer_.isValid() ? glm::uvec2(renderer_.size()) : glm::uvec2(0u);
}

void IconGpuView::resize(glm::uvec2) {}

void IconGpuView::render()
{
	if (!renderer_.isValid() || !context_)
		return;
	renderer_.record(context_->resources().commands(), spec_, settings_);
	++revision_;
}

Kld::HandleId IconGpuView::presentImage() const noexcept { return renderer_.presentImage(); }

} // namespace Sandbox
