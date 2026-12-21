#ifndef LTEWBOITPASS_HPP
#define LTEWBOITPASS_HPP
/**
 * @file LteWboitPass.hpp
 * @brief Weighted-blended order-independent transparency pass, emit stage and resolve target.
 *
 * The CPU reference is `Material::WeightedBlendedBuffer`; this class owns the two `RGBA16F`
 * accumulation/revealage targets a transparent pass renders into, the emit stage that fills them
 * and the resolve dispatch that composites them over the opaque scene. It is an op-stream
 * recorder, not a scene graph: the caller submits its transparent draws to
 * @ref Lotte::Gfx::WboitPass::recordEmit, then `HdrChain::resolve` records
 * @ref Lotte::Gfx::WboitPass::record, which resolves over the opaque scene colour.
 *
 * @section lte_wboit_pass_two_passes Why the emit stage is two render passes
 *
 * Kaldi's `OpSetBlendState` is one state for every colour attachment, so the two halves of WBOIT
 * cannot share one MRT draw: the accumulation target wants `(One, One)` additive blending while
 * the revealage target wants `(Zero, OneMinusSrcAlpha)` multiplicative blending. `recordEmit`
 * therefore clears and draws the geometry twice, once per target - the accumulate pass writes
 * `colour * coverage * weight` / `coverage * weight`, the revealage pass writes the coverage.
 * That is the two-pass fallback the roadmap names (§10.1) until a HAL per-attachment blend
 * extension exists.
 *
 * @section lte_wboit_pass_limits What the emit stage does not do
 *
 * The accumulation/revealage targets have no depth attachment: `recordEmit` disables depth testing
 * and the caller's frustum culling is what decides what reaches the stage. A per-fragment test
 * against the opaque scene depth is the next quality step, not part of this seam. Layered and
 * stochastic WBOIT are deferred quality tiers (§5.6).
 *
 * @section lte_wboit_pass_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the weight formula and its constants | `Material::weightedBlendedWeight` (`Lotte/Material/LteTransparency.hpp`) | a second depth-weight curve in HLSL |
 * | the vertex transform | `lambert.vert` as the emit vertex stage | a second world-space vertex shader |
 * | the one-sun PBR shade | `pbr_shading.hlsl` `shadeDirectionalPbr`, `frame_constants.hlsl` | a second GGX implementation |
 * | the pass bracket and clear | `RenderTarget::beginPass` / `RenderPassScope` | a second begin/end pair |
 * | mesh bindings and indexed draw | `Gfx::recordBind` / `Gfx::recordDraw` (`GFX/LteMesh.hpp`) | another stride/byte-offset recorder |
 * | pipelines, buffers and payload lifetime | `Gfx::Pipeline`, `Gfx::ResourceFactory` | a second resource cache |
 * | the viewport rectangle | `ClipSpaceConventions::halRect` | a top-left/bottom-left conversion |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteClipSpaceConventions.hpp>
#include <Lotte/GFX/LteForwardPass.hpp>
#include <Lotte/GFX/LteMesh.hpp>
#include <Lotte/GFX/LtePipeline.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/Material/LteShading.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace Lotte {
namespace Gfx {

/** @brief One transparent draw submitted to the WBOIT emit stage. */
struct WboitEmitDraw {
	/// @brief Uploaded mesh to bind. Its layout is the emit pipeline's vertex layout.
	MeshView mesh;
	/// @brief Submesh range to draw, in indices.
	MeshDrawRange range;
	/// @brief The material's surface block (`Material::SurfaceConstants`).
	Material::SurfaceConstants surface;
	/// @brief Base-colour map handle, or `0` for the pass's 1x1 white fallback.
	Kld::HandleId baseColourTexture = 0;
	/// @brief Metallic-roughness map handle, or `0` for the white fallback.
	Kld::HandleId metallicRoughnessTexture = 0;
	/// @brief Face culling for this draw; transparent sheets default to two-sided.
	Kld::CullMode cull = Kld::CullMode::NoCulling;
};

/** @brief Owns the WBOIT accumulation/revealage targets, the emit stage and the resolve. */
class MH_LOTTE_API WboitPass {
public:
	WboitPass();
	~WboitPass();
	WboitPass(const WboitPass&) = delete;
	WboitPass& operator=(const WboitPass&) = delete;
	WboitPass(WboitPass&&) noexcept;
	WboitPass& operator=(WboitPass&&) noexcept;

	/**
	 * @brief Creates the two `RGBA16F` accumulation targets, the result target and the resolve.
	 * @param factory Factory that records every create/destroy command.
	 * @param width Target width in pixels; must be non-zero.
	 * @param height Target height in pixels; must be non-zero.
	 * @param conventions Clip-space conventions of the resolve target.
	 * @throws std::invalid_argument When an extent is zero.
	 *
	 * The accumulation target clears to transparent black `(0, 0, 0, 0)` and the revealage target
	 * clears to `(1, 0, 0, 0)` (its `r` channel is `1`, "nothing in front"), which is what
	 * @ref recordEmit and @ref recordClear leave behind when a frame has no transparent geometry.
	 */
	[[nodiscard]] static WboitPass create(ResourceFactory& factory, std::uint16_t width,
			std::uint16_t height, ClipSpaceConventions conventions = {});

	[[nodiscard]] bool isValid() const noexcept
	{
		return pipeline_.id() != 0 && accumulation_.isValid() && revealage_.isValid()
			&& result_.isValid();
	}

