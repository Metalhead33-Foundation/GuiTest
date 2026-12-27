#ifndef LTESCREENSPACEDISPLACEMENT_HPP
#define LTESCREENSPACEDISPLACEMENT_HPP
/**
 * @file LteScreenSpaceDisplacement.hpp
 * @brief Screen Space Displacement (SSD) compute pass and CPU reference helpers.
 *
 * Unlike per-material Parallax Occlusion Mapping / SPOM (which can only carve inward inside a
 * triangle's UV bounds), Screen Space Displacement runs over the resolved G-buffer (HDR colour,
 * depth, geometric normal, ambient), raymarches along the projected geometric normal, extrudes
 * foreground silhouettes outward over sky or farther background, and writes a displaced depth
 * buffer (`R32F`) so downstream SSAO, fog, DOF, and occlusion see the displaced geometry.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteClipSpaceConventions.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <optional>

namespace Lotte {
namespace Gfx {

/** @brief Tuning parameters for @ref ScreenSpaceDisplacementPass. */
struct ScreenSpaceDisplacementSettings {
	/** @brief Enables the optional `ssd` stage in @ref HdrChain. */
	bool enabled = false;
	/** @brief Maximum displacement amplitude along the geometric normal, in world units. */
	float scale = 0.015f;
	/** @brief Interior raymarch steps, clamped to `4..32`. */
	std::uint32_t steps = 16u;
	/** @brief Hard cap on screen-space displacement vector length, in pixels. */
	float maxScreenPixels = 8.0f;
	/** @brief Ambient and colour darkening applied in deep valleys (`0..1`). */
	float creviceOcclusion = 0.18f;
	/** @brief Screen-border fade width in normalized UV units (`0` disables fade). */
	float edgeFade = 0.04f;
	/** @brief World distance where displacement begins fading out. */
	float fadeStart = 12.0f;
	/** @brief World distance where displacement reaches zero. */
	float fadeEnd = 35.0f;
	/** @brief Depth tolerance preventing foreground silhouettes from bleeding across gaps. */
	float silhouetteThreshold = 0.08f;
	/** @brief Enables Stage B outward silhouette protrusion over sky or farther background. */
	bool silhouetteProtrusion = true;
};

/**
 * @brief Smoothly fades displacement to zero within @p border UV units of any screen edge.
 * @param topLeftUv Normalized screen coordinate in `[0, 1]`.
 * @param border Border width in UV units; non-positive returns `1`.
 */
[[nodiscard]] inline float ssdEdgeFadeFactor(glm::fvec2 topLeftUv, float border) noexcept
{
	if (border <= 1e-5f) {
		return 1.0f;
	}
	const float minEdge = std::min(std::min(topLeftUv.x, 1.0f - topLeftUv.x),
		std::min(topLeftUv.y, 1.0f - topLeftUv.y));
	return std::clamp(minEdge / border, 0.0f, 1.0f);
}

/**
 * @brief Fades displacement linearly from `1` at @p fadeStart to `0` at @p fadeEnd.
 * @param distance Distance from the camera in world units.
 * @param fadeStart Start of the falloff range.
 * @param fadeEnd End of the falloff range.
 */
[[nodiscard]] inline float ssdDistanceFadeFactor(float distance, float fadeStart,
	float fadeEnd) noexcept
{
	if (fadeEnd <= fadeStart) {
		return distance <= fadeEnd ? 1.0f : 0.0f;
	}
	return 1.0f - std::clamp((distance - fadeStart) / (fadeEnd - fadeStart), 0.0f, 1.0f);
}

/**
 * @brief CPU twin of `ssd.comp.hlsl`'s luminance-derived micro-relief height estimate.
 * @param colour Linear HDR colour at the centre sample.
 * @param neighbourhoodColour Linear HDR average colour of depth-gated neighbours.
 */
[[nodiscard]] inline float ssdDeriveHeight(const glm::fvec3& colour,
	const glm::fvec3& neighbourhoodColour) noexcept
{
	const auto compress = [](const glm::fvec3& rgb) noexcept {
		const float luma = std::max(0.2126f * rgb.r + 0.7152f * rgb.g + 0.0722f * rgb.b, 0.0f);
		return luma / (1.0f + luma);
	};
	const float center = compress(colour);
	const float avg = compress(neighbourhoodColour);
	return std::clamp(0.5f + (center - avg) * 3.5f + (center - 0.5f) * 0.45f, 0.0f, 1.0f);
}

/**
 * @brief Offsets a world-space point along its geometric normal by `height * scale`.
 * @param worldPos Base world position.
 * @param normal Unit geometric normal.
 * @param height Normalized height in `[0, 1]`.
 * @param scale Displacement amplitude in world units.
 */
[[nodiscard]] inline glm::fvec3 ssdDisplacedWorldPosition(const glm::fvec3& worldPos,
	const glm::fvec3& normal, float height, float scale) noexcept
{
	return worldPos + normal * (height * scale);
}

/**
 * @brief Projects a world-space normal displacement into a clamped top-left UV offset.
 * @param viewProjection Canonical view-projection matrix (`+y` up, `[0, 1]` depth).
 * @param worldPos Base world position.
 * @param normal Unit geometric normal.
 * @param scale Displacement amplitude in world units.
 * @param viewport Target extent in pixels.
 * @param maxScreenPixels Maximum length of the returned offset, in pixels.
 */
