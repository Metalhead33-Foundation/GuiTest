#ifndef LTESSAO_HPP
#define LTESSAO_HPP
/**
 * @file LteSsao.hpp
 * @brief A deliberately small, normal-oriented screen-space ambient-occlusion pass.
 *
 * The pass reconstructs world positions from the scene's sampleable depth attachment and reads
 * the forward pass's MRT geometric-normal attachment, then runs a hemisphere test over a short
 * spiral of neighbours. Distance, bias and falloff are world-space values so the contact radius
 * does not change with the camera's near/far ratio; the normal-oriented test removes the depth-only
 * pass's halos on flat surfaces and keeps occlusion where geometry actually covers the tangent
 * plane.
 *
 * `SsaoSettings::variant` selects the estimator: the default golden-angle spiral, or the horizon
 * estimator's HBAO/SAO/GTAO weights (`SsaoVariant`). The variant is one shader branch over the same
 * world-space neighbour test, so both paths share the reconstruction, the radius and the output
 * modulation; the variant's `variantInfo` uniform carries the variant index and its
 * direction/ring counts (the `SsaoDetail::horizonEstimate` structure, in world space).
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteClipSpaceConventions.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/GFX/LteScreenSpace.hpp>
#include <glm/glm.hpp>
#include <array>
#include <cstdint>
#include <memory>

namespace Lotte {
namespace Gfx {

/** @brief Records the depth-only AO composite into whatever pass is open. */
class MH_LOTTE_API SsaoPass {
public:
	SsaoPass();
	~SsaoPass();
	SsaoPass(const SsaoPass&) = delete;
	SsaoPass& operator=(const SsaoPass&) = delete;
	SsaoPass(SsaoPass&&) noexcept;
	SsaoPass& operator=(SsaoPass&&) noexcept;

	/** @brief Creates the shader pipeline, sampler and uniform block. */
	[[nodiscard]] static SsaoPass create(ResourceFactory& factory,
		ClipSpaceConventions conventions = {});
	/**
	 * @brief Creates a half-resolution SSAO pass with a depth-aware bilateral upsample.
	 * @param factory Resource factory owning the pipelines and half-res target.
	 * @param width Full-resolution target width in pixels.
	 * @param height Full-resolution target height in pixels.
	 * @param conventions Backend clip-space conventions.
	 * @return The configured half-resolution pass.
	 */
	[[nodiscard]] static SsaoPass createHalfResolution(ResourceFactory& factory,
		std::uint16_t width, std::uint16_t height, ClipSpaceConventions conventions = {});
	[[nodiscard]] bool isValid() const noexcept
	{
		return halfResolution_
			? (halfPipeline_.id() != 0 && upsamplePipeline_.id() != 0 && halfTarget_.isValid())
			: (pipeline_.id() != 0);
	}
	/** @brief True when the pass runs at half resolution with bilateral upsampling. */
	[[nodiscard]] bool isHalfResolution() const noexcept { return halfResolution_; }

	/**
	 * @brief Records the AO-modulated scene colour.
	 * @param sceneColor Linear HDR scene colour.
	 * @param sceneDepth Sampleable depth attachment of the scene.
	 * @param sceneNormal Sampleable world-normal attachment (encoded `normal * 0.5 + 0.5`).
	 * @param sceneAmbient Sampleable ambient/indirect-only attachment; AO scales only this term.
	 * @param inverseViewProjection Inverse of the frame's view-projection.
	 * @param settings AO radius/strength/bias and the estimator variant.
	 * @param width Target width in pixels.
	 * @param height Target height in pixels.
	 * @param destination Storage-capable output image (a render target's colour image).
	 */
	void record(Kld::HandleId sceneColor, Kld::HandleId sceneDepth, Kld::HandleId sceneNormal,
		Kld::HandleId sceneAmbient, const glm::mat4& inverseViewProjection,
		const SsaoSettings& settings, std::uint16_t width, std::uint16_t height,
		Kld::HandleId destination);

private:
	struct Uniforms;
	ResourceFactory* factory_ = nullptr;
	Lotte::ComputePipeline pipeline_;
	Lotte::ComputePipeline halfPipeline_;
	Lotte::ComputePipeline upsamplePipeline_;
	RenderTarget halfTarget_;
	Buffer halfUniforms_;
	std::array<std::shared_ptr<Uniforms>, 3u> halfUniformRing_ {};
	bool halfResolution_ = false;
	Sampler sampler_;
	Buffer uniforms_;
	static constexpr std::size_t kUniformRingSize = 3u;
	std::array<std::shared_ptr<Uniforms>, kUniformRingSize> uniformRing_ {};
	std::size_t uniformRingSlot_ = 0u;
	ClipSpaceConventions conventions_;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTESSAO_HPP
