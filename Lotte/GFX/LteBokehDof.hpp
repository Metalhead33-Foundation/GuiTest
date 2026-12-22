#ifndef LTEBOKEHDOF_HPP
#define LTEBOKEHDOF_HPP
/**
 * @file LteBokehDof.hpp
 * @brief Near/far bokeh depth of field: CPU references and the compute pass.
 *
 * The split-CoC and gather structure follows AcerolaFX's `AcerolaFX_BokehBlur.fx`
 * (MIT, <https://github.com/GarrettGunnell/AcerolaFX>): a signed CoC split into near and far
 * ramps, a dilated CoC, Karis-weighted near/far gathers with the spillage rule, and a
 * CoC-difference-weighted composite (the near field wins on top of the far field). The kernel is
 * deterministic - no jitter, no hard-coded offset table. The bounded @ref Lotte::Gfx::DofSettings
 * pass and `circleOfConfusion` are unchanged.
 *
 * @section lte_bokeh_dof_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the near/far CoC split | @ref Lotte::Gfx::bokehCocSplit (`GFX/LteScreenSpace.hpp`) | a second depth-to-CoC curve |
 * | bilinear fetches with the clamped edge rule | `Elv::Util::bilinearSample` (`Elvavena/Util/Math/ElvInterpolation.hpp`) | a hand-written 4-tap sampler |
 * | the CoC, fill, near, far and result images | `StorageTarget` (`GFX/LteRenderTarget.hpp`) | a second compute-target wrapper |
 * | pipelines, samplers and payload lifetime | `ResourceFactory` (`GFX/LteResourceFactory.hpp`) | a second resource cache |
 * | clip-space conventions | `ClipSpaceConventions` (`GFX/LteClipSpaceConventions.hpp`) | a private orientation flag |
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
#include <span>
#include <vector>

namespace Lotte {
namespace Gfx {

/**
 * @brief The deterministic gather offsets of one aperture shape.
 * @param settings Shape, rotation and `maxSamples` (clamped to `1..64`).
 * @return Up to `maxSamples` unit-disc offsets, centrally symmetric; empty when `maxSamples` is
 *         zero.
 */
[[nodiscard]] MH_LOTTE_API std::vector<glm::fvec2> bokehKernelOffsets(const BokehSettings& settings);

/**
 * @brief Separable `max` dilation of one scalar image, the CPU twin of `bokeh_fill.comp`.
 * @param values Row-major source values (`width * height`).
 * @param width Image width, @param height Image height.
 * @param radius Max-filter radius in pixels; `0` returns a copy.
 * @return The dilated image; empty for a degenerate extent or short span.
 */
[[nodiscard]] MH_LOTTE_API std::vector<float> bokehFill(std::span<const float> values,
		std::uint32_t width, std::uint32_t height, std::uint32_t radius);

/**
 * @brief CPU reference for one bokeh pixel: near/far gather, spillage rule, composite order.
 * @param colour Row-major linear HDR colour (`width * height`).
 * @param depth Row-major view-space depth (`width * height`).
 * @param width Image width, @param height Image height.
 * @param x Pixel column, @param y Pixel row; out of range clamps to the image.
 * @param settings Focus band, lens, shape and Karis weights.
 * @return The composited colour; the centre texel when both CoC weights are zero.
 */
[[nodiscard]] MH_LOTTE_API glm::fvec3 bokehGatherPixel(std::span<const glm::fvec3> colour,
		std::span<const float> depth, std::uint32_t width, std::uint32_t height,
		std::uint32_t x, std::uint32_t y, const BokehSettings& settings);

/**
 * @brief Full-image CPU reference: @ref bokehGatherPixel for every texel.
 * @param colour Row-major linear HDR colour (`width * height`).
 * @param depth Row-major view-space depth (`width * height`).
 * @param width Image width, @param height Image height.
 * @param settings Focus band, lens, shape and Karis weights.
 * @return The composited image; empty for a degenerate extent or short span.
 */
[[nodiscard]] MH_LOTTE_API std::vector<glm::fvec3> bokehDofImage(
		std::span<const glm::fvec3> colour, std::span<const float> depth, std::uint32_t width,
		std::uint32_t height, const BokehSettings& settings);

