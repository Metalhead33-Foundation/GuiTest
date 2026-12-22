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
 * `colour * coverage * weight` / `coverage * weight` into attachment 0 and the weighted depth
 * moment into attachment 1, the revealage pass writes the coverage. With
 * @ref Lotte::Gfx::WboitPass::layerCount layers that is two passes per layer.
 *
 * @section lte_wboit_pass_depth Depth rejection
 *
 * The accumulation and revealage targets can share an externally owned depth image
 * (`RenderTargetDescription::externalDepth`) through @p sharedDepth: `HdrChain` hands over the
 * opaque scene's depth, and the emit passes load it (never clear it), enable `LessOrEqual` depth
 * testing and leave depth writes off. A transparent fragment behind opaque geometry is then
 * rejected by the hardware test with the same projection and viewport the opaque pass used; a
 * pass created without @p sharedDepth keeps depth testing disabled.
 *
 * @section lte_wboit_pass_layers Layered and stochastic WBOIT
 *
 * `layers` in `1..Material::kWboitMaxLayers` (3) splits the pixel into independent weighted
 * buckets. Each layer has its own accumulation target (attachment 0 weighted colour/weight,
 * attachment 1 weighted depth moment) and revealage target; the emit fragments pick one layer
 * stochastically with `Material::wboitLayerIndex` (seeded by
 * @ref Lotte::Gfx::WboitPass::setLayerSeed) and discard in
 * the other passes, and `record` composites the non-empty layers sorted by mean depth with the
 * layered resolve shader. One layer reduces to the plain single-bucket WBOIT path.
 *
 * @section lte_wboit_pass_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the weight formula and its constants | `Material::weightedBlendedWeight` (`Lotte/Material/LteTransparency.hpp`) | a second depth-weight curve in HLSL |
 * | the stochastic layer index | `Material::wboitLayerIndex` (`Lotte/Material/LteTransparency.hpp`), `procInterleavedGradientNoise` (`procedural_noise.hlsl`) | a second hash or a blue-noise table |
 * | the opaque depth attachment | `RenderTargetDescription::externalDepth`, the scene target's depth image | a second depth buffer or a sampled-depth shader test |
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
#include <Lotte/Material/LteTransparency.hpp>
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
	 * @param layers Layers per pixel, `1..Material::kWboitMaxLayers`; `1` is plain WBOIT.
	 * @param sharedDepth Externally owned depth image attached to both emit targets, or `0` for
	 *        depth-less emit targets. `HdrChain` passes the scene target's depth image.
	 * @throws std::invalid_argument When an extent is zero or @p layers is outside the range.
	 *
	 * The accumulation target clears to transparent black `(0, 0, 0, 0)` (both attachments) and
	 * the revealage target clears to `(1, 0, 0, 0)` (its `r` channel is `1`, "nothing in front"),
	 * which is what @ref recordEmit and @ref recordClear leave behind when a frame has no
	 * transparent geometry.
	 */
	[[nodiscard]] static WboitPass create(ResourceFactory& factory, std::uint16_t width,
			std::uint16_t height, ClipSpaceConventions conventions = {},
			std::uint8_t layers = 1, Kld::HandleId sharedDepth = 0);

	[[nodiscard]] bool isValid() const noexcept
	{
		return pipeline_.id() != 0 && layeredPipeline_.id() != 0
			&& accumulation_.size() == static_cast<std::size_t>(layerCount_)
			&& revealage_.size() == static_cast<std::size_t>(layerCount_)
			&& accumulation_.front().isValid() && revealage_.front().isValid()
			&& result_.isValid();
	}

	/** @brief Layers per pixel this pass was created with (`1..Material::kWboitMaxLayers`). */
	[[nodiscard]] std::uint8_t layerCount() const noexcept { return layerCount_; }
	/**
	 * @brief Sets the per-frame seed the stochastic layer selection reads.
	 *
	 * The emit shaders hash this with the pixel coordinate (`procInterleavedGradientNoise`) to
	 * choose a layer; advancing it per frame is what lets a temporal resolve converge. Single-layer
	 * passes ignore it.
	 */
	void setLayerSeed(std::uint32_t seed) noexcept { layerSeed_ = seed; }
	/** @brief The current stochastic layer seed. */
	[[nodiscard]] std::uint32_t layerSeed() const noexcept { return layerSeed_; }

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
	 * @brief Clears every layer's accumulation target to `(0, 0, 0, 0)` and revealage target to
	 *        `(1, 0, 0, 0)`.
	 * @throws std::logic_error When the pass is invalid.
	 */
	void recordClear();

	/**
	 * @brief Clears the targets and records the two-pass-per-layer emit stage for @p draws.
	 * @param frame Camera and lights for this frame (the emit stage binds `FrameUniforms` at `b0`).
	 * @param draws Transparent draws; empty still records the clears.
	 * @throws std::logic_error When the pass is invalid or has no emit pipelines.
	 *
	 * For each layer the accumulation pass clears and draws with additive `(One, One)` blending
	 * into that layer's @ref accumulationTarget (attachment 1 receives the depth moment), and the
	 * revealage pass clears and draws with `(Zero, OneMinusSrcAlpha)` into its
	 * @ref revealageTarget. The emit info block carries the layer count, the current layer and
	 * @ref layerSeed so the fragments pick one stochastic layer. Each draw uses the same mesh,
	 * surface block and texture bindings in both passes, and the per-draw surface blocks are
	 * uploaded before the first pass opens (creating a resource inside a render pass is invalid).
	 * When a @p sharedDepth image was given at creation, both passes load it (never clear it) and
	 * depth-test `LessOrEqual` with depth writes off.
	 */
	void recordEmit(const FrameUniforms& frame, std::span<const WboitEmitDraw> draws);

	/**
	 * @brief The `RGBA16F` accumulation target of @p layer.
	 * @param layer Layer index, `0..layerCount()-1`; clamped to a valid layer.
	 *
	 * Attachment 0 holds rgb weighted colour and alpha weight; attachment 1 holds the weighted
	 * depth moment (`r`) that the layered resolve divides by the weight for a mean depth.
	 */
	[[nodiscard]] const RenderTarget& accumulationTarget(std::uint8_t layer = 0) const noexcept
	{
		return accumulation_[layer < accumulation_.size() ? layer : 0];
	}
	/** @brief The `RGBA16F` revealage target of @p layer (r is the product of `1 - alpha`). */
	[[nodiscard]] const RenderTarget& revealageTarget(std::uint8_t layer = 0) const noexcept
	{
		return revealage_[layer < revealage_.size() ? layer : 0];
	}
	/** @brief The resolved result target. */
	[[nodiscard]] const RenderTarget& resultTarget() const noexcept { return result_; }
	/** @brief The resolved colour image. */
	[[nodiscard]] Kld::HandleId resultImage() const noexcept { return result_.colorImage().id(); }

	/**
	 * @brief Resolves the pass-owned targets over @p background.
	 *
	 * One layer uses the single-bucket `wboit.resolve` module over layer 0's targets; more than
	 * one layer uses `wboit_resolve_layered.comp`, which sorts the non-empty layers by mean depth
	 * and composites them back to front.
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
	 *
	 * This explicit-image overload is the single-bucket resolve; the layered path resolves the
	 * pass-owned targets through @ref layerCount and the layered module.
	 */
	void record(Kld::HandleId background, Kld::HandleId accumulation, Kld::HandleId revealage);