	/**
	 * @brief Installs the two emit pipelines (accumulate and revealage fragment variants).
	 * @param accumulatePipeline Vertex layout + `lambert.vert` + `wboit_accumulate.frag`.
	 * @param revealagePipeline Vertex layout + `lambert.vert` + `wboit_revealage.frag`.
	 * @throws std::invalid_argument When either pipeline has no shader binary.
	 * @throws std::logic_error When the pass is invalid or has no factory.
	 *
	 * Both pipelines share the vertex layout of the caller's meshes. The fragment stages declare
	 * the frame block (`b0`), the surface block (`b1`), the base-colour map at slot 0, the
	 * metallic-roughness map at slot 1 and one sampler at slot 0.
	 */
	void setEmitPipelines(const Pipeline& accumulatePipeline, const Pipeline& revealagePipeline);

	/** @brief True when the emit stage has both pipelines installed. */
	[[nodiscard]] bool hasEmit() const noexcept
	{
		return emitAccumulateHandle_.id() != 0 && emitRevealageHandle_.id() != 0;
	}

	/**
	 * @brief Clears the accumulation target to `(0, 0, 0, 0)` and the revealage target to
	 *        `(1, 0, 0, 0)`.
	 * @throws std::logic_error When the pass is invalid.
	 */
	void recordClear();

	/**
	 * @brief Clears both targets and records the two-pass emit stage for @p draws.
	 * @param frame Camera and lights for this frame (the emit stage binds `FrameUniforms` at `b0`).
	 * @param draws Transparent draws; empty still records the two clears.
	 * @throws std::logic_error When the pass is invalid or has no emit pipelines.
	 *
	 * The accumulation pass clears and draws with additive `(One, One)` blending into
	 * @ref accumulationTarget; the revealage pass clears and draws with `(Zero,
	 * OneMinusSrcAlpha)` into @ref revealageTarget. Each draw uses the same mesh, surface block
	 * and texture bindings in both passes, and the per-draw surface blocks are uploaded before
	 * the first pass opens (creating a resource inside a render pass is invalid).
	 */
	void recordEmit(const FrameUniforms& frame, std::span<const WboitEmitDraw> draws);

	/** @brief The `RGBA16F` accumulation target (rgb weighted colour, a weight). */
	[[nodiscard]] const RenderTarget& accumulationTarget() const noexcept { return accumulation_; }
	/** @brief The `RGBA16F` revealage target (r is the product of `1 - alpha`). */
	[[nodiscard]] const RenderTarget& revealageTarget() const noexcept { return revealage_; }
	/** @brief The resolved result target. */
	[[nodiscard]] const RenderTarget& resultTarget() const noexcept { return result_; }
	/** @brief The resolved colour image. */
	[[nodiscard]] Kld::HandleId resultImage() const noexcept { return result_.colorImage().id(); }

	/**
	 * @brief Resolves the pass-owned accumulation/revealage targets over @p background.
	 * @param background Opaque scene colour image.
	 * @throws std::logic_error When the pass is invalid.
	 */
	void record(Kld::HandleId background);

	/**
	 * @brief Resolves caller-supplied accumulation/revealage images over @p background.
	 * @param background Opaque scene colour image.
	 * @param accumulation Weighted accumulation image.
	 * @param revealage Revealage image.
	 * @throws std::logic_error When the pass is invalid.
	 */
	void record(Kld::HandleId background, Kld::HandleId accumulation, Kld::HandleId revealage);

private:
	struct Uniforms {
		float flipV = 0.0f;
		float targetTexelX = 0.0f;
		float targetTexelY = 0.0f;
		float padding = 0.0f;
	};
	static_assert(sizeof(Uniforms) == 16,
			"the WBOIT block must stay one 16-byte uniform block");

	/// @brief Shared emit-pass recorder; @p accumulate selects the blend state.
	void recordEmitPass(const RenderTarget& target, bool accumulate,
			std::span<const WboitEmitDraw> draws, std::span<const Buffer> surfaceBuffers);

	ResourceFactory* factory_ = nullptr;
	Lotte::ComputePipeline pipeline_;
	Sampler sampler_;
	RenderTarget accumulation_;
	RenderTarget revealage_;
	RenderTarget result_;
	Buffer uniforms_;
	std::shared_ptr<Uniforms> uniformData_;
	ClipSpaceConventions conventions_;
	/// @brief Emit pipelines; the `Pipeline`s own the SPIR-V/attributes the handles point at.
	Pipeline emitAccumulatePipeline_;
	Pipeline emitRevealagePipeline_;
	Lotte::Pipeline emitAccumulateHandle_;
	Lotte::Pipeline emitRevealageHandle_;
	Sampler emitSampler_;
	/// @brief 1x1 white map bound when a draw names no base-colour/metallic-roughness texture.
	std::optional<Texture> emitWhiteFallback_;
	/// @brief Per-frame `FrameUniforms` upload and its payload (retained until submission).
	Buffer emitFrameBuffer_;
	std::shared_ptr<FrameUniforms> emitFrameData_;
	/// @brief Per-draw surface blocks for the last @ref recordEmit, kept alive until submission.
	std::vector<Buffer> emitSurfaceBuffers_;
};

/// @brief The transparency pass name used by the roadmap; the implementation is @ref WboitPass.
using TransparencyPass = WboitPass;

} // namespace Gfx
} // namespace Lotte

#endif // LTEWBOITPASS_HPP