/**
 * @brief The near/far bokeh compute pass.
 *
 * Owns the `RGBA16F` CoC image (`r` near, `g` far), two fill ping-pong images, the near and far
 * gather images and the result. One @ref record call dispatches, in order: `bokeh_coc.comp`,
 * four `bokeh_fill.comp` steps (max x/y then box x/y), the near and far `bokeh_gather.comp`
 * dispatches and `bokeh_composite.comp`. Every dispatch writes a storage image in set 4 and
 * records an `OpImageBarrier` afterwards.
 */
class MH_LOTTE_API BokehDofPass {
public:
	BokehDofPass();
	~BokehDofPass();
	BokehDofPass(const BokehDofPass&) = delete;
	BokehDofPass& operator=(const BokehDofPass&) = delete;
	BokehDofPass(BokehDofPass&&) noexcept;
	BokehDofPass& operator=(BokehDofPass&&) noexcept;

	/**
	 * @brief Creates the pipelines, samplers, targets and uniform blocks.
	 * @param factory Factory that records every create/destroy command.
	 * @param width Target width in pixels; must be non-zero.
	 * @param height Target height in pixels; must be non-zero.
	 * @param settings Focus band, lens, shape and Karis weights.
	 * @param conventions Clip-space conventions of the target.
	 * @throws std::invalid_argument When an extent is zero.
	 */
	[[nodiscard]] static BokehDofPass create(ResourceFactory& factory, std::uint16_t width,
			std::uint16_t height, const BokehSettings& settings = {},
			ClipSpaceConventions conventions = {});

	/** @brief True when the pipelines and the result target exist. */
	[[nodiscard]] bool isValid() const noexcept
	{
		return cocPipeline_.id() != 0 && result_.isValid();
	}
	/** @brief The image handle of the composited linear HDR result. */
	[[nodiscard]] Kld::HandleId resultImage() const noexcept { return result_.imageHandle(); }
	/** @brief The result storage target. */
	[[nodiscard]] const StorageTarget& resultTarget() const noexcept { return result_; }
	/** @brief The settings the pass was created with. */
	[[nodiscard]] const BokehSettings& settings() const noexcept { return settings_; }
	/** @brief Dispatches one @ref record call records (1 CoC, 4 fill, 2 gather, 1 composite). */
	[[nodiscard]] static constexpr std::uint32_t dispatchCount() noexcept { return 8; }

	/**
	 * @brief Records the CoC, fill, gather and composite dispatches.
	 * @param sceneColor Linear HDR scene colour image.
	 * @param sceneDepth Scene depth attachment (`[0, 1]`).
	 * @param depthParams `x` near plane, `y` far plane, used to linearise window depth.
	 * @throws std::logic_error When the pass is invalid.
	 */
	void record(Kld::HandleId sceneColor, Kld::HandleId sceneDepth,
			const glm::fvec2& depthParams = glm::fvec2(0.1f, 1000.0f));

private:
	struct Uniforms;
	ResourceFactory* factory_ = nullptr;
	ComputePipeline cocPipeline_;
	ComputePipeline fillPipeline_;
	ComputePipeline gatherPipeline_;
	ComputePipeline compositePipeline_;
	Sampler sampler_;
	StorageTarget coc_;
	StorageTarget fillA_;
	StorageTarget fillB_;
	StorageTarget near_;
	StorageTarget far_;
	StorageTarget result_;
	Buffer cocUniforms_;
	Buffer compositeUniforms_;
	std::array<Buffer, 4> fillUniforms_;
	std::array<Buffer, 2> gatherUniforms_;
	std::shared_ptr<Uniforms> cocData_;
	std::shared_ptr<Uniforms> compositeData_;
	std::array<std::shared_ptr<Uniforms>, 4> fillData_;
	std::array<std::shared_ptr<Uniforms>, 2> gatherData_;
	std::uint16_t width_ = 0;
	std::uint16_t height_ = 0;
	BokehSettings settings_ {};
	ClipSpaceConventions conventions_;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTEBOKEHDOF_HPP
