#include <Lotte/Gui/Controls/LteCompassStrip.hpp>
#include <Lotte/Gui/Core/LteWorldHud.hpp>
#include <algorithm>
#include <array>
#include <cmath>

namespace Lotte {
namespace Gui {

namespace {

constexpr float kPi = 3.141592653589793f;
constexpr float kTwoPi = 6.283185307179586f;

float wrapSignedPi(float angle) noexcept
{
	float a = std::fmod(angle + kPi, kTwoPi);
	if (a < 0.0f) {
		a += kTwoPi;
	}
	return a - kPi;
}

} // namespace

void CompassStrip::setHeadingRadians(float yawRadians) noexcept
{
	headingRadians_ = wrapSignedPi(yawRadians);
	cameraForward_ = glm::fvec3(std::sin(headingRadians_), 0.0f, -std::cos(headingRadians_));
}

void CompassStrip::setCameraPose(glm::fvec3 position, glm::fvec3 forward,
				 glm::fvec3 worldUp) noexcept
{
	cameraPos_ = position;
	cameraForward_ = forward;
	worldUp_ = worldUp;
	headingRadians_ = computeRelativeBearingRadians(
		glm::fvec3(0.0f), glm::fvec3(0.0f, 0.0f, -1.0f), forward, worldUp);
}

void CompassStrip::setFieldOfViewRadians(float fovRadians) noexcept
{
	fovRadians_ = std::clamp(fovRadians, 0.1f, kTwoPi);
}

float CompassStrip::relativeBearingForMarker(const CompassMarker& marker) const noexcept
{
	if (marker.useExplicitBearing) {
		return wrapSignedPi(marker.explicitBearingRadians - headingRadians_);
	}
	return computeRelativeBearingRadians(cameraPos_, cameraForward_, marker.worldPosition, worldUp_);
}

std::optional<float> CompassStrip::markerScreenX(const CompassMarker& marker) const noexcept
{
	const glm::fvec2 tl = glm::min(topLeft(), bottomRight());
	const glm::fvec2 br = glm::max(topLeft(), bottomRight());
	const float width = br.x - tl.x;
	if (width <= 0.0f) {
		return std::nullopt;
	}
	if (!marker.useExplicitBearing && marker.maxDistance > 0.0f) {
		const glm::fvec3 diff = marker.worldPosition - cameraPos_;
		if (glm::dot(diff, diff) > marker.maxDistance * marker.maxDistance) {
			return std::nullopt;
		}
	}
	const float halfFov = fovRadians_ * 0.5f;
	const float rel = relativeBearingForMarker(marker);
	if (!marker.clampToEdge && std::abs(rel) > halfFov) {
		return std::nullopt;
	}
	const float clamped = std::clamp(rel / halfFov, -1.0f, 1.0f);
	const float centerX = (tl.x + br.x) * 0.5f;
	return centerX + clamped * (width * 0.5f);
}

void CompassStrip::render(GuiRenderer& renderer)
{
	if (hidden()) {
		return;
	}
	const glm::fvec2 tl = glm::min(topLeft(), bottomRight());
	const glm::fvec2 br = glm::max(topLeft(), bottomRight());
	const float width = br.x - tl.x;
	const float height = br.y - tl.y;
	if (width <= 0.0f || height <= 0.0f) {
		return;
	}

	const bool clipped = renderer.supportsClipping();
	if (clipped) {
		renderer.pushClip(Gfx::PixelRect{ tl.x, tl.y, width, height });
	}

	SdfRect bg;
	bg.topLeft = tl;
	bg.bottomRight = br;
	bg.fillColour = style_.background;
	bg.borderWidth = 1.0f;
	bg.borderColour = style_.border;
	renderer.render(bg);

	const float halfFov = fovRadians_ * 0.5f;
	const float centerX = (tl.x + br.x) * 0.5f;
	const float halfW = width * 0.5f;

	static constexpr std::array<const char*, 8> kCardinals = {
		"N", "NE", "E", "SE", "S", "SW", "W", "NW"
	};
	for (int deg = 0; deg < 360; deg += 15) {
		const float worldYaw = float(deg) * (kPi / 180.0f);
		const float rel = wrapSignedPi(worldYaw - headingRadians_);
		if (std::abs(rel) > halfFov) {
			continue;
		}
		const float x = centerX + (rel / halfFov) * halfW;
		const bool major = (deg % 45) == 0;
		const float tickH = major ? style_.majorTickHeight : style_.tickHeight;
		ColouredLine tick;
		tick.position[0] = glm::fvec2(x, br.y - tickH);
		tick.position[1] = glm::fvec2(x, br.y);
		tick.thickness = major ? 2.0f : 1.0f;
		tick.colour = style_.tickColour;
		renderer.render(tick);

		if (major && textPainter_) {
			TextBlock label;
			label.text = kCardinals[static_cast<std::size_t>(deg / 45)];
			label.attributes.colour = style_.cardinalTextColour;
			label.attributes.size = 13.0f;
			label.attributes.bold = (deg % 90) == 0;
			label.topLeft = glm::fvec2(x - 16.0f, tl.y + 2.0f);
			label.bottomRight = glm::fvec2(x + 16.0f, br.y - tickH);
			label.align = LabelAlign::Centre;
			textPainter_(label, renderer);
		}
	}

	const float halfMarker = std::max(2.0f, style_.markerSize * 0.5f);
	const float markerY = tl.y + height * 0.5f;
	for (const CompassMarker& marker : markers_) {
		const std::optional<float> x = markerScreenX(marker);
		if (!x.has_value()) {
			continue;
		}
		if (marker.icon.texture != 0) {
			ColouredTexturedQuad quad;
			quad.topLeft = glm::fvec2(*x - halfMarker, markerY - halfMarker);
			quad.bottomRight = glm::fvec2(*x + halfMarker, markerY + halfMarker);
			quad.uv[0] = marker.iconUv.first;
			quad.uv[1] = marker.iconUv.second;
			quad.binding = marker.icon;
			quad.colour = marker.colour;
			renderer.render(quad);
		} else {
			ColouredQuad pip;
			pip.topLeft = glm::fvec2(*x - halfMarker, markerY - halfMarker);
			pip.bottomRight = glm::fvec2(*x + halfMarker, markerY + halfMarker);
			pip.colour = marker.colour;
			renderer.render(pip);
		}
	}

	if (clipped) {
		renderer.popClip();
	}
}

} // namespace Gui
} // namespace Lotte
