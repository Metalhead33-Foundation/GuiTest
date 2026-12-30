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
 * @section lte_wboit_pass_one_pass One render pass per layer
 *
 * One `OpSetBlendState` is one state for every colour attachment, and that is enough for the
 * whole emit: `srcColor`/`dstColor` are `(One, One)` while `srcAlpha`/`dstAlpha` are
 * `(Zero, OneMinusSrcAlpha)`. The fragment writes its premultiplied weighted colour in `rgb` and
 * its **coverage in `a`**, so the colour channels add up (`rgb += colour * coverage * weight`)
 * while the alpha channel multiplies the coverage into the revealage product
 * (`a *= 1 - coverage`), and the weight sum lands in attachment 1 (`R16F`) through the same
 * additive colour factors. `recordEmit` therefore clears and draws the geometry once per layer:
 * attachment 0 `RGBA16F` (weighted colour, revealage), attachment 1 `R16F` (weight sum) and, with
 * more than one layer, attachment 2 `R16F` (the weighted depth moment the layered resolve sorts
 * by). A single-layer pass writes no moment at all: `10` bytes per pixel (`RGBA16F` + `R16F`)
 * instead of three `RGBA16F` targets.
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
#include <Lotte/GFX/LtePipelineCache.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/GFX/LteShaderLibrary.hpp>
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

/** @brief Optional precompiled SPIR-V resolve-shader overrides for @ref WboitPass. */
struct WboitShaderOverrides {
	/** @brief Optional single-layer resolve compute shader (defaults to `"wboit.resolve"`). */
	std::optional<ShaderBinary> resolveCompute;
	/** @brief Optional layered resolve compute shader (defaults to `"wboit_resolve_layered.comp"`). */
	std::optional<ShaderBinary> layeredResolveCompute;
	/** @brief Optional moment resolve compute shader (defaults to `"moment.resolve"`). */
	std::optional<ShaderBinary> momentResolveCompute;
};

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
	/// @brief Optional per-draw custom emit graphics pipeline (portals, lasers, spells).
	const Pipeline* customPipeline = nullptr;
	/// @brief Pipeline cache used when @ref customPipeline is non-null.
	GraphicsPipelineCache* pipelineCache = nullptr;
};

/** @brief Which order-independent transparency tier a @ref WboitPass runs (§5.6). */
enum class WboitTier : std::uint8_t {
	Weighted, ///< Weighted-blended OIT: the depth-weighted accumulation and revealage resolve.
	/**
	 * @brief Moment-based OIT: absorbance power moments and a transmittance-weighted colour pass.
	 *
	 * Two additive geometry passes and no layers: pass one accumulates the first four power
	 * moments of `tau = -ln(1 - alpha)` at the log-warped view depth, pass two adds
	 * `colour * alpha * T_before` weighted by the transmittance reconstructed from them, and
	 * the resolve composites that over the scene behind `exp(-b0)`. Correct occlusion ordering
	 * with no temporal noise and no atomics - the accurate tier above the weighted blend.
	 */
	Moment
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
	 * @brief Creates the two `RGBA16F` layer targets, the result target and the two resolves.
	 * @param factory Factory that records every create/destroy command.
	 * @param width Target width in pixels; must be non-zero.
	 * @param height Target height in pixels; must be non-zero.
	 * @param conventions Clip-space conventions of the resolve target.
	 * @param layers Layers per pixel, `1..Material::kWboitMaxLayers`; `1` is plain WBOIT.
	 * @param sharedDepth Externally owned depth image attached to the emit targets, or `0` for
	 *        depth-less emit targets. `HdrChain` passes the scene target's depth image.
	 * @param tier The transparency tier: @ref WboitTier::Weighted (the default) or
	 *        @ref WboitTier::Moment. The moment tier has no layers, so @p layers must be `1` with it.
	 * @throws std::invalid_argument When an extent is zero, @p layers is outside the range, or the
	 *        moment tier is asked for more than one layer.
	 *
	 * Each layer owns one target: attachment 0 `RGBA16F` clears to `(0, 0, 0, 1)` (no weighted
	 * colour, a revealage of `1` - "nothing in front"), attachment 1 `R16F` (the weight sum) and,
	 * only when @p layers is above one, attachment 2 `R16F` (the weighted depth moment) clear to
	 * zero. That is what @ref recordEmit and @ref recordClear leave behind when a frame has no
	 * transparent geometry.
	 */
	[[nodiscard]] static WboitPass create(ResourceFactory& factory, std::uint16_t width,
			std::uint16_t height, ClipSpaceConventions conventions = {},
			std::uint8_t layers = 1, Kld::HandleId sharedDepth = 0,
			WboitTier tier = WboitTier::Weighted);

