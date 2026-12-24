#include <Lotte/GFX/LteShadowCascades.hpp>
#include <Lotte/GFX/LteForwardPass.hpp>
#include <Lotte/GFX/LteShadowMap.hpp>
#include <algorithm>
#include <stdexcept>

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

CascadeSelection selectCascade(float viewDistance, float split0, float split1, std::uint32_t count,
							   float blendFraction) noexcept
{
	CascadeSelection selection;
	if (count == 0u)
		return selection;
	if (count == 1u)
		return selection;
	const std::uint32_t clampedCount = std::min<std::uint32_t>(count, 3u);
	if (viewDistance < split0)
		selection.primary = 0u;
	else if (clampedCount > 2u && viewDistance < split1)
		selection.primary = 1u;
	else
		selection.primary = clampedCount > 2u ? 2u : 1u;
	selection.secondary = selection.primary;
	const float fraction = std::clamp(blendFraction, 0.0f, 0.5f);
	if (fraction <= 0.0f)
		return selection;
	const auto consider = [&](std::uint32_t other, float distanceToBoundary, float split) {
		const float band = split * fraction;
		if (!(band > 1e-6f) || distanceToBoundary >= band || distanceToBoundary < 0.0f)
			return;
		const float t = std::clamp(distanceToBoundary / band, 0.0f, 1.0f);
		const float smooth = t * t * (3.0f - 2.0f * t);
		const float weight = 0.5f * (1.0f - smooth);
		if (weight > selection.blend) {
			selection.blend = weight;
			selection.secondary = other;
		}
	};
	if (selection.primary == 0u) {
		consider(1u, split0 - viewDistance, split0);
	} else if (selection.primary == 1u) {
		consider(0u, viewDistance - split0, split0);
		if (clampedCount > 2u)
			consider(2u, split1 - viewDistance, split1);
	} else if (selection.primary == 2u) {
		consider(1u, viewDistance - split1, split1);
	}
	return selection;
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
		const float quantum = settings.radiusQuantum;
		if (quantum > 0.0f)
			radius = std::ceil(radius / quantum) * quantum;

		const float texel = 2.0f * radius / float(settings.resolution);
		// Snap the box centre on a light-space grid that is independent of the camera's position.
		// Building the light view around `centre` first makes the centre always project to the same
		// light-space point, which silently turns snapping into a no-op and lets the grid swim as
		// the camera moves.
		const glm::mat4 lightRotation = glm::lookAt(direction, glm::vec3(0.0f), up);
		const glm::vec3 lightCentre = glm::vec3(lightRotation * glm::vec4(centre, 1.0f));
		const glm::vec3 snapped = snapToTexel(lightCentre, texel);
		const glm::vec3 snappedWorld = glm::vec3(glm::inverse(lightRotation)
			* glm::vec4(snapped, 1.0f));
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

PixelRect cascadeShadowAtlasTile(std::uint32_t cascade, std::uint16_t tileSize) noexcept
{
	if (cascade >= CascadeShadowAtlasColumns || tileSize == 0)
		return PixelRect {};
	const float edge = static_cast<float>(tileSize);
	return PixelRect { static_cast<float>(cascade) * edge, 0.0f, edge, edge };
}

CascadeShadowAtlas CascadeShadowAtlas::create(ResourceFactory& factory, std::uint16_t tileSize,
		std::uint32_t cascadeCount, std::uint32_t columns)
{
	if (tileSize == 0 || cascadeCount == 0 || cascadeCount > CascadeShadowAtlasColumns)
		throw std::invalid_argument("CascadeShadowAtlas: tile size and cascade count must be valid");
	const std::uint32_t resolvedColumns = std::clamp(columns, 1u, cascadeCount);
	const std::uint32_t resolvedRows = (cascadeCount + resolvedColumns - 1u) / resolvedColumns;
	RenderTargetDescription description;
	description.width = static_cast<std::uint16_t>(tileSize * resolvedColumns);
	description.height = static_cast<std::uint16_t>(tileSize * resolvedRows);
	description.colorFormat = Kld::TextureFormat::RGBA8U;
	description.depth = true;
	description.depthFormat = Kld::TextureFormat::DEPTH_COMPONENT24;
	description.sampleable = true;
	description.clearColor = glm::fvec4(0.0f, 0.0f, 0.0f, 1.0f);
	description.clearDepth = 1.0f;

	CascadeShadowAtlas atlas;
	atlas.target_ = RenderTarget::create(factory, description);
	atlas.tileSize_ = tileSize;
	atlas.cascadeCount_ = cascadeCount;
	atlas.columns_ = resolvedColumns;
	atlas.rows_ = resolvedRows;
	return atlas;
}

PixelRect CascadeShadowAtlas::tile(std::uint32_t cascade) const noexcept
{
	if (!isValid() || cascade >= cascadeCount_)
		return PixelRect {};
	const std::uint32_t column = cascade % columns_;
	const std::uint32_t row = cascade / columns_;
	const float edge = static_cast<float>(tileSize_);
	return PixelRect { static_cast<float>(column) * edge, static_cast<float>(row) * edge,
			   edge, edge };
}

void CascadeShadowAtlas::applyTo(FrameUniforms& frame) const noexcept
{
	if (!isValid())
		return;
	frame.shadowAtlas = glm::fvec4(static_cast<float>(columns_), static_cast<float>(rows_),
			static_cast<float>(SpotShadowAtlasColumns),
			static_cast<float>(PointShadowArrayColumns));
	frame.shadowQuality.y = static_cast<float>(SpotShadowAtlasRows);
	frame.shadowQuality.z = static_cast<float>(PointShadowArrayRows);
}

} // namespace Gfx
} // namespace Lotte
