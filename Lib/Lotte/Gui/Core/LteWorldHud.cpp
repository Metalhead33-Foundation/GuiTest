#include <Lotte/Gui/Core/LteWorldHud.hpp>
#include <algorithm>
#include <cmath>
#include <limits>

namespace Lotte {
namespace Gui {

namespace {

glm::fvec2 intersectBoxRay(glm::fvec2 center, glm::fvec2 dir, float halfW, float halfH) noexcept
{
	if (halfW <= 0.0f && halfH <= 0.0f) {
		return center;
	}
	float t = std::numeric_limits<float>::infinity();
	if (std::abs(dir.x) > 1e-6f) {
		t = std::min(t, halfW / std::abs(dir.x));
	}
	if (std::abs(dir.y) > 1e-6f) {
		t = std::min(t, halfH / std::abs(dir.y));
	}
	if (!std::isfinite(t)) {
		return center;
	}
	return glm::fvec2(
		std::clamp(center.x + dir.x * t, center.x - halfW, center.x + halfW),
		std::clamp(center.y + dir.y * t, center.y - halfH, center.y + halfH));
}

} // namespace

ProjectedHudPoint projectWorldToHud(const glm::fvec3& worldPos,
				    const glm::fmat4& canonicalViewProjection,
				    const Gfx::PixelRect& viewport,
				    float edgeMargin) noexcept
{
	ProjectedHudPoint out;
	if (viewport.width <= 0.0f || viewport.height <= 0.0f) {
		return out;
	}

	const float marginX = std::clamp(edgeMargin, 0.0f, viewport.width * 0.5f);
	const float marginY = std::clamp(edgeMargin, 0.0f, viewport.height * 0.5f);
	const glm::fvec2 center(viewport.x + viewport.width * 0.5f,
				viewport.y + viewport.height * 0.5f);
	const float halfW = std::max(0.0f, viewport.width * 0.5f - marginX);
	const float halfH = std::max(0.0f, viewport.height * 0.5f - marginY);

	const glm::fvec4 clip = canonicalViewProjection * glm::fvec4(worldPos, 1.0f);
	out.valid = true;

	if (clip.w > 1e-6f) {
		out.inFront = true;
		const float invW = 1.0f / clip.w;
		const glm::fvec2 ndc(clip.x * invW, clip.y * invW);
		out.clipDepth = clip.z * invW;
		out.screenPosition = glm::fvec2(
			viewport.x + (ndc.x * 0.5f + 0.5f) * viewport.width,
			viewport.y + (0.5f - ndc.y * 0.5f) * viewport.height);
		out.onScreen = out.screenPosition.x >= viewport.x
			&& out.screenPosition.x <= viewport.right()
			&& out.screenPosition.y >= viewport.y
			&& out.screenPosition.y <= viewport.bottom();

		const glm::fvec2 delta = out.screenPosition - center;
		const float lenSq = glm::dot(delta, delta);
		if (lenSq > 1e-8f) {
			out.edgeNormal = delta * (1.0f / std::sqrt(lenSq));
			out.edgeAngleRadians = std::atan2(out.edgeNormal.y, out.edgeNormal.x);
		}
		if (out.onScreen) {
			out.clampedPosition = glm::fvec2(
				std::clamp(out.screenPosition.x, center.x - halfW, center.x + halfW),
				std::clamp(out.screenPosition.y, center.y - halfH, center.y + halfH));
		} else {
			out.clampedPosition = intersectBoxRay(center, delta, halfW, halfH);
		}
		return out;
	}

	// Behind the camera plane: do NOT divide by negative clip.w (which would mirror left/right).
	// In canonical right-handed -z clip space, clip.x is already +right and -clip.y is +down.
	out.inFront = false;
	out.onScreen = false;
	out.clipDepth = -1.0f;

	glm::fvec2 dir(clip.x, -clip.y);
	const float lenSq = glm::dot(dir, dir);
	if (lenSq <= 1e-10f) {
		dir = glm::fvec2(0.0f, 1.0f);
	} else {
		dir *= (1.0f / std::sqrt(lenSq));
	}
	out.edgeNormal = dir;
	out.edgeAngleRadians = std::atan2(dir.y, dir.x);
	out.clampedPosition = intersectBoxRay(center, dir, halfW, halfH);
	out.screenPosition = center + dir * (std::max(viewport.width, viewport.height) * 2.0f);
	return out;
}

ProjectedHudPoint projectWorldToHud(const glm::fvec3& worldPos,
				    const Gfx::Camera& camera,
				    const Gfx::PixelRect& viewport,
				    float edgeMargin) noexcept
{
	return projectWorldToHud(worldPos, camera.canonicalViewProjection(), viewport, edgeMargin);
}

float computeRelativeBearingRadians(const glm::fvec3& cameraPos,
				    const glm::fvec3& cameraForward,
				    const glm::fvec3& targetPos,
				    const glm::fvec3& worldUp) noexcept
{
	const float upLenSq = glm::dot(worldUp, worldUp);
	if (upLenSq <= 1e-8f) {
		return 0.0f;
	}
	const glm::fvec3 up = worldUp * (1.0f / std::sqrt(upLenSq));

	glm::fvec3 fwd = cameraForward - up * glm::dot(cameraForward, up);
	const float fwdLenSq = glm::dot(fwd, fwd);
	if (fwdLenSq <= 1e-8f) {
		return 0.0f;
	}
	fwd *= (1.0f / std::sqrt(fwdLenSq));

	const glm::fvec3 delta = targetPos - cameraPos;
	const glm::fvec3 toTarget = delta - up * glm::dot(delta, up);
	if (glm::dot(toTarget, toTarget) <= 1e-8f) {
		return 0.0f;
	}

	const glm::fvec3 right = glm::cross(fwd, up);
	const float x = glm::dot(toTarget, right);
	const float z = glm::dot(toTarget, fwd);
	return std::atan2(x, z);
}

} // namespace Gui
} // namespace Lotte