	/** @brief Creates a @ref WboitPass with custom precompiled resolve compute shaders. */
	[[nodiscard]] static WboitPass create(ResourceFactory& factory, std::uint16_t width,
			std::uint16_t height, const WboitShaderOverrides& shaders,
			ClipSpaceConventions conventions = {},
			std::uint8_t layers = 1, Kld::HandleId sharedDepth = 0,
			WboitTier tier = WboitTier::Weighted);

	[[nodiscard]] bool isValid() const noexcept
	{
		const bool targetsValid = accumulation_.size() == static_cast<std::size_t>(layerCount_)
			&& accumulation_.front().isValid() && result_.isValid()
			&& (tier_ != WboitTier::Moment || moment_.isValid());
		if (!targetsValid) {
			return false;
		}
		if (tier_ == WboitTier::Moment) {
			return momentPipeline_.id() != 0;
		}
		return pipeline_.id() != 0 && layeredPipeline_.id() != 0;
	}

	/** @brief The tier this pass was created with. */
	[[nodiscard]] WboitTier tier() const noexcept { return tier_; }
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
	 * @brief Installs the emit pipeline for the pass's current layer count.
	 * @param accumulatePipeline Vertex layout + `lambert.vert` + `wboit_accumulate.frag` (one
	 *        layer) or `wboit_accumulate_layered.frag` (more than one).
	 * @throws std::invalid_argument When the pipeline has no shader binary.
	 * @throws std::logic_error When the pass is invalid or has no factory.
	 *
	 * The pipeline shares the vertex layout of the caller's meshes. Its fragment stage declares
	 * the frame block (`b0`), the surface block (`b1`), the emit block (`b2`: layer count, layer,
	 * seed, weight range, view direction), the base-colour map at slot 0, the metallic-roughness
	 * map at slot 1 and one sampler at slot 0.
	 */
	void setEmitPipeline(const Pipeline& accumulatePipeline);

	/**
	 * @brief Resolves and installs a custom emit pipeline from @p library and @p spec.
	 *
	 * Falls back to `"lambert.vert"` and `"wboit_accumulate.frag"` (or
	 * `"wboit_accumulate_layered.frag"` when layered) for omitted stages.
	 */
	void setEmitPipelineFromShaders(const ShaderLibrary& library,
									const Material::CustomShaderSpec& spec,
									std::vector<Kld::AttributeDescriptor> attributes,
									std::size_t stride);

	/**
	 * @brief Installs the moment tier's two emit pipelines.
	 * @param momentsPipeline Vertex layout + `lambert.vert` + `moment_emit.frag` (pass one).
	 * @param compositePipeline Vertex layout + `lambert.vert` + `moment_composite.frag` (pass two;
	 *        it samples the moment target at slot 2).
	 * @throws std::invalid_argument When either pipeline has no shader binary.
	 * @throws std::logic_error When the pass is invalid, has no factory, or is not the moment tier.
	 */
	void setMomentPipelines(const Pipeline& momentsPipeline, const Pipeline& compositePipeline);

	/** @brief True when the emit stage has its pipeline(s) installed for this tier. */
	[[nodiscard]] bool hasEmit() const noexcept
	{
		if (tier_ == WboitTier::Moment) {
			return momentEmitHandle_.id() != 0 && momentCompositeHandle_.id() != 0;
		}
		return emitHandle_.id() != 0;
	}