[[nodiscard]] inline glm::fvec2 ssdProjectDisplacement(const glm::mat4& viewProjection,
	const glm::fvec3& worldPos, const glm::fvec3& normal, float scale,
	const glm::fvec2& viewport, float maxScreenPixels) noexcept
{
	const auto project = [&viewProjection](const glm::fvec3& p) noexcept {
		const glm::fvec4 clip = viewProjection * glm::fvec4(p, 1.0f);
		const float invW = 1.0f / std::max(std::abs(clip.w), 1e-6f);
		const glm::fvec2 ndc(clip.x * invW, clip.y * invW);
		return glm::fvec2(ndc.x * 0.5f + 0.5f, 0.5f - ndc.y * 0.5f);
	};
	glm::fvec2 delta = project(worldPos + normal * scale) - project(worldPos);
	const float pixelLength = glm::length(delta * viewport);
	const float maxPx = std::max(maxScreenPixels, 0.0f);
	if (pixelLength > maxPx && pixelLength > 1e-5f) {
		delta *= maxPx / pixelLength;
	}
	return delta;
}

/**
 * @brief Displaces G-buffer colour, depth, geometric normal, and ambient in screen space.
 *
 * Allocates three `RGBA16F` colour/normal/ambient targets and one `R32F` depth target, matching
 * GLES 3.2's four-storage-image-per-compute-stage baseline.
 */
class MH_LOTTE_API ScreenSpaceDisplacementPass {
public:
	ScreenSpaceDisplacementPass();
	~ScreenSpaceDisplacementPass();
	ScreenSpaceDisplacementPass(const ScreenSpaceDisplacementPass&) = delete;
	ScreenSpaceDisplacementPass& operator=(const ScreenSpaceDisplacementPass&) = delete;
	ScreenSpaceDisplacementPass(ScreenSpaceDisplacementPass&&) noexcept;
	ScreenSpaceDisplacementPass& operator=(ScreenSpaceDisplacementPass&&) noexcept;

	/**
	 * @brief Creates the SSD compute pipeline, sampler, uniform buffer, and output targets.
	 * @throws std::invalid_argument When @p width or @p height is zero.
	 */
	[[nodiscard]] static ScreenSpaceDisplacementPass create(ResourceFactory& factory,
		std::uint16_t width, std::uint16_t height, ClipSpaceConventions conventions = {});

	/** @brief True when the pipeline and all four output images exist. */
	[[nodiscard]] bool isValid() const noexcept
	{
		return pipeline_.id() != 0 && colorTarget_.isValid() && depthTarget_.isValid()
			&& normalTarget_.isValid() && ambientTarget_.isValid();
	}

	/** @brief Output HDR colour image handle (`RGBA16F`). */
	[[nodiscard]] Kld::HandleId resultColorImage() const noexcept
	{
		return colorTarget_.isValid() ? colorTarget_.colorImage().id() : 0u;
	}
	/** @brief Output displaced Z-buffer image handle (`R32F`). */
	[[nodiscard]] Kld::HandleId resultDepthImage() const noexcept
	{
		return depthTarget_.isValid() ? depthTarget_.imageHandle() : 0u;
	}
	/** @brief Output displaced geometric normal image handle (`RGBA16F`). */
	[[nodiscard]] Kld::HandleId resultNormalImage() const noexcept
	{
		return normalTarget_.isValid() ? normalTarget_.colorImage().id() : 0u;
	}
	/** @brief Output displaced ambient image handle (`RGBA16F`). */
	[[nodiscard]] Kld::HandleId resultAmbientImage() const noexcept
	{
		return ambientTarget_.isValid() ? ambientTarget_.colorImage().id() : 0u;
	}

	/**
	 * @brief Records one Screen Space Displacement dispatch into @p factory_'s command buffer.
	 * @param sceneColor Input linear HDR scene colour.
	 * @param sceneDepth Input sampleable scene depth attachment.
	 * @param sceneNormal Input world-space geometric normal attachment (`normal * 0.5 + 0.5`).
	 * @param sceneAmbient Input ambient-only attachment.
	 * @param inverseViewProjection Inverse of the canonical view-projection matrix.
	 * @param settings Displacement scale, raymarch steps, fade distances, and silhouette flags.
	 * @param heightMap Optional explicit height texture (`0` uses luminance-derived micro-relief).
	 * @param heightIsSurfaceData True when @p heightMap is the forward pass's `surfaceData` MRT
	 *        (`x` = transmission, `z` = normalized height, `w` = SSD eligibility weight).
	 */
	void record(Kld::HandleId sceneColor, Kld::HandleId sceneDepth, Kld::HandleId sceneNormal,
		Kld::HandleId sceneAmbient, const glm::mat4& inverseViewProjection,
		const ScreenSpaceDisplacementSettings& settings, Kld::HandleId heightMap = 0u,
		bool heightIsSurfaceData = false);

private:
	struct Uniforms;
	ResourceFactory* factory_ = nullptr;
	Lotte::ComputePipeline pipeline_;
	Sampler sampler_;
	Buffer uniforms_;
	std::shared_ptr<Uniforms> uniformData_;
	RenderTarget colorTarget_;
	StorageTarget depthTarget_;
	RenderTarget normalTarget_;
	RenderTarget ambientTarget_;
	std::optional<Texture> fallbackHeight_;
	std::uint32_t fallbackHeightTexel_ = 0u;
	std::uint16_t width_ = 0u;
	std::uint16_t height_ = 0u;
	ClipSpaceConventions conventions_;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTESCREENSPACEDISPLACEMENT_HPP
