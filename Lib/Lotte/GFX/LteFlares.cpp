#include <Lotte/GFX/LteFlares.hpp>
#include <algorithm>
#include <cmath>

namespace Lotte {
namespace Gfx {

float screenEdgeFade(const glm::vec2& ndc, float margin) noexcept
{
	const float edge = 1.0f - std::max(std::abs(ndc.x), std::abs(ndc.y));
	if (margin <= 1e-6f) {
		return edge >= 0.0f ? 1.0f : 0.0f;
	}
	return std::clamp(edge / margin, 0.0f, 1.0f);
}

std::vector<ScreenFlare> resolveScreenFlares(std::span<const LensFlare> flares,
		const glm::mat4& viewProjection, const glm::vec2& viewportSize,
		const HierarchicalDepthBuffer* depth, const FlareSettings& settings)
{
	std::vector<ScreenFlare> resolved;
	resolved.reserve(flares.size());
	const float height = viewportSize.y > 0.0f
		? viewportSize.y : (viewportSize.x > 0.0f ? viewportSize.x : 1.0f);
	for (const LensFlare& flare : flares) {
		ScreenFlare result;
		result.colour = flare.colour;
		if (!flare.enabled) {
			resolved.push_back(result);
			continue;
		}
		const glm::vec4 clip = viewProjection * glm::fvec4(flare.worldPosition, 1.0f);
		if (clip.w <= 1e-6f || clip.w > settings.maxDistance) {
			resolved.push_back(result);
			continue;
		}
		const glm::vec2 ndc = glm::vec2(clip) / clip.w;
		result.ndc = ndc;
		if (std::abs(ndc.x) > 1.0f || std::abs(ndc.y) > 1.0f) {
			resolved.push_back(result);
			continue;
		}
		const float pixels = settings.baseSizeScale * flare.worldSize
			/ std::max(clip.w, 1e-6f) * 0.5f * height;
		result.sizePixels = std::clamp(pixels, settings.minScreenSize, settings.maxScreenSize);
		float visibility = screenEdgeFade(ndc, settings.edgeFadeMargin);
		if (depth != nullptr && depth->isBuilt()) {
			const float radius = std::max(flare.worldSize, settings.occlusionBias);
			Elv::Util::Aabb box;
			box.minimum = flare.worldPosition - glm::vec3(radius);
			box.maximum = flare.worldPosition + glm::vec3(radius);
			if (depth->test(box, viewProjection) == OcclusionVerdict::Occluded) {
				visibility = 0.0f;
			}
		}
		result.visibility = visibility;
		result.visible = visibility > 0.0f;
		resolved.push_back(result);
	}
	return resolved;
}

} // namespace Gfx
} // namespace Lotte