	/**
	 * @brief Sets the view-depth range the depth weight is normalised over.
	 * @param range Near and far planes (normally the camera's own).
	 * @param viewDirection Camera forward in world space, normalised here; the emit shaders
	 *        project the fragment onto it for the view-space depth.
	 *
	 * The default is `WboitWeightRange {}` (0 .. 100) and a `-z` view direction, which is what a
	 * pass created without a camera has to fall back to. An orthographic camera reads a sensible
	 * depth too, because the depth is a dot product, not a clip-space `w`.
	 */
	void setWeightRange(const Material::WboitWeightRange& range,
			const glm::vec3& viewDirection = glm::vec3(0.0f, 0.0f, -1.0f)) noexcept;

	/**
	 * @brief Clears every layer's target to `(0, 0, 0, 1)` in attachment 0 and zero in the weight
	 *        and moment attachments.
	 * @throws std::logic_error When the pass is invalid.
	 */
	void recordClear();

	/**
	 * @brief Clears each layer's target and records the emit stage for @p draws.
	 * @param frame Camera and lights for this frame (the emit stage binds `FrameUniforms` at `b0`).
	 * @param draws Transparent draws; empty still records the clears.
	 * @throws std::logic_error When the pass is invalid or has no emit pipeline.
	 *
	 * One pass per layer: the target clears and the geometry draws once with the
	 * `(One, One)` / `(Zero, OneMinusSrcAlpha)` blend state @ref setEmitPipeline's comment
	 * describes - the fragment's coverage rides in the alpha channel so the revealage accumulates
	 * multiplicatively while the colour and weight channels add. The emit info block carries the
	 * layer count, the current layer, @ref layerSeed and the weight range so the fragments pick
	 * one stochastic layer and compute the same weight the CPU reference does. The per-draw
	 * surface blocks are uploaded before the first pass opens (creating a resource inside a render
	 * pass is invalid). When a @p sharedDepth image was given at creation, the pass loads it
	 * (never clears it) and depth-tests `LessOrEqual` with depth writes off.
	 */
	void recordEmit(const FrameUniforms& frame, std::span<const WboitEmitDraw> draws);

	/**
	 * @brief The layer target of @p layer.
	 * @param layer Layer index, `0..layerCount()-1`; clamped to a valid layer.
	 *
	 * Attachment 0 is `RGBA16F`: premultiplied weighted colour in `rgb`, the revealage in `a`.
	 * Attachment 1 is `R16F`: the weight sum the resolve divides by. With more than one layer,
	 * attachment 2 is `R16F`: the weighted depth moment the layered resolve sorts by.
	 */
	[[nodiscard]] const RenderTarget& accumulationTarget(std::uint8_t layer = 0) const noexcept
	{
		return accumulation_[layer < accumulation_.size() ? layer : 0];
	}
	/**
	 * @brief The moment tier's moment target: `RGBA16F`, `b0..b3` of the absorbance moments.
	 *
	 * Valid only for @ref WboitTier::Moment; the weighted tier has no moment target.
	 */
	[[nodiscard]] const RenderTarget& momentTarget() const noexcept { return moment_; }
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
	 * @brief Resolves caller-supplied accumulation and weight images over @p background.
	 * @param background Opaque scene colour image.
	 * @param accumulation Layer target attachment 0: weighted colour in `rgb`, revealage in `a`.
	 * @param weight Layer target attachment 1: the weight sum.
	 * @throws std::logic_error When the pass is invalid.
	 *
	 * This explicit-image overload is the single-bucket resolve; the layered path resolves the
	 * pass-owned targets through @ref layerCount and the layered module.
	 */
	void record(Kld::HandleId background, Kld::HandleId accumulation, Kld::HandleId weight);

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
	///        layer, frame seed, then the weight range and the view direction.
	struct EmitInfo {
		glm::fvec4 layerInfo { 1.0f, 0.0f, 0.0f, 0.0f };
		glm::fvec4 weightRange { 0.0f, 100.0f, 0.0f, 0.0f };
		glm::fvec4 viewDirection { 0.0f, 0.0f, -1.0f, 0.0f };
	};
	static_assert(sizeof(EmitInfo) == 48,
			"the WBOIT emit info block must stay one 48-byte uniform block");

