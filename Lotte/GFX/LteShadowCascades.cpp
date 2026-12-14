#include <Lotte/GFX/LteShadowCascades.hpp>
#include <algorithm>

namespace Lotte {
namespace Gfx {

namespace {

/// @brief `pi`, local to this file: the cascade builder is not a shading header.
constexpr float kCascadePi = 3.14159265358979323846f;

} // namespace

std::array<glm::vec3, 8> cascadeCorners(const CascadeView& view, float nearDistance,
										float farDistance) noexcept
{
	std::array<glm::vec3, 8> corners {};
	const float nearPlane = std::max(nearDistance, 1e-4f);
	const float farPlane = std::max(farDistance, nearPlane);
	const float tanHalfY =
		std::tan(std::clamp(view.fovYRadians, 1e-3f, kCascadePi - 1e-3f) * 0.5f);
	const float aspect = std::max(view.aspect, 1e-3f);
	// The corners are built in view space (where the frustum is a box when the near slice is a
	// plane) and carried into the world by the inverse view - the view is right-handed looking down
	// -z, which is the convention `Gfx::Camera` documents.
	const glm::mat4 inverseView = glm::inverse(view.view);
	const glm::fvec2 offsets[4] { { -1.0f, -1.0f }, { 1.0f, -1.0f }, { 1.0f, 1.0f }, { -1.0f, 1.0f } };
	for (int plane = 0; plane < 2; ++plane) {
		const float distance = plane == 0 ? nearPlane : farPlane;
		const float halfHeight = tanHalfY * distance;
		const float halfWidth = halfHeight * aspect;
		for (int corner = 0; corner < 4; ++corner) {
			const glm::vec3 viewPoint(offsets[corner].x * halfWidth, offsets[corner].y * halfHeight,
									  -distance);
			corners[std::size_t(plane) * 4 + std::size_t(corner)] =
				glm::vec3(inverseView * glm::vec4(viewPoint, 1.0f));
		}
	}
	return corners;
}

glm::vec3 snapToTexel(const glm::vec3& lightSpacePoint, float texelWorldSize) noexcept
{
	if (!(texelWorldSize > 0.0f)) {
		return lightSpacePoint;
	}
	return glm::floor(lightSpacePoint / texelWorldSize) * texelWorldSize;
}

std::vector<float> cascadeSplits(const CascadeView& view, const CascadeSettings& settings)
{
	std::vector<float> splits;
	const float nearPlane = std::max(view.nearPlane, 1e-4f);
	const float farPlane = std::max(view.farPlane, nearPlane);
	if (settings.count == 0) {
		return splits;
	}
	const float lambda = std::clamp(settings.splitLambda, 0.0f, 1.0f);
	splits.reserve(settings.count);
	for (std::uint8_t index = 1; index <= settings.count; ++index) {
		const float ratio = float(index) / float(settings.count);
		const float logarithmic = nearPlane * std::pow(farPlane / nearPlane, ratio);
		const float uniform = nearPlane + (farPlane - nearPlane) * ratio;
		splits.push_back(lambda * logarithmic + (1.0f - lambda) * uniform);
	}
	// The last split is the far plane exactly: the blend above asymptotically reaches it, and a
	// floating-point hair short would leave a sliver of the view unshadowed.
	splits.back() = farPlane;
	return splits;
}

std::vector<Cascade> computeCascades(const CascadeView& view, const glm::vec3& lightDirection,
									 const CascadeSettings& settings)
{
	std::vector<Cascade> cascades;
	if (settings.count == 0 || settings.resolution == 0) {
		return cascades;
	}
	const float length = glm::length(lightDirection);
	const glm::vec3 direction =
		length > 1e-6f ? lightDirection / length : glm::vec3(0.0f, 1.0f, 0.0f);
	const glm::vec3 up = std::abs(glm::dot(direction, glm::vec3(0.0f, 1.0f, 0.0f))) > 0.99f
		? glm::vec3(0.0f, 0.0f, 1.0f)
		: glm::vec3(0.0f, 1.0f, 0.0f);
	const std::vector<float> splits = cascadeSplits(view, settings);
	if (splits.empty()) {
		return cascades;
	}

	float start = std::max(view.nearPlane, 1e-4f);
	cascades.reserve(splits.size());
	for (const float finish : splits) {
		const std::array<glm::vec3, 8> corners = cascadeCorners(view, start, finish);
		glm::vec3 centre(0.0f);
		for (const glm::vec3& corner : corners) {
			centre += corner;
		}
		centre /= 8.0f;
		float radius = 0.0f;
		for (const glm::vec3& corner : corners) {
			radius = std::max(radius, glm::length(corner - centre));
		}
		radius = std::max(radius, 1e-3f);

		const glm::mat4 lightView = glm::lookAt(centre + direction * radius, centre, up);
		const float texel = 2.0f * radius / float(settings.resolution);
		const glm::vec3 lightCentre = glm::vec3(lightView * glm::vec4(centre, 1.0f));
		const glm::vec3 snapped = snapToTexel(lightCentre, texel);
		const glm::vec3 snappedWorld = glm::vec3(glm::inverse(lightView) * glm::vec4(snapped, 1.0f));
		const glm::mat4 snappedView =
			glm::lookAt(snappedWorld + direction * radius, snappedWorld, up);

		// Half a texel of slack: snapping moves the box's centre by at most that, and a corner that
		// fell outside the map would show as a hard unshadowed notch.
		const float extent = radius + 0.5f * texel;
		const float depth = radius + std::max(settings.depthPadding, 0.0f);
		const glm::mat4 projection =
			glm::orthoRH_ZO(-extent, extent, -extent, extent, 0.0f, 2.0f * depth);

		Cascade cascade;
		cascade.nearDistance = start;
		cascade.farDistance = finish;
		cascade.lightViewProjection = projection * snappedView;
		cascade.lightSpaceOrigin = snappedWorld;
		cascade.texelWorldSize = texel;
		cascades.push_back(cascade);
		start = finish;
	}
	return cascades;
}

} // namespace Gfx
} // namespace Lotte
