#include <Lotte/Gui/Controls/LteModelPreview.hpp>
#include <algorithm>
#include <cmath>

namespace Lotte {
namespace Gui {

ModelPreview::ModelPreview()
{
	setFlag(true, WidgetStateFlag::Enabled);
	view_.setFlipV(true);
	view_.setFit(TextureFit::Contain);
}

void ModelPreview::setSurface(std::shared_ptr<Gfx::RenderSurface> surface) noexcept
{
	surface_ = std::move(surface);
	lastRevision_ = 0;
	dirty_ = true;
}

bool ModelPreview::prepareSurface(Kld::HandleId sampler)
{
	if (!surface_ || !surface_->isValid()) {
		return false;
	}
	if (autoResize_) {
		const glm::fvec2 tl = glm::min(topLeft(), bottomRight());
		const glm::fvec2 br = glm::max(topLeft(), bottomRight());
		const std::uint32_t w = static_cast<std::uint32_t>(std::max(0.0f, std::round(br.x - tl.x)));
		const std::uint32_t h = static_cast<std::uint32_t>(std::max(0.0f, std::round(br.y - tl.y)));
		if (w > 0 && h > 0) {
			const glm::uvec2 cur = surface_->size();
			if (cur.x != w || cur.y != h) {
				surface_->resize(glm::uvec2(w, h));
				dirty_ = true;
			}
		}
	}
	const std::uint64_t rev = surface_->revision();
	const bool shouldRender = live_ || dirty_ || rev != lastRevision_;
	if (shouldRender) {
		surface_->render();
		dirty_ = false;
		lastRevision_ = surface_->revision();
	}
	const glm::uvec2 sz = surface_->size();
	view_.setSourceSize(glm::fvec2(float(sz.x), float(sz.y)));
	view_.setBinding(GuiTextureBinding{ surface_->presentImage(), sampler });
	return shouldRender;
}

void ModelPreview::clampCamera() noexcept
{
	camera_.minDistance = std::max(0.01f, camera_.minDistance);
	camera_.maxDistance = std::max(camera_.minDistance, camera_.maxDistance);
	camera_.maxPitchRadians = std::max(camera_.minPitchRadians, camera_.maxPitchRadians);
	camera_.pitchRadians = std::clamp(camera_.pitchRadians,
					  camera_.minPitchRadians, camera_.maxPitchRadians);
	camera_.distance = std::clamp(camera_.distance, camera_.minDistance, camera_.maxDistance);
}

void ModelPreview::setCameraState(const ModelPreviewCameraState& state)
{
	camera_ = state;
	clampCamera();
	dirty_ = true;
	cameraChanged.emit(camera_);
}

void ModelPreview::orbitBy(float dYawRadians, float dPitchRadians)
{
	camera_.yawRadians += dYawRadians;
	camera_.pitchRadians += dPitchRadians;
	clampCamera();
	dirty_ = true;
	cameraChanged.emit(camera_);
}

void ModelPreview::zoomBy(float deltaDistance)
{
	camera_.distance += deltaDistance;
	clampCamera();
	dirty_ = true;
	cameraChanged.emit(camera_);
}

void ModelPreview::panBy(glm::fvec2 delta)
{
	camera_.targetOffset.x += delta.x;
	camera_.targetOffset.y += delta.y;
	dirty_ = true;
	cameraChanged.emit(camera_);
}

void ModelPreview::applyPreset(const ModelPreviewPreset& preset)
{
	camera_.yawRadians = preset.yawRadians;
	camera_.pitchRadians = preset.pitchRadians;
	camera_.distance = preset.distance;
	camera_.targetOffset = preset.targetOffset;
	clampCamera();
	dirty_ = true;
	cameraChanged.emit(camera_);
	if (!preset.lightingPreset.empty()) {
		lightingPresetChanged.emit(preset.lightingPreset);
	}
}

bool ModelPreview::onClick(const glm::fvec2& offset, std::uint8_t button,
			   std::uint8_t state, std::uint8_t clicks)
{
	(void)clicks;
	if (!getFlag(WidgetStateFlag::Enabled)) {
		return false;
	}
	if (button == 1) {
		orbiting_ = (state != 0);
		lastPointer_ = offset;
		setFlag(orbiting_ || panning_, WidgetStateFlag::Clicked);
		return true;
	}
	if (button == 3) {
		panning_ = (state != 0);
		lastPointer_ = offset;
		setFlag(orbiting_ || panning_, WidgetStateFlag::Clicked);
		return true;
	}
	return false;
}

void ModelPreview::onPointerMove(const glm::fvec2& offset)
{
	const glm::fvec2 delta = offset - lastPointer_;
	lastPointer_ = offset;
	if (orbiting_) {
		orbitBy(delta.x * style_.orbitSensitivity, delta.y * style_.orbitSensitivity);
	} else if (panning_) {
		panBy(glm::fvec2(-delta.x, delta.y) * style_.panSensitivity);
	}
}

bool ModelPreview::onWheel(float notches, const glm::fvec2&)
{
	if (!getFlag(WidgetStateFlag::Enabled) || std::abs(notches) <= 1e-6f) {
		return false;
	}
	zoomBy(-notches * style_.zoomSensitivity);
	return true;
}

bool ModelPreview::keyPress(const KeyEvent& event)
{
	if (!getFlag(WidgetStateFlag::Enabled) || !event.pressed) {
		return false;
	}
	switch (event.code) {
	case KeyCode::Left:  orbitBy(-style_.keyOrbitStep, 0.0f); return true;
	case KeyCode::Right: orbitBy(style_.keyOrbitStep, 0.0f); return true;
	case KeyCode::Up:    orbitBy(0.0f, -style_.keyOrbitStep); return true;
	case KeyCode::Down:  orbitBy(0.0f, style_.keyOrbitStep); return true;
	default: break;
	}
	if (event.character == '+' || event.character == '=') {
		zoomBy(-style_.zoomSensitivity);
		return true;
	}
	if (event.character == '-') {
		zoomBy(style_.zoomSensitivity);
		return true;
	}
	return false;
}

void ModelPreview::timedUpdate(float deltaSeconds)
{
	if (std::abs(autoRotateSpeed_) > 1e-6f && deltaSeconds > 0.0f) {
		orbitBy(autoRotateSpeed_ * deltaSeconds, 0.0f);
	}
}

void ModelPreview::render(GuiRenderer& renderer)
{
	if (hidden()) {
		return;
	}
	const glm::fvec2 tl = glm::min(topLeft(), bottomRight());
	const glm::fvec2 br = glm::max(topLeft(), bottomRight());
	if (br.x <= tl.x || br.y <= tl.y) {
		return;
	}
	if (style_.drawBackground || style_.borderWidth > 0.0f) {
		SdfRect frame;
		frame.topLeft = tl;
		frame.bottomRight = br;
		frame.fillColour = style_.drawBackground ? style_.backgroundColour : glm::fvec4(0.0f);
		frame.borderWidth = std::max(0.0f, style_.borderWidth);
		frame.borderColour = style_.borderColour;
		renderer.render(frame);
	}
	view_.setPosition(tl, br);
	view_.render(renderer);
}

} // namespace Gui
} // namespace Lotte
