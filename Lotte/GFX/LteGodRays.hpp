#ifndef LTEGODRAYS_HPP
#define LTEGODRAYS_HPP
/**
 * @file LteGodRays.hpp
 * @brief Screen-space light shafts (crepuscular rays): radial bright pass toward a light and
 *        its additive composite.
 *
 * @section lte_god_rays_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the colour input and additive HDR target | `RenderTarget` (`GFX/LteRenderTarget.hpp`) | another RGBA16F wrapper |
 * | compute pipeline, sampler and uniform buffer | `ResourceFactory` (`GFX/LteResourceFactory.hpp`) | a resource cache |
 * | the NDC-up UV convention and y flip | `ClipSpaceConventions` (`GFX/LteClipSpaceConventions.hpp`) | a second flip flag |
 * | the post-chain position | `HdrChain` (`GFX/LtePostChain.hpp`), optional `godrays` node before bloom | a scheduler |
 *
 * The fullscreen pass marches from each pixel toward the projected light, sampling the bright
 * scene and decaying the contribution. `sampleGodRay` is the device-free twin of
 * `Shaders/god_rays.comp.hlsl`; `[godrays]` pins the zero cases, light convergence and decay.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteClipSpaceConventions.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Elvavena/Util/Math/ElvMathUtil.hpp>
#include <glm/glm.hpp>
#include <algorithm>
#include <cstdint>
#include <memory>
#include <span>

namespace Lotte {
namespace Gfx {

/** @brief Screen-space light-shaft shape and intensity. */
struct GodRaySettings {
	/** @brief Enables the optional `godrays` node in `HdrChain`. */
	bool enabled = false;
	/** @brief Projected light position in NDC-up UV, `(0.5, 0.5)` is the screen centre. */
	glm::fvec2 lightUv { 0.5f, 0.5f };
	/** @brief Multiplier on the assembled shafts; `0` records no visible contribution. */
	float intensity = 1.0f;
	/** @brief Radial march length toward the light, in UV fractions (`1` reaches the light). */
	float density = 1.0f;
	/** @brief Per-step weight decay in `(0, 1]`; `1` keeps every sample equal. */
	float decay = 0.95f;
	/** @brief Overall shaft weight. */
	float weight = 0.5f;
	/** @brief Scene luminance below which a sample is ignored (bright-pass threshold). */
	float threshold = 1.0f;
	/** @brief Number of radial samples, clamped to `1..64`. */
	std::uint32_t samples = 32;
	/** @brief Colour tint applied to the shafts. */
	glm::fvec3 lightColour { 1.0f, 1.0f, 1.0f };
	/** @brief Optional screen fade radius around the light; `0` disables it. */
	float lightRadius = 0.0f;
};

/** @brief Exponential decay of radial sample @p index; mirrors the shader's `weight *= decay`. */
[[nodiscard]] inline float godRayDecayWeight(std::uint32_t index, float decay) noexcept
{
	const float factor = std::clamp(decay, 0.0f, 1.0f);
	float weight = 1.0f;
	for (std::uint32_t i = 0; i < index; ++i) {
		weight *= factor;
	}
	return weight;
}

/**
 * @brief The CPU twin of `god_rays.comp.hlsl`'s shaft integral.
 * @param sample Callable `glm::fvec3(glm::fvec2 uv)` giving linear scene radiance at @p uv.
 * @param uv NDC-up pixel coordinate.
 * @param settings Light position, sample count, threshold, decay and intensity.
 * @return Additive shaft radiance at @p uv (not including the original scene colour).
 */