private:
	struct Uniforms {
		float flipV = 0.0f;
		float targetTexelX = 0.0f;
		float targetTexelY = 0.0f;
		float layerCount = 1.0f;
	};
	static_assert(sizeof(Uniforms) == 16,
			"the WBOIT block must stay one 16-byte uniform block");

	/// @brief The emit info block (`WboitEmit` in `wboit_common.hlsl`): layer count, current
	///        layer, frame seed.
	struct EmitInfo {
		glm::fvec4 layerInfo { 1.0f, 0.0f, 0.0f, 0.0f };
	};
	static_assert(sizeof(EmitInfo) == 16,
			"the WBOIT emit info block must stay one 16-byte uniform block");

	/// @brief Shared emit-pass recorder; @p accumulate selects the blend state.
	void recordEmitPass(const RenderTarget& target, bool accumulate, std::size_t emitInfo,
			std::span<const WboitEmitDraw> draws, std::span<const Buffer> surfaceBuffers);
	/// @brief Records one single-layer resolve dispatch over explicit images.
	void recordSingle(Kld::HandleId background, Kld::HandleId accumulation,
			Kld::HandleId revealage);

	ResourceFactory* factory_ = nullptr;
	Lotte::ComputePipeline pipeline_;
	Lotte::ComputePipeline layeredPipeline_;
	Sampler sampler_;
	std::vector<RenderTarget> accumulation_;
	std::vector<RenderTarget> revealage_;
	RenderTarget result_;
	Buffer uniforms_;
	std::shared_ptr<Uniforms> uniformData_;
	ClipSpaceConventions conventions_;
	std::uint8_t layerCount_ = 1;
	std::uint32_t layerSeed_ = 0;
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
	/// @brief One emit info block per layer for the last @ref recordEmit.
	std::vector<Buffer> emitInfoBuffers_;
};

/// @brief The transparency pass name used by the roadmap; the implementation is @ref WboitPass.
using TransparencyPass = WboitPass;

} // namespace Gfx
} // namespace Lotte

#endif // LTEWBOITPASS_HPP
