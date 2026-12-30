#include <Lotte/GFX/LteShadowMap.hpp>
#include <Lotte/GFX/LteForwardPass.hpp>
#include <Lotte/GFX/LteInstancing.hpp>
#include <Lotte/GFX/LtePipelineCache.hpp>
#include <Lotte/GFX/LteSkinPalette.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <stdexcept>

namespace Lotte {
namespace Gfx {

ShadowTierSettings shadowTierSettings(ShadowQualityTier tier) noexcept
{
	switch (tier) {
	case ShadowQualityTier::Low:
		return ShadowTierSettings { 512, 0.0015f, 0.003f, 2 };
	case ShadowQualityTier::Medium:
		return ShadowTierSettings { 1024, 0.0010f, 0.002f, 3 };
	case ShadowQualityTier::High:
		return ShadowTierSettings { 2048, 0.0007f, 0.0015f, 5 };
	}
	return {};
}

void applyShadowTier(DirectionalShadowMapDescription& description, ShadowQualityTier tier) noexcept
{
	const ShadowTierSettings preset = shadowTierSettings(tier);
	description.resolution = preset.resolution;
	description.normalBias = preset.normalBias;
	description.slopeBias = preset.slopeBias;
	description.qualityTier = tier;
	description.filterMode = preset.filterMode;
}

void applyShadowTier(SpotShadowMapDescription& description, ShadowQualityTier tier) noexcept
{
	const ShadowTierSettings preset = shadowTierSettings(tier);
	description.resolution = preset.resolution;
	description.normalBias = preset.normalBias;
	description.slopeBias = preset.slopeBias;
	description.qualityTier = tier;
}

void applyShadowTier(PointShadowMapDescription& description, ShadowQualityTier tier) noexcept
{
	const ShadowTierSettings preset = shadowTierSettings(tier);
	description.resolution = preset.resolution;
	description.normalBias = preset.normalBias;
	description.slopeBias = preset.slopeBias;
	description.qualityTier = tier;
}

DirectionalShadowMap::DirectionalShadowMap(const DirectionalShadowMapDescription& description)
{
	configure(description);
}

void DirectionalShadowMap::configureCamera(
	const DirectionalShadowMapDescription& description) noexcept
{
	desc = description;
	tier_ = description.qualityTier;
	filterMode_ = description.filterMode;
	desc.resolution = std::max<std::uint16_t>(desc.resolution, 1);
	desc.radius = std::max(desc.radius, 0.001f);
	desc.distance = std::max(desc.distance, desc.nearPlane);
	desc.farPlane = std::max(desc.farPlane, desc.nearPlane + 0.001f);

	const glm::fvec3 direction = glm::length(description.lightDirection) > 1e-6f
		? glm::normalize(description.lightDirection)
		: glm::fvec3(0.0f, 1.0f, 0.0f);
	const glm::fvec3 up = std::abs(glm::dot(direction, glm::fvec3(0.0f, 1.0f, 0.0f))) > 0.99f
		? glm::fvec3(0.0f, 0.0f, 1.0f)
		: glm::fvec3(0.0f, 1.0f, 0.0f);
	// `lightDirection` points towards the light, so the camera sits on the light side looking back
	// through the centre. Putting it on the opposite side reverses the depth axis and makes a
	// caster between the light and a receiver look like it is behind the receiver.
	// Canonical Lotte depth is `[0, 1]` (`RH_ZO`): the GL backend rewrites clip Z to OpenGL's
	// `[-1, 1]` inside the vertex shader (`GlSpirvShader` fixupClipspace), while the depth
	// attachment hardware and the fragment lookup both use `[0, 1]`. A `glm::ortho` matrix is
	// already `[-1, 1]` and is therefore rewritten twice, making most of the interior compare as
	// shadowed on OpenGL.
	const glm::fvec3 eye = desc.centre + direction * desc.distance;
	viewProjection = glm::orthoRH_ZO(-desc.radius, desc.radius, -desc.radius, desc.radius,
								  desc.nearPlane, desc.farPlane) *
					 glm::lookAt(eye, desc.centre, up);
	configured_ = true;
}

void DirectionalShadowMap::configure(const DirectionalShadowMapDescription& description)
{
	configureCamera(description);
	depth.assign(std::size_t(desc.resolution) * std::size_t(desc.resolution), 1.0f);
}

void DirectionalShadowMap::clear()
{
	std::fill(depth.begin(), depth.end(), 1.0f);
}

void DirectionalShadowMap::setDepth(std::uint32_t x, std::uint32_t y, float normalizedDepth)
{
	if (x >= desc.resolution || y >= desc.resolution) {
		return;
	}
	depth[std::size_t(y) * desc.resolution + x] = std::clamp(normalizedDepth, 0.0f, 1.0f);
}

float DirectionalShadowMap::depthAt(float u, float v) const noexcept
{
	if (depth.empty() || u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f) {
		return 1.0f;
	}
	const std::uint32_t x = std::min<std::uint32_t>(
		static_cast<std::uint32_t>(u * float(desc.resolution)), desc.resolution - 1);
	const std::uint32_t y = std::min<std::uint32_t>(
		static_cast<std::uint32_t>(v * float(desc.resolution)), desc.resolution - 1);
	return depth[std::size_t(y) * desc.resolution + x];
}

glm::fvec4 DirectionalShadowMap::shadowCoordinate(const glm::fvec3& world) const noexcept
{
	const glm::fvec4 clip = viewProjection * glm::fvec4(world, 1.0f);
	if (std::abs(clip.w) < 1e-8f) {
		return glm::fvec4(0.0f, 0.0f, 0.0f, 0.0f);
	}
	const glm::fvec3 ndc = glm::fvec3(clip) / clip.w;
	// `-ZO` projection: ndc.z is already the normalized `[0, 1]` depth the attachment stores.
	return glm::fvec4(ndc.x * 0.5f + 0.5f, ndc.y * 0.5f + 0.5f, ndc.z, clip.w);
}

float DirectionalShadowMap::visibility(const glm::fvec3& world, float nDotL) const noexcept
{
	return visibility(world, nDotL, tier_);
}

float DirectionalShadowMap::visibility(const glm::fvec3& world, float nDotL,
		ShadowQualityTier tier) const noexcept
{
	if (depth.empty()) {
		return 1.0f;
	}
	const glm::fvec4 coordinate = shadowCoordinate(world);
	if (coordinate.w <= 0.0f || coordinate.x < 0.0f || coordinate.x > 1.0f ||
		coordinate.y < 0.0f || coordinate.y > 1.0f || coordinate.z < 0.0f ||
		coordinate.z > 1.0f) {
		return 1.0f;
	}
	// The slope term grows as the light approaches the tangent; the normal term keeps a flat
	// receiver from self-shadowing at the texel grid's resolution.
	const float bias = std::max(desc.normalBias, 0.0f) +
					   std::max(desc.slopeBias, 0.0f) * (1.0f - std::clamp(nDotL, 0.0f, 1.0f));
	const float receiver = coordinate.z - bias;
	const float texel = 1.0f / float(desc.resolution);
	const int grid = std::max<int>(1, int(shadowTierSettings(tier).pcfGridSize));
	if (grid > 2) {
		// Higher tiers trade a wider, uniform PCF footprint for the weighted 2x2 filter; the
		// shader's `cascadeVisibility` loop is the same rectangle of taps around the receiver.
		float lit = 0.0f;
		const int half = (grid - 1) / 2;
		for (int y = -half; y <= half; ++y) {
			for (int x = -half; x <= half; ++x) {
				const float u = std::clamp(coordinate.x + float(x) * texel, 0.0f, 1.0f);
				const float v = std::clamp(coordinate.y + float(y) * texel, 0.0f, 1.0f);
				if (receiver <= depthAt(u, v))
					lit += 1.0f;
			}
		}
		return lit / float(grid * grid);
	}
	// Bilinear-weighted 2x2 PCF: weight the four nearest texels by the receiver's sub-texel
	// position, matching the fragment shader so visibility varies continuously across texel
	// boundaries instead of stepping through the 3x3 nearest grid's discrete taps.
	const float maxIndex = float(desc.resolution) - 1.0f;
	const float positionX = std::clamp(coordinate.x / texel - 0.5f, 0.0f, maxIndex);
	const float positionY = std::clamp(coordinate.y / texel - 0.5f, 0.0f, maxIndex);
	const int baseX = static_cast<int>(std::floor(positionX));
	const int baseY = static_cast<int>(std::floor(positionY));
	const float blendX = positionX - float(baseX);
	const float blendY = positionY - float(baseY);
	float lit = 0.0f;
	for (int y = 0; y < 2; ++y) {
		for (int x = 0; x < 2; ++x) {
			const float sample = depthAt((float(baseX + x) + 0.5f) * texel,
				(float(baseY + y) + 0.5f) * texel);
			const float weightX = x == 0 ? 1.0f - blendX : blendX;
			const float weightY = y == 0 ? 1.0f - blendY : blendY;
			if (receiver <= sample)
				lit += weightX * weightY;
		}
	}
	return lit;
}

float DirectionalShadowMap::visibilityPcss(const glm::fvec3& world, float nDotL,
					   const PcssSettings& settings) const noexcept
{
	if (depth.empty()) return 1.0f;
	const glm::fvec4 coordinate = shadowCoordinate(world);
	if (coordinate.w <= 0.0f || coordinate.x < 0.0f || coordinate.x > 1.0f
	    || coordinate.y < 0.0f || coordinate.y > 1.0f || coordinate.z < 0.0f
	    || coordinate.z > 1.0f) {
		return 1.0f;
	}
	const float bias = std::max(desc.normalBias, 0.0f)
		+ std::max(desc.slopeBias, 0.0f) * (1.0f - std::clamp(nDotL, 0.0f, 1.0f));
	const float receiver = coordinate.z - bias;
	const std::uint32_t samples = std::clamp<std::uint32_t>(settings.samples, 1u, 64u);
	const float searchRadius = std::max(settings.blockerSearchRadius, 0.0f);
	const float maxPenumbra = std::max(settings.maxPenumbra, 0.0f);
	const float lightSize = std::max(settings.lightSize, 0.0f);
	float blockerSum = 0.0f;
	std::uint32_t blockerCount = 0;
	const auto spiralOffset = [samples](std::uint32_t index, float radius) {
		const float angle = float(index) * 2.39996323f;
		const float distance = radius * std::sqrt((float(index) + 0.5f) / float(samples));
		return glm::fvec2(std::cos(angle), std::sin(angle)) * distance;
	};
	for (std::uint32_t i = 0; i < samples; ++i) {
		const glm::fvec2 offset = spiralOffset(i, searchRadius);
		const float sample = depthAt(std::clamp(coordinate.x + offset.x, 0.0f, 1.0f),
					     std::clamp(coordinate.y + offset.y, 0.0f, 1.0f));
		if (sample < receiver) {
			blockerSum += sample;
			++blockerCount;
		}
	}
	if (blockerCount == 0u) return 1.0f;
	const float averageBlocker = blockerSum / float(blockerCount);
	const float penumbra = std::min(maxPenumbra,
		lightSize * std::max(receiver - averageBlocker, 0.0f)
		/ std::max(averageBlocker, 1e-4f));
	float lit = 0.0f;
	for (std::uint32_t i = 0; i < samples; ++i) {
		const glm::fvec2 offset = spiralOffset(i, penumbra);
		const float sample = depthAt(std::clamp(coordinate.x + offset.x, 0.0f, 1.0f),
					     std::clamp(coordinate.y + offset.y, 0.0f, 1.0f));
		if (receiver <= sample) lit += 1.0f;
	}
	return lit / float(samples);
}

float DirectionalShadowMap::visibilityVsm(const glm::fvec3& world, float nDotL,
					  const VsmSettings& settings) const noexcept
{
	if (depth.empty()) return 1.0f;
	const glm::fvec4 coordinate = shadowCoordinate(world);
	if (coordinate.w <= 0.0f || coordinate.x < 0.0f || coordinate.x > 1.0f
	    || coordinate.y < 0.0f || coordinate.y > 1.0f || coordinate.z < 0.0f
	    || coordinate.z > 1.0f) {
		return 1.0f;
	}
	const float bias = std::max(desc.normalBias, 0.0f)
		+ std::max(desc.slopeBias, 0.0f) * (1.0f - std::clamp(nDotL, 0.0f, 1.0f));
	const float receiver = coordinate.z - bias;
	const float texel = 1.0f / float(desc.resolution);
	float sum = 0.0f;
	float squareSum = 0.0f;
	std::uint32_t count = 0;
	for (int y = -1; y <= 1; ++y) {
		for (int x = -1; x <= 1; ++x) {
			const float sample = depthAt(std::clamp(coordinate.x + float(x) * texel, 0.0f, 1.0f),
						     std::clamp(coordinate.y + float(y) * texel, 0.0f, 1.0f));
			sum += sample;
			squareSum += sample * sample;
			++count;
		}
	}
	const float mean = sum / float(count);
	const float variance = std::max(squareSum / float(count) - mean * mean,
					std::max(settings.minVariance, 1e-8f));
	if (receiver <= mean) return 1.0f;
	const float delta = receiver - mean;
	const float pMax = variance / (variance + delta * delta);
	const float bleed = std::clamp(settings.lightBleedReduction, 0.0f, 0.9f);
	const float p = (pMax - bleed) / std::max(1.0f - bleed, 1e-4f);
	return std::clamp(p, 0.0f, 1.0f);
}

void SpotShadowMap::configure(const SpotShadowMapDescription& description)
{
	desc = description;
	desc.resolution = std::max<std::uint16_t>(desc.resolution, 1);
	desc.nearPlane = std::max(desc.nearPlane, 0.001f);
	desc.farPlane = std::max(desc.farPlane, desc.nearPlane + 0.001f);
	const glm::vec3 direction = glm::length(desc.direction) > 1e-6f
		? glm::normalize(desc.direction) : glm::vec3(0.0f, -1.0f, 0.0f);
	const glm::vec3 up = std::abs(glm::dot(direction, glm::vec3(0.0f, 1.0f, 0.0f))) > 0.99f
		? glm::vec3(0.0f, 0.0f, 1.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
	const float halfAngle = std::acos(std::clamp(desc.outerConeCosine, -1.0f, 1.0f));
	const float fov = std::max(2.0f * halfAngle, 0.01f);
	viewProjection = glm::perspectiveRH_ZO(fov, 1.0f, desc.nearPlane, desc.farPlane) *
		glm::lookAt(desc.position, desc.position + direction, up);
	valid_ = true;
}

void SpotShadowMap::applyTo(FrameUniforms& frame, std::uint32_t lightIndex,
		std::uint32_t slot) const noexcept
{
	const glm::fvec4 parameters(valid_ ? 1.0f : 0.0f,
		valid_ ? 1.0f / float(desc.resolution) : 1.0f,
		std::max(desc.normalBias, 0.0f), float(lightIndex));
	if (slot < MaxSpotShadowLights) {
		frame.spotShadowViewProjections[slot] = viewProjection;
		frame.spotShadowArrayParameters[slot] = parameters;
		frame.shadowAtlas.z = float(SpotShadowAtlasColumns);
		frame.shadowQuality.y = float(SpotShadowAtlasRows);
	}
	if (slot == 0u) {
		frame.spotViewProjection = viewProjection;
		frame.spotShadowParameters = parameters;
	}
}

PixelRect spotShadowAtlasTile(std::uint32_t slot, std::uint16_t tileSize) noexcept
{
	if (slot >= MaxSpotShadowLights || tileSize == 0)
		return PixelRect {};
	const std::uint32_t column = slot % SpotShadowAtlasColumns;
	const std::uint32_t row = slot / SpotShadowAtlasColumns;
	const float edge = static_cast<float>(tileSize);
	return PixelRect { static_cast<float>(column) * edge, static_cast<float>(row) * edge,
			   edge, edge };
}

bool SpotShadowArray::configure(std::uint32_t slot, std::uint32_t lightIndex,
		const SpotShadowMapDescription& description)
{
	if (slot >= MaxSpotShadowLights)
		return false;
	maps_[slot].configure(description);
	lightIndices_[slot] = lightIndex;
	valid_[slot] = maps_[slot].isValid();
	return true;
}

const SpotShadowMap* SpotShadowArray::map(std::uint32_t slot) const noexcept
{
	return slot < MaxSpotShadowLights ? &maps_[slot] : nullptr;
}

std::uint32_t SpotShadowArray::lightIndex(std::uint32_t slot) const noexcept
{
	return slot < MaxSpotShadowLights ? lightIndices_[slot] : 0u;
}

bool SpotShadowArray::isValid() const noexcept
{
	for (const bool valid : valid_)
		if (valid)
			return true;
	return false;
}

std::uint32_t SpotShadowArray::count() const noexcept
{
	std::uint32_t total = 0;
	for (const bool valid : valid_)
		total += valid ? 1u : 0u;
	return total;
}

void SpotShadowArray::applyTo(FrameUniforms& frame) const noexcept
{
	for (std::uint32_t slot = 0; slot < MaxSpotShadowLights; ++slot) {
		if (valid_[slot])
			maps_[slot].applyTo(frame, lightIndices_[slot], slot);
	}
}

void PointShadowMap::configure(const PointShadowMapDescription& description)
{
	desc = description;
	desc.resolution = std::max<std::uint16_t>(desc.resolution, 1);
	desc.range = std::max(desc.range, 0.01f);
	desc.nearPlane = std::max(desc.nearPlane, 0.001f);
	const std::array<glm::fvec3, 6> directions {
		glm::fvec3(1.0f, 0.0f, 0.0f), glm::fvec3(-1.0f, 0.0f, 0.0f),
		glm::fvec3(0.0f, 1.0f, 0.0f), glm::fvec3(0.0f, -1.0f, 0.0f),
		glm::fvec3(0.0f, 0.0f, 1.0f), glm::fvec3(0.0f, 0.0f, -1.0f),
	};
	const std::array<glm::fvec3, 6> ups {
		glm::fvec3(0.0f, 1.0f, 0.0f), glm::fvec3(0.0f, 1.0f, 0.0f),
		glm::fvec3(0.0f, 0.0f, -1.0f), glm::fvec3(0.0f, 0.0f, 1.0f),
		glm::fvec3(0.0f, 1.0f, 0.0f), glm::fvec3(0.0f, 1.0f, 0.0f),
	};
	const glm::mat4 projection = glm::perspectiveRH_ZO(
		glm::radians(90.0f), 1.0f, desc.nearPlane, desc.range);
	for (std::size_t face = 0; face < 6; ++face) {
		viewProjections[face] = projection *
			glm::lookAt(desc.position, desc.position + directions[face], ups[face]);
	}
	valid_ = true;
}

PixelRect pointShadowAtlasTile(std::size_t face, std::uint16_t tileSize) noexcept
{
	if (face >= PointShadowFaceCount || tileSize == 0) {
		return PixelRect {};
	}
	// Row-major from the atlas's top-left cell: the forward shader indexes the same cell as
	// `(face % Columns, face / Columns)`.
	const std::size_t column = face % PointShadowAtlasColumns;
	const std::size_t row = face / PointShadowAtlasColumns;
	const float edge = static_cast<float>(tileSize);
	return PixelRect { static_cast<float>(column) * edge, static_cast<float>(row) * edge,
			   edge, edge };
}

PixelRect pointShadowArrayAtlasTile(std::uint32_t lightSlot, std::size_t face,
		std::uint16_t tileSize) noexcept
{
	if (lightSlot >= MaxPointShadowLights || face >= PointShadowFaceCount || tileSize == 0)
		return PixelRect {};
	const std::uint32_t blockColumn = lightSlot % PointShadowArrayLightColumns;
	const std::uint32_t blockRow = lightSlot / PointShadowArrayLightColumns;
	const std::uint32_t faceColumn = static_cast<std::uint32_t>(face) % PointShadowAtlasColumns;
	const std::uint32_t faceRow = static_cast<std::uint32_t>(face) / PointShadowAtlasColumns;
	const std::uint32_t column = blockColumn * PointShadowAtlasColumns + faceColumn;
	const std::uint32_t row = blockRow * PointShadowAtlasRows + faceRow;
	const float edge = static_cast<float>(tileSize);
	return PixelRect { static_cast<float>(column) * edge, static_cast<float>(row) * edge,
			   edge, edge };
}

void PointShadowMap::applyTo(FrameUniforms& frame, std::uint32_t lightIndex,
		std::uint32_t slot) const noexcept
{
	const glm::fvec4 parameters(valid_ ? 1.0f : 0.0f,
		valid_ ? 1.0f / float(desc.resolution) : 1.0f,
		std::max(desc.normalBias, 0.0f), float(lightIndex));
	if (slot < MaxPointShadowLights) {
		frame.pointShadowViewProjections[slot] = viewProjections;
		frame.pointShadowArrayParameters[slot] = parameters;
		frame.shadowAtlas.w = float(PointShadowArrayColumns);
		frame.shadowQuality.z = float(PointShadowArrayRows);
	}
	if (slot == 0u) {
		frame.pointViewProjection = viewProjections;
		frame.pointShadowParameters = parameters;
	}
}

bool PointShadowArray::configure(std::uint32_t slot, std::uint32_t lightIndex,
		const PointShadowMapDescription& description)
{
	if (slot >= MaxPointShadowLights)
		return false;
	maps_[slot].configure(description);
	lightIndices_[slot] = lightIndex;
	valid_[slot] = maps_[slot].isValid();
	return true;
}

const PointShadowMap* PointShadowArray::map(std::uint32_t slot) const noexcept
{
	return slot < MaxPointShadowLights ? &maps_[slot] : nullptr;
}

std::uint32_t PointShadowArray::lightIndex(std::uint32_t slot) const noexcept
{
	return slot < MaxPointShadowLights ? lightIndices_[slot] : 0u;
}

bool PointShadowArray::isValid() const noexcept
{
	for (const bool valid : valid_)
		if (valid)
			return true;
	return false;
}

std::uint32_t PointShadowArray::count() const noexcept
{
	std::uint32_t total = 0;
	for (const bool valid : valid_)
		total += valid ? 1u : 0u;
	return total;
}

void PointShadowArray::applyTo(FrameUniforms& frame) const noexcept
{
	for (std::uint32_t slot = 0; slot < MaxPointShadowLights; ++slot) {
		if (valid_[slot])
			maps_[slot].applyTo(frame, lightIndices_[slot], slot);
	}
}

bool shadowFrustumIntersectsBounds(const glm::mat4& lightViewProjection,
		std::span<const Elv::Util::Aabb> bounds, Elv::Util::ClipDepthRange depthRange) noexcept
{
	if (bounds.empty())
		return false;
	const Elv::Util::Frustum frustum =
		Elv::Util::Frustum::fromViewProjection(lightViewProjection, depthRange);
	for (const Elv::Util::Aabb& bound : bounds) {
		if (!bound.isEmpty()
			&& frustum.classify(bound) != Elv::Util::Visibility::Outside)
			return true;
	}
	return false;
}

bool spotShadowIntersectsBounds(const SpotShadowMap& map,
		std::span<const Elv::Util::Aabb> bounds) noexcept
{
	if (!map.isValid())
		return false;
	return shadowFrustumIntersectsBounds(map.lightViewProjection(), bounds);
}

std::uint32_t cullPointShadowFaces(const PointShadowMap& map,
		std::span<const Elv::Util::Aabb> bounds) noexcept
{
	if (!map.isValid())
		return 0u;
	std::uint32_t mask = 0u;
	for (std::size_t face = 0; face < PointShadowFaceCount; ++face) {
		if (shadowFrustumIntersectsBounds(map.viewProjection(face), bounds))
			mask |= (1u << face);
	}
	return mask;
}

void DirectionalShadowMap::applyTo(FrameUniforms& frame) const noexcept
{
	applyTo(frame, 0u);
}

void DirectionalShadowMap::applyTo(FrameUniforms& frame, std::uint32_t cascade) const noexcept
{
	if (cascade == 1u) {
		frame.lightViewProjection1 = viewProjection;
	} else if (cascade == 2u) {
		frame.lightViewProjection2 = viewProjection;
	} else {
		frame.lightViewProjection = viewProjection;
	}
	// `x` is the enable flag the fragment shader tests: a map that was never configured is not a
	// lookup, and the shader would otherwise divide by a resolution of zero. Use `configured_`
	// rather than `!depth.empty()` because GPU-only callers use `configureCamera()` with no CPU
	// depth buffer.
	const bool enabled = configured_;
	frame.shadowParameters = glm::fvec4(
		enabled ? 1.0f : 0.0f, enabled ? 1.0f / float(desc.resolution) : 1.0f,
		std::max(desc.normalBias, 0.0f), std::max(desc.slopeBias, 0.0f));
	frame.shadowQuality.x = float(shadowTierSettings(tier_).pcfGridSize);
	frame.shadowQuality.w = float(filterMode_);
	switch (filterMode_) {
	case ShadowFilterMode::Pcss:
		frame.shadowFilterParameters = glm::fvec4(pcss_.lightSize, pcss_.blockerSearchRadius,
			float(pcss_.samples), pcss_.maxPenumbra);
		break;
	case ShadowFilterMode::Vsm:
		frame.shadowFilterParameters = glm::fvec4(vsm_.minVariance,
			vsm_.lightBleedReduction, 0.0f, 0.0f);
		break;
	case ShadowFilterMode::Pcf:
		frame.shadowFilterParameters = glm::fvec4(0.0f);
		break;
	}
}

struct ShadowPass::Layout {
	std::vector<Kld::ShaderBinaryDescriptor> binaries;
	Kld::VertexDescriptor vertexInput {};
	Kld::UniformBufferBindingLayout uniformBuffers[3] {
		Kld::UniformBufferBindingLayout { 0, static_cast<std::uint32_t>(sizeof(ShadowPass::ShadowUniforms)),
										  Kld::ShaderStage::Vertex },
		Kld::UniformBufferBindingLayout { 4, static_cast<std::uint32_t>(sizeof(ObjectUniforms)),
										  Kld::ShaderStage::Vertex },
		Kld::UniformBufferBindingLayout { 5, static_cast<std::uint32_t>(sizeof(MorphUniforms)),
										  Kld::ShaderStage::Vertex }
	};
	Kld::StorageBufferBindingLayout palette {
		0, static_cast<std::uint32_t>(sizeof(glm::mat4)), Kld::StorageAccess::ReadOnly,
		Kld::ShaderStage::Vertex
	};
	/// @brief The per-instance records (`Gfx::instanceTexels`): `InstanceTexels` `float4`s per
	///        record, read by the vertex stage at `SV_InstanceID` (`instance_common.hlsl`). The
	///        declared range is one record; the bind uses the uploaded buffer's full byte size.
	Kld::StorageBufferBindingLayout instances {
		1, static_cast<std::uint32_t>(sizeof(glm::fvec4) * InstanceTexels),
		Kld::StorageAccess::ReadOnly, Kld::ShaderStage::Vertex
	};
	Kld::StorageBufferBindingLayout morph {
		6, static_cast<std::uint32_t>(sizeof(glm::fvec4)),
		Kld::StorageAccess::ReadOnly, Kld::ShaderStage::Vertex
	};
	Kld::StorageBufferBindingLayout storageBuffers[3] {};
	/// @brief The palette texture fallback (`skin_common.hlsl`): vertex stage, declared only
	///        by a pass created with `SkinPaletteBinding::Texture`.
	Kld::SampledTextureBindingLayout paletteTexture {
		SkinPaletteTextureSlot, Kld::TextureBindingType::Texture2D, 1, Kld::ShaderStage::Vertex
	};
	Kld::PipelineBindingLayout binding {};
};

ShadowPass::ShadowPass() = default;
ShadowPass::~ShadowPass() = default;
ShadowPass::ShadowPass(ShadowPass&&) noexcept = default;
ShadowPass& ShadowPass::operator=(ShadowPass&&) noexcept = default;

ShadowPass ShadowPass::create(ResourceFactory& factory, const Pipeline& pipeline, bool skinned,
			      GraphicsPipelineCache* cache)
{
	return build(factory, pipeline, skinned, SkinPaletteForm::Matrix,
				 SkinPaletteBinding::StorageBuffer, false, false, cache);
}

ShadowPass ShadowPass::createInstanced(ResourceFactory& factory, const Pipeline& pipeline,
			      GraphicsPipelineCache* cache)
{
	return build(factory, pipeline, false, SkinPaletteForm::Matrix,
				 SkinPaletteBinding::StorageBuffer, true, false, cache);
}

ShadowPass ShadowPass::createMorphed(ResourceFactory& factory, const Pipeline& pipeline,
		bool skinned, GraphicsPipelineCache* cache)
{
	return build(factory, pipeline, skinned, SkinPaletteForm::Matrix,
				 SkinPaletteBinding::StorageBuffer, false, true, cache);
}

ShadowPass ShadowPass::createSkinned(ResourceFactory& factory, const Pipeline& pipeline,
		SkinPaletteForm form, SkinPaletteBinding binding, GraphicsPipelineCache* cache)
{
	return build(factory, pipeline, true, form, binding, false, false, cache);
}

ShadowPass ShadowPass::createMorphedSkinned(ResourceFactory& factory,
		const Pipeline& pipeline, SkinPaletteForm form, SkinPaletteBinding binding,
		GraphicsPipelineCache* cache)
{
	return build(factory, pipeline, true, form, binding, false, true, cache);
}

ShadowPass ShadowPass::createInstancedSkinned(ResourceFactory& factory,
		const Pipeline& pipeline, SkinPaletteForm form, SkinPaletteBinding binding,
		GraphicsPipelineCache* cache)
{
	return build(factory, pipeline, true, form, binding, true, false, cache);
}

ShadowPass ShadowPass::build(ResourceFactory& factory, const Pipeline& pipeline, bool skinned,
			SkinPaletteForm paletteForm, SkinPaletteBinding paletteBinding,
			bool instanced, bool morphing, GraphicsPipelineCache* cache)
{
	if (pipeline.shaderBinaries().empty()) {
		throw std::invalid_argument("ShadowPass: the pipeline has no shader binary");
	}
	ShadowPass pass;
	pass.factory_ = &factory;
	pass.pipeline_ = pipeline;
	pass.skinning_ = skinned;
	pass.paletteForm_ = paletteForm;
	pass.paletteBinding_ = paletteBinding;
	pass.instanced_ = instanced;
	pass.morphing_ = morphing;

	auto layout = std::make_shared<Layout>();
	layout->binaries = pass.pipeline_.shaderDescriptors();
	layout->vertexInput = pass.pipeline_.vertexInput();
	layout->binding.uniformBuffers = layout->uniformBuffers;
	layout->binding.uniformBufferCount = morphing ? 3u : 2u;
	std::uint32_t storageCount = 0;
	// A texture-binding skinned pass reads its palette from the sampled image and declares no
	// palette storage buffer at all - the whole point of the fallback is a device without one.
	if (skinned && paletteBinding == SkinPaletteBinding::StorageBuffer)
		layout->storageBuffers[storageCount++] = layout->palette;
	if (instanced)
		layout->storageBuffers[storageCount++] = layout->instances;
	if (morphing)
		layout->storageBuffers[storageCount++] = layout->morph;
	if (storageCount > 0) {
		layout->binding.storageBuffers = layout->storageBuffers;
		layout->binding.storageBufferCount = storageCount;
	}
	if (skinned && paletteBinding == SkinPaletteBinding::Texture) {
		layout->binding.sampledTextures = &layout->paletteTexture;
		layout->binding.sampledTextureCount = 1u;
	}
	factory.retain(layout);
	if (cache != nullptr) {
		pass.cachedPipeline_ = cache->acquire(factory, "LotteShadowPass", pass.pipeline_,
						      &layout->binding, 0, skinned);
	} else {
		pass.pipelineHandle_ = factory.createPipeline("LotteShadowPass", layout->binaries.data(),
			static_cast<std::uint32_t>(layout->binaries.size()), &layout->vertexInput,
			&layout->binding);
	}
	if (skinned && paletteBinding == SkinPaletteBinding::StorageBuffer) {
		pass.paletteFallback_ = factory.createBuffer(
			static_cast<std::uint32_t>(sizeof(glm::mat4)), Kld::BUFFER_USAGE_STORAGE);
	}
	pass.uploadObject(ObjectUniforms {});
	if (morphing) {
		pass.morphFallback_ = factory.createBuffer(
			static_cast<std::uint32_t>(sizeof(glm::fvec4)), Kld::BUFFER_USAGE_STORAGE);
		pass.uploadMorphUniforms(MorphUniforms {});
	}
	return pass;
}

void ShadowPass::setObjectUniforms(const ObjectUniforms& object)
{
	uploadObject(object);
}

void ShadowPass::setMorphTargets(const UploadedMorphTargets* targets, std::uint32_t vertexBase)
{
	if (!morphing_)
		return;
	if (targets == nullptr || !targets->isValid()) {
		morphBuffer_ = 0;
		morphBytes_ = 0;
		uploadMorphUniforms(MorphUniforms {});
		return;
	}
	morphBuffer_ = targets->handle();
	morphBytes_ = targets->byteSize();
	uploadMorphUniforms(targets->uniforms(vertexBase));
}

void ShadowPass::uploadMorphUniforms(const MorphUniforms& morph)
{
	if (hasMorph_ && std::memcmp(&morph, &lastMorph_, sizeof(MorphUniforms)) == 0)
		return;
	morphUniformData_ = std::make_shared<MorphUniforms>(morph);
	morphUniformBuffer_ = factory_->createBuffer(
		static_cast<std::uint32_t>(sizeof(MorphUniforms)),
		Kld::BUFFER_USAGE_UNIFORM, morphUniformData_.get(), morphUniformData_);
	lastMorph_ = morph;
	hasMorph_ = true;
}

void ShadowPass::uploadObject(const ObjectUniforms& object)
{
	if (hasObject_
	    && std::memcmp(&object, &lastObject_, sizeof(ObjectUniforms)) == 0)
		return;
	objectData_ = std::make_shared<ObjectUniforms>(object);
	objectBuffer_ = factory_->createBuffer(
		static_cast<std::uint32_t>(sizeof(ObjectUniforms)),
		Kld::BUFFER_USAGE_UNIFORM, objectData_.get(), objectData_);
	lastObject_ = object;
	hasObject_ = true;
}

void ShadowPass::record(const RenderTarget& target, const glm::mat4& lightViewProjection,
						const MeshView& mesh, const MeshDrawRange& range,
						const RenderPassOptions& options)
{
	recordInternal(target, lightViewProjection, mesh, range, nullptr, nullptr, options);
}

void ShadowPass::record(const RenderTarget& target, const glm::mat4& lightViewProjection,
						const MeshView& mesh, const MeshDrawRange& range,
						UploadedSkinPalette& palette, const RenderPassOptions& options)
{
	recordInternal(target, lightViewProjection, mesh, range, &palette, nullptr, options);
}

void ShadowPass::record(const RenderTarget& target, const glm::mat4& lightViewProjection,
						const MeshView& mesh, const MeshDrawRange& range,
						UploadedSkinPaletteTexture& palette, const RenderPassOptions& options)
{
	recordInternal(target, lightViewProjection, mesh, range, nullptr, &palette, options);
}

void ShadowPass::record(const RenderTarget& target, const glm::mat4& lightViewProjection,
						const MeshView& mesh, const MeshDrawRange& range,
						const InstanceBuffer& instances, const RenderPassOptions& options)
{
	recordInternal(target, lightViewProjection, mesh, range, nullptr, nullptr, options,
				   nullptr, &instances);
}

void ShadowPass::record(const RenderTarget& target, const glm::mat4& lightViewProjection,
						const MeshView& mesh, const MeshDrawRange& range,
						UploadedSkinPalette& palette, const InstanceBuffer& instances,
						const RenderPassOptions& options)
{
	recordInternal(target, lightViewProjection, mesh, range, &palette, nullptr, options,
				   nullptr, &instances);
}

void ShadowPass::record(const RenderTarget& target, const PixelRect& tile,
						const glm::mat4& lightViewProjection, const MeshView& mesh,
						const MeshDrawRange& range, const RenderPassOptions& options)
{
	recordInternal(target, lightViewProjection, mesh, range, nullptr, nullptr, options,
				   &tile);
}

void ShadowPass::record(const RenderTarget& target, const PixelRect& tile,
						const glm::mat4& lightViewProjection, const MeshView& mesh,
						const MeshDrawRange& range, const InstanceBuffer& instances,
						const RenderPassOptions& options)
{
	recordInternal(target, lightViewProjection, mesh, range, nullptr, nullptr, options,
				   &tile, &instances);
}

void ShadowPass::recordInternal(const RenderTarget& target, const glm::mat4& lightViewProjection,
						const MeshView& mesh, const MeshDrawRange& range,
						UploadedSkinPalette* palette, UploadedSkinPaletteTexture* paletteTexture,
						const RenderPassOptions& options,
						const PixelRect* tile, const InstanceBuffer* instances)
{
	if (!isValid() || factory_ == nullptr) {
		throw std::logic_error("ShadowPass: the pass is invalid");
	}
	if (palette != nullptr && !skinning_) {
		throw std::logic_error("ShadowPass: the pipeline was not created for skinning");
	}
	if (palette != nullptr && paletteBinding_ != SkinPaletteBinding::StorageBuffer) {
		throw std::logic_error("ShadowPass: the palette is a storage buffer but the pass "
								 "reads a palette texture");
	}
	if (palette != nullptr && palette->form() != paletteForm_) {
		throw std::logic_error("ShadowPass: the palette's form is not the one the pipeline "
								 "declares");
	}
	if (palette != nullptr && !palette->isValid()) {
		throw std::logic_error("ShadowPass: the skin palette has no storage buffer");
	}
	if (paletteTexture != nullptr && !skinning_) {
		throw std::logic_error("ShadowPass: the pipeline was not created for skinning");
	}
	if (paletteTexture != nullptr && paletteBinding_ != SkinPaletteBinding::Texture) {
		throw std::logic_error("ShadowPass: the palette is a texture but the pass reads a "
								 "palette storage buffer");
	}
	if (paletteTexture != nullptr && paletteTexture->form() != paletteForm_) {
		throw std::logic_error("ShadowPass: the palette's form is not the one the pipeline "
								 "declares");
	}
	if (paletteTexture != nullptr && !paletteTexture->isValid()) {
		throw std::logic_error("ShadowPass: the skin palette has no texture");
	}
	if (instances != nullptr && !instanced_) {
		throw std::logic_error("ShadowPass: the pipeline was not created for instancing");
	}
	if (instanced_ && instances == nullptr) {
		throw std::logic_error("ShadowPass: the instanced pipeline has no instance buffer");
	}
	if (instances != nullptr && !instances->isValid()) {
		throw std::logic_error("ShadowPass: the instance buffer has no storage buffer");
	}
	if (instances != nullptr && range.instanceCount > instances->count()) {
		throw std::logic_error("ShadowPass: the draw asks for more instances than were uploaded");
	}
	if (!mesh.isValid() || range.indexCount == 0
		|| (instances != nullptr && range.instanceCount == 0)) {
		return;
	}
	if (target.depthImage().id() == 0) {
		throw std::invalid_argument("ShadowPass: the target has no depth attachment");
	}
	CommandBuffer& commands = factory_->commands();
	if (!hasUniform_ || lastViewProjection_ != lightViewProjection
		|| lastWorldOrigin_ != worldOrigin_) {
		uniformData_ = std::make_shared<ShadowUniforms>();
		uniformData_->lightViewProjection = lightViewProjection;
		uniformData_->worldOrigin = glm::fvec4(worldOrigin_, 0.0f);
		uniformBuffer_ = factory_->createBuffer(
			static_cast<std::uint32_t>(sizeof(ShadowUniforms)),
			Kld::BUFFER_USAGE_UNIFORM, uniformData_.get(), uniformData_);
		lastViewProjection_ = lightViewProjection;
		lastWorldOrigin_ = worldOrigin_;
		hasUniform_ = true;
	}
	if (palette != nullptr) {
		palette->recordUpdate(commands);
	}
	if (paletteTexture != nullptr) {
		paletteTexture->recordUpdate(commands);
	}

	RenderPassScope pass = target.beginPass(commands, options);
	const float height = static_cast<float>(target.height());
	const PixelRect pixels = tile != nullptr
		? *tile
		: PixelRect { 0.0f, 0.0f, static_cast<float>(target.width()), height };
	const PixelRect viewport = factory_->conventions().halRect(pixels, height);
	KldOopDetail::setViewport(commands, viewport.x, viewport.y, viewport.width, viewport.height,
							  0.0f, 1.0f);
	// `beginPass` resets the scissor to the whole target; when the draw is a tile of an atlas the
	// scissor has to match the viewport, or a caster would spill into the neighbouring faces.
	KldOopDetail::setScissor(commands, static_cast<std::int32_t>(std::lround(viewport.x)),
				 static_cast<std::int32_t>(std::lround(viewport.y)),
				 static_cast<std::uint32_t>(std::lround(viewport.width)),
				 static_cast<std::uint32_t>(std::lround(viewport.height)));
	commands.push({ Kld::Opcode::BindPipeline, { .opBindPipeline = { pipeline() } } });
	Lotte::Gfx::recordBind(commands, mesh);
	commands.push({ Kld::Opcode::BindUniformBuffer,
					{ .opBindUniformBuffer = { 0, uniformBuffer_.id(), 0,
											   static_cast<std::uint32_t>(
												   sizeof(ShadowUniforms)) } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
					{ .opBindUniformBuffer = { 4, objectBuffer_.id(), 0,
											static_cast<std::uint32_t>(
												sizeof(ObjectUniforms)) } } });
	if (morphing_) {
		commands.push({ Kld::Opcode::BindUniformBuffer,
			{ .opBindUniformBuffer = { 5, morphUniformBuffer_.id(), 0,
				static_cast<std::uint32_t>(sizeof(MorphUniforms)) } } });
	}
	if (skinning_ && paletteBinding_ == SkinPaletteBinding::StorageBuffer) {
		const Kld::HandleId paletteBuffer = palette != nullptr
			? palette->bufferHandle() : paletteFallback_.id();
		const std::uint32_t paletteBytes = palette != nullptr
			? palette->sizeBytes() : static_cast<std::uint32_t>(sizeof(glm::mat4));
		commands.push({ Kld::Opcode::BindStorageBuffer,
						{ .opBindStorageBuffer = { 0, paletteBuffer, 0, paletteBytes,
												   Kld::StorageAccess::ReadOnly } } });
	}
	if (paletteTexture != nullptr) {
		commands.push({ Kld::Opcode::BindTexture,
			{ .opBindTexture = { SkinPaletteTextureSlot, paletteTexture->textureHandle(),
								 Kld::TextureBindingType::Texture2D } } });
	}
	if (instanced_) {
		// Slot 1 of set 3, the same binding the instanced forward pipeline declares; the bind
		// carries the uploaded buffer's full byte size.
		instances->recordBind(commands, 1);
	}
	if (morphing_) {
		const Kld::HandleId buffer = morphBuffer_ != 0 ? morphBuffer_ : morphFallback_.id();
		const std::uint32_t bytes = morphBuffer_ != 0 ? morphBytes_
			: static_cast<std::uint32_t>(sizeof(glm::fvec4));
		commands.push({ Kld::Opcode::BindStorageBuffer,
			{ .opBindStorageBuffer = { 6, buffer, 0, bytes, Kld::StorageAccess::ReadOnly } } });
	}
	if (instanced_) {
		// `recordDrawInstanced` takes the count from `range.instanceCount`, validated above.
		Lotte::Gfx::recordDrawInstanced(commands, mesh, range, 0);
	} else {
		Lotte::Gfx::recordDraw(commands, mesh, range);
	}
}

void ShadowPass::recordBatch(const RenderTarget& target, std::span<const BatchTile> tiles,
							 const RenderPassOptions& options)
{
	if (!isValid() || factory_ == nullptr) {
		throw std::logic_error("ShadowPass: the pass is invalid");
	}
	if (target.depthImage().id() == 0) {
		throw std::invalid_argument("ShadowPass: the target has no depth attachment");
	}
	CommandBuffer& commands = factory_->commands();

	std::size_t activeTiles = 0u;
	std::size_t totalDraws = 0u;
	for (const BatchTile& tile : tiles) {
		bool hasDrawable = false;
		for (const BatchDraw& draw : tile.draws) {
			if (!draw.mesh.isValid() || draw.range.indexCount == 0u
				|| (instanced_ && (draw.instances == nullptr || !draw.instances->isValid()
								   || draw.range.instanceCount == 0u))) {
				continue;
			}
			hasDrawable = true;
			++totalDraws;
		}
		if (hasDrawable) {
			++activeTiles;
		}
	}
	if (activeTiles == 0u) {
		if (options.clearColor || options.clearDepth) {
			RenderPassScope clearOnly = target.beginPass(commands, options);
			(void)clearOnly;
		}
		return;
	}

	// Ensure default object uniform buffer exists before opening the render pass.
	if (!hasObject_) {
		uploadObject(ObjectUniforms {});
	}

	// Advance the uniform slab ring so back-to-back batches never overwrite in-flight reads.
	const std::size_t ringSlot = batchRingSlot_;
	batchRingSlot_ = (batchRingSlot_ + 1u) % kBatchRingSize;
	Buffer& batchUniformBuffer = batchUniformBuffers_[ringSlot];
	std::uint32_t& batchUniformCapacity = batchUniformCapacities_[ringSlot];
	auto& batchUniformStaging = batchUniformStaging_[ringSlot];
	Buffer& batchMorphUniformBuffer = batchMorphUniformBuffers_[ringSlot];
	std::uint32_t& batchMorphUniformCapacity = batchMorphUniformCapacities_[ringSlot];
	auto& batchMorphStaging = batchMorphStaging_[ringSlot];
	const auto acquireStaging = [](std::shared_ptr<std::vector<std::byte>>& slot, std::uint32_t bytes) {
		if (!slot || slot.use_count() > 1) {
			slot = std::make_shared<std::vector<std::byte>>(bytes, std::byte{ 0 });
		} else if (slot->size() < bytes) {
			slot->resize(bytes, std::byte{ 0 });
		}
		return slot;
	};

	// 256-byte stride satisfies D3D12 / Vulkan minUniformBufferOffsetAlignment across GPUs.
	constexpr std::uint32_t kUniformStride = 256u;
	const std::uint32_t tileBufferBytes = static_cast<std::uint32_t>(tiles.size()) * kUniformStride;
	auto tileData = acquireStaging(batchUniformStaging, tileBufferBytes);
	for (std::size_t i = 0u; i < tiles.size(); ++i) {
		ShadowUniforms u {};
		u.lightViewProjection = tiles[i].lightViewProjection;
		u.worldOrigin = glm::fvec4(worldOrigin_, 0.0f);
		std::memcpy(tileData->data() + i * kUniformStride, &u, sizeof(u));
	}
	if (batchUniformBuffer.id() == 0u || batchUniformCapacity < tileBufferBytes) {
		std::uint32_t newCap = std::max<std::uint32_t>(batchUniformCapacity * 2u, kUniformStride * 8u);
		while (newCap < tileBufferBytes) {
			newCap *= 2u;
		}
		batchUniformBuffer = factory_->createBuffer(newCap, Kld::BUFFER_USAGE_UNIFORM);
		batchUniformCapacity = newCap;
	}
	factory_->retain(tileData);
	commands.push({ Kld::Opcode::UpdateBufferObject,
		{ .opUpdateBufferObject = { batchUniformBuffer.id(), 0u, tileBufferBytes,
									tileData->data() } } });

	// Pre-pack morph uniforms and update morph weight buffers before opening the pass.
	scratchMorphOffsets_.clear();
	if (morphing_) {
		if (scratchMorphOffsets_.capacity() < totalDraws) {
			scratchMorphOffsets_.reserve(totalDraws);
		}
		scratchUniqueMorphs_.clear();
		if (scratchUniqueMorphs_.capacity() < 16u) {
			scratchUniqueMorphs_.reserve(16u);
		}
		auto addMorphUniform = [&](const MorphUniforms& m) -> std::uint32_t {
			if (!scratchUniqueMorphs_.empty()
				&& std::memcmp(&scratchUniqueMorphs_.back(), &m, sizeof(MorphUniforms)) == 0) {
				return static_cast<std::uint32_t>(scratchUniqueMorphs_.size() - 1u) * kUniformStride;
			}
			const std::uint32_t offset = static_cast<std::uint32_t>(scratchUniqueMorphs_.size()) * kUniformStride;
			scratchUniqueMorphs_.push_back(m);
			return offset;
		};
		for (const BatchTile& tile : tiles) {
			for (const BatchDraw& draw : tile.draws) {
				if (!draw.mesh.isValid() || draw.range.indexCount == 0u
					|| (instanced_ && (draw.instances == nullptr || !draw.instances->isValid()
									   || draw.range.instanceCount == 0u))) {
					continue;
				}
				MorphUniforms m {};
				if (draw.morph != nullptr && draw.morph->isValid()) {
					if (draw.morphSet != nullptr) {
						draw.morph->recordUpdateWeights(commands, *draw.morphSet);
					}
					m = draw.morph->uniforms(draw.morphVertexBase);
				}
				scratchMorphOffsets_.push_back(addMorphUniform(m));
			}
		}
		const std::uint32_t morphBytes = static_cast<std::uint32_t>(scratchUniqueMorphs_.size()) * kUniformStride;
		auto morphData = acquireStaging(batchMorphStaging, morphBytes);
		for (std::size_t i = 0u; i < scratchUniqueMorphs_.size(); ++i) {
			std::memcpy(morphData->data() + i * kUniformStride, &scratchUniqueMorphs_[i], sizeof(MorphUniforms));
		}
		if (batchMorphUniformBuffer.id() == 0u || batchMorphUniformCapacity < morphBytes) {
			std::uint32_t newCap = std::max<std::uint32_t>(batchMorphUniformCapacity * 2u, kUniformStride * 16u);
			while (newCap < morphBytes) {
				newCap *= 2u;
			}
			batchMorphUniformBuffer = factory_->createBuffer(newCap, Kld::BUFFER_USAGE_UNIFORM);
			batchMorphUniformCapacity = newCap;
		}
		factory_->retain(morphData);
		commands.push({ Kld::Opcode::UpdateBufferObject,
			{ .opUpdateBufferObject = { batchMorphUniformBuffer.id(), 0u, morphBytes,
										morphData->data() } } });
	}

	RenderPassScope pass = target.beginPass(commands, options);
	const float targetHeight = static_cast<float>(target.height());

	commands.push({ Kld::Opcode::BindPipeline, { .opBindPipeline = { pipeline() } } });
	commands.push({ Kld::Opcode::BindUniformBuffer,
					{ .opBindUniformBuffer = { 4u, objectBuffer_.id(), 0u,
											   static_cast<std::uint32_t>(sizeof(ObjectUniforms)) } } });
	if (skinning_ && paletteBinding_ == SkinPaletteBinding::StorageBuffer) {
		commands.push({ Kld::Opcode::BindStorageBuffer,
						{ .opBindStorageBuffer = { 0u, paletteFallback_.id(), 0u,
												   static_cast<std::uint32_t>(sizeof(glm::mat4)),
												   Kld::StorageAccess::ReadOnly } } });
	}

	bool hasMesh = false;
	MeshView lastMesh {};
	std::optional<Kld::CullMode> lastCull;
	Kld::FrontFace lastFrontFace = Kld::FrontFace::CounterClockwise;
	std::optional<Kld::CompareOp> lastDepthCompare;
	Kld::HandleId lastInstances = 0u;
	std::uint32_t lastMorphOffset = std::numeric_limits<std::uint32_t>::max();
	Kld::HandleId lastMorphBuffer = 0u;
	std::size_t morphCursor = 0u;

	for (std::size_t tileIndex = 0u; tileIndex < tiles.size(); ++tileIndex) {
		const BatchTile& tile = tiles[tileIndex];
		bool tileConfigured = false;
		for (const BatchDraw& draw : tile.draws) {
			if (!draw.mesh.isValid() || draw.range.indexCount == 0u
				|| (instanced_ && (draw.instances == nullptr || !draw.instances->isValid()
								   || draw.range.instanceCount == 0u))) {
				continue;
			}
			if (!tileConfigured) {
				const PixelRect viewport = factory_->conventions().halRect(tile.tile, targetHeight);
				KldOopDetail::setViewport(commands, viewport.x, viewport.y, viewport.width,
										  viewport.height, 0.0f, 1.0f);
				KldOopDetail::setScissor(commands,
										 static_cast<std::int32_t>(std::lround(viewport.x)),
										 static_cast<std::int32_t>(std::lround(viewport.y)),
										 static_cast<std::uint32_t>(std::lround(viewport.width)),
										 static_cast<std::uint32_t>(std::lround(viewport.height)));
				commands.push({ Kld::Opcode::BindUniformBuffer,
								{ .opBindUniformBuffer = { 0u, batchUniformBuffer.id(),
														   static_cast<std::uint32_t>(tileIndex) * kUniformStride,
														   static_cast<std::uint32_t>(sizeof(ShadowUniforms)) } } });
				tileConfigured = true;
			}
			if (draw.cullMode.has_value()
				&& (!lastCull.has_value() || *lastCull != *draw.cullMode
					|| lastFrontFace != draw.frontFace)) {
				Kld::OpSetRasterizerState raster {};
				raster.cullMode = *draw.cullMode;
				raster.frontFace = draw.frontFace;
				raster.polygonMode = Kld::PolygonMode::Fill;
				commands.push({ Kld::Opcode::SetRasterizerState,
								{ .opSetRasterizerState = raster } });
				lastCull = *draw.cullMode;
				lastFrontFace = draw.frontFace;
			}
			if (draw.depthCompare.has_value()
				&& (!lastDepthCompare.has_value() || *lastDepthCompare != *draw.depthCompare)) {
				Kld::OpSetDepthStencilState depth {};
				depth.depthTestEnabled = true;
				depth.depthWriteEnabled = true;
				depth.depthCompare = *draw.depthCompare;
				depth.stencilTestEnabled = false;
				commands.push({ Kld::Opcode::SetDepthStencilState,
								{ .opSetDepthStencilState = depth } });
				lastDepthCompare = *draw.depthCompare;
			}
			if (!hasMesh
				|| lastMesh.vertexBuffer != draw.mesh.vertexBuffer
				|| lastMesh.indexBuffer != draw.mesh.indexBuffer
				|| lastMesh.layout != draw.mesh.layout
				|| lastMesh.indexType != draw.mesh.indexType) {
				Lotte::Gfx::recordBind(commands, draw.mesh);
				lastMesh = draw.mesh;
				hasMesh = true;
			}
			if (instanced_) {
				if (lastInstances != draw.instances->handle()) {
					draw.instances->recordBind(commands, 1u);
					lastInstances = draw.instances->handle();
				}
			}
			if (morphing_) {
				const std::uint32_t mOffset = scratchMorphOffsets_[morphCursor++];
				if (mOffset != lastMorphOffset) {
					commands.push({ Kld::Opcode::BindUniformBuffer,
									{ .opBindUniformBuffer = { 5u, batchMorphUniformBuffer.id(),
															   mOffset,
															   static_cast<std::uint32_t>(sizeof(MorphUniforms)) } } });
					lastMorphOffset = mOffset;
				}
				const Kld::HandleId mBuf = (draw.morph != nullptr && draw.morph->isValid())
					? draw.morph->handle() : morphFallback_.id();
				const std::uint32_t mBytes = (draw.morph != nullptr && draw.morph->isValid())
					? draw.morph->byteSize() : static_cast<std::uint32_t>(sizeof(glm::fvec4));
				if (mBuf != lastMorphBuffer) {
					commands.push({ Kld::Opcode::BindStorageBuffer,
									{ .opBindStorageBuffer = { 6u, mBuf, 0u, mBytes,
															   Kld::StorageAccess::ReadOnly } } });
					lastMorphBuffer = mBuf;
				}
			}
			if (instanced_) {
				Lotte::Gfx::recordDrawInstanced(commands, draw.mesh, draw.range, 0u);
			} else {
				Lotte::Gfx::recordDraw(commands, draw.mesh, draw.range);
			}
		}
	}
}

} // namespace Gfx
} // namespace Lotte