template <typename SceneSample>
[[nodiscard]] inline glm::fvec3 sampleGodRay(SceneSample&& sample, const glm::fvec2& uv,
		const GodRaySettings& settings)
{
	const std::uint32_t count = std::clamp(settings.samples, 1u, 64u);
	if (settings.intensity == 0.0f || settings.weight == 0.0f) {
		return glm::fvec3(0.0f);
	}
	const glm::fvec2 light = glm::clamp(settings.lightUv, glm::fvec2(0.0f), glm::fvec2(1.0f));
	const float density = std::clamp(settings.density, 0.0f, 4.0f);
	const float decay = std::clamp(settings.decay, 0.0f, 1.0f);
	const float threshold = std::max(settings.threshold, 0.0f);
	glm::fvec3 sum(0.0f);
	float weight = 1.0f;
	for (std::uint32_t i = 0; i < count; ++i) {
		const float t = (float(i) + 0.5f) / float(count);
		const glm::fvec2 position = glm::mix(uv, light, Elv::Util::clamp01(t * density));
		const glm::fvec3 colour = sample(position);
		const float luminance = 0.2126f * colour.r + 0.7152f * colour.g
			+ 0.0722f * colour.b;
		const float bright = luminance > 1e-5f
			? std::max(luminance - threshold, 0.0f) / luminance : 0.0f;
		sum += colour * (bright * weight);
		weight *= decay;
	}
	const float radius = std::max(settings.lightRadius, 0.0f);
	if (radius > 0.0f) {
		const float fade = 1.0f - Elv::Util::clamp01(glm::length(uv - light) / radius);
		sum *= fade;
	}
	return sum * (settings.weight / float(count)) * settings.intensity * settings.lightColour;
}

/** @brief One composited pixel: @p scene plus @ref sampleGodRay. */
template <typename SceneSample>
[[nodiscard]] inline glm::fvec3 godRayPixel(SceneSample&& sample, const glm::fvec2& uv,
		const GodRaySettings& settings)
{
	return sample(uv) + sampleGodRay(sample, uv, settings);
}

/** @brief Records the radial light-shaft composite into an additive `RGBA16F` target. */
class MH_LOTTE_API GodRaysPass {
public:
	GodRaysPass();
	~GodRaysPass();
	GodRaysPass(const GodRaysPass&) = delete;
	GodRaysPass& operator=(const GodRaysPass&) = delete;
	GodRaysPass(GodRaysPass&&) noexcept;
	GodRaysPass& operator=(GodRaysPass&&) noexcept;

	[[nodiscard]] static GodRaysPass create(ResourceFactory& factory, std::uint16_t width,
			std::uint16_t height, const GodRaySettings& settings = {},
			ClipSpaceConventions conventions = {});
	[[nodiscard]] bool isValid() const noexcept { return pipeline_.id() != 0 && result_.isValid(); }
	[[nodiscard]] Kld::HandleId resultImage() const noexcept { return result_.colorImage().id(); }
	[[nodiscard]] const RenderTarget& resultTarget() const noexcept { return result_; }
	[[nodiscard]] const GodRaySettings& settings() const noexcept { return settings_; }
	[[nodiscard]] std::uint32_t sampleCount() const noexcept { return sampleCount_; }

	/** @brief Updates the projected light position and look parameters for later resolves. */
	void setSettings(const GodRaySettings& settings);

	/** @brief Records the shaft composite over @p sceneColor into @ref resultTarget. */
	void record(Kld::HandleId sceneColor);

	struct Uniforms {
		/// @brief xy light UV, z samples, w density.
		glm::fvec4 shaft { 0.5f, 0.5f, 32.0f, 1.0f };
		/// @brief x decay, y weight, z intensity, w threshold.
		glm::fvec4 decayWeight { 0.95f, 0.5f, 1.0f, 1.0f };
		/// @brief x/y one texel, z aspect, w flipV.
		glm::fvec4 texelSize { 0.0f, 0.0f, 1.0f, 1.0f };
		/// @brief rgb tint, a light radius.
		glm::fvec4 tint { 1.0f, 1.0f, 1.0f, 0.0f };
	};
	static_assert(sizeof(Uniforms) == 64,
			"the god-ray block must stay one 64-byte uniform block");

private:
	ResourceFactory* factory_ = nullptr;
	Lotte::ComputePipeline pipeline_;
	Sampler sampler_;
	RenderTarget result_;
	Buffer uniforms_;
	std::shared_ptr<Uniforms> uniformData_;
	GodRaySettings settings_ {};
	std::uint32_t sampleCount_ = 0;
	ClipSpaceConventions conventions_;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTEGODRAYS_HPP