	/// @brief Records one layer's emit pass (clear, blend state, draw).
	void recordEmitPass(const RenderTarget& target, std::size_t emitInfo,
			std::span<const WboitEmitDraw> draws, std::span<const Buffer> surfaceBuffers);
	/// @brief Records one resolve dispatch over explicit images with @p pipeline.
	void recordSingle(Kld::HandleId pipeline, Kld::HandleId background,
			Kld::HandleId accumulation, Kld::HandleId third);

	/// @brief Records the moment tier's two geometry passes (moments, then colour).
	void recordMomentEmit(std::span<const WboitEmitDraw> draws,
			std::span<const Buffer> surfaceBuffers);
	/// @brief One emit pass over @p target: blend state, pipeline, the shared draw loop.
	///        @p sampledImage is bound at texture slot 2 when non-zero (the moment composite).
	void recordEmitDraws(const RenderTarget& target, Kld::HandleId pipeline, std::size_t emitInfo,
			std::span<const WboitEmitDraw> draws, std::span<const Buffer> surfaceBuffers,
			Kld::HandleId sampledImage = Kld::HandleId(0));

	ResourceFactory* factory_ = nullptr;
	WboitTier tier_ = WboitTier::Weighted;
	RenderTarget moment_;
	Lotte::ComputePipeline pipeline_;
	Lotte::ComputePipeline layeredPipeline_;
	/// @brief The moment tier's resolve (`moment.resolve`).
	Lotte::ComputePipeline momentPipeline_;
	Sampler sampler_;
	std::vector<RenderTarget> accumulation_;
	RenderTarget result_;
	Buffer uniforms_;
	std::shared_ptr<Uniforms> uniformData_;
	ClipSpaceConventions conventions_;
	std::uint8_t layerCount_ = 1;
	std::uint32_t layerSeed_ = 0;
	/// @brief The view-depth range and unit view direction the weight is normalised over.
	Material::WboitWeightRange weightRange_ {};
	glm::vec3 viewDirection_ { 0.0f, 0.0f, -1.0f };
	/// @brief The emit pipeline; the `Pipeline` owns the SPIR-V/attributes the handle points at.
	Pipeline emitPipeline_;
	Lotte::Pipeline emitHandle_;
	/// @brief The moment tier's two emit pipelines and their handles.
	Pipeline momentEmitPipeline_;
	Pipeline momentCompositePipeline_;
	Lotte::Pipeline momentEmitHandle_;
	Lotte::Pipeline momentCompositeHandle_;
	Sampler emitSampler_;
	/// @brief 1x1 white map bound when a draw names no base-colour/metallic-roughness texture.
	std::optional<Texture> emitWhiteFallback_;
	/// @brief Per-frame `FrameUniforms` upload and its payload (retained until submission).
	Buffer emitFrameBuffer_;
	std::shared_ptr<FrameUniforms> emitFrameData_;
	/// @brief Identity `ObjectUniforms` block bound at vertex slot `b4` for `lambert.vert`.
	Buffer emitObjectBuffer_;
	std::shared_ptr<ObjectUniforms> emitObjectData_;
	/// @brief Per-draw surface blocks for the last @ref recordEmit, kept alive until submission.
	std::vector<Buffer> emitSurfaceBuffers_;
	/// @brief Per-draw custom emit pipeline handles resolved before opening render passes.
	std::vector<Kld::HandleId> perDrawEmitPipelines_;
	/// @brief One emit info block per layer for the last @ref recordEmit.
	std::vector<Buffer> emitInfoBuffers_;
};

/// @brief The transparency pass name used by the roadmap; the implementation is @ref WboitPass.
using TransparencyPass = WboitPass;

} // namespace Gfx
} // namespace Lotte

#endif // LTEWBOITPASS_HPP
