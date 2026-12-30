#ifndef LTEPOSTCHAIN_HPP
#define LTEPOSTCHAIN_HPP
/**
 * @file LtePostChain.hpp
 * @brief The HDR chain of `docs/graphics/RENDERING_ROADMAP.md` §5.7 and §7.5: an `RGBA16F` scene
 *        target, bloom, the tonemap + CLUT composite and the full three-pass SMAA 1x resolve.
 *
 * Tier 2 is one change plus a discipline: the scene renders into an `RGBA16F` target, every
 * composite stays in linear radiance, and exactly one pass at the end turns that radiance into
 * display values. This file is that chain, and it is a *frame graph* rather than a function:
 *
 * ```text
 * scene (RGBA16F) -> bloom (mip chain) -> tonemap + CLUT (RGBA8U) -> AA -> output
 * ```
 *
 * @section lte_post_chain_order Why this order
 *
 * - **Bloom before the tonemap**, because a bright-pass threshold is a statement about radiance.
 *   Tonemapping first would make the threshold depend on the exposure setting.
 * - **Tonemap before the CLUT**, because a grading table is built for display-referred values
 *   (`GradeSettings::shade` says so and `LteColorGrading` owns that pass - this file reuses it
 *   rather than growing a second curve).
 * - **AA last**, because the alternative to MSAA is a spatial filter over the display-referred
 *   image: it finds edges by *luma* contrast, which only exists after the tonemap. (§3.2 records
 *   why MSAA is a `RenderTarget` decision; nothing here records a multisampled image.)
 *
 * @section lte_post_chain_cpu The CPU half, and why it exists
 *
 * `docs/graphics/RENDERING_ROADMAP.md` §1 refuses a technique whose CPU half cannot be tested
 * without a GPU, so every stage here has a device-free twin:
 *
 * | Stage | Reference | What it pins |
 * |---|---|---|
 * | bright pass | @ref Lotte::Gfx::bloomPrefilter | the soft-knee curve: below the threshold the contribution is exactly zero |
 * | mip chain + combine | @ref Lotte::Gfx::BloomPyramid | **energy**: a bright square's total output does not grow when the level count changes, it only spreads |
 * | tonemap + CLUT | `GradeSettings::shade` (`GFX/LteColorGrading.hpp`) | the curve, at fixed inputs |
 * | AA resolve | @ref Lotte::Gfx::smaaResolveImage / @ref Lotte::Gfx::smaaResolve | the full luma-edge SMAA 1x chain over the embedded AreaTex/SearchTex tables: flat areas are untouched, staircase edges are softened by the area weights |
 *
 * The energy property is the reason `BloomPyramid` is a class rather than a function: it is only
 * true if the downsample is an area average (a 2x2 box, which preserves the integral), the upsample
 * is a normalised tent (which preserves it again) and the combine is a convex weight pair. Change
 * any of the three and `UnitTests '[bloom]'` reports the gain.
 *
 * @section lte_post_chain_aa What the AA pass is, and is not
 *
 * `SmaaPass` is **full SMAA 1x**: three compute dispatches (luma edge detection into an
 * `RGBA8U` edge image, blending-weight calculation from the canonical AreaTex/SearchTex
 * lookups into an `RGBA8U` weight image, and neighborhood blending into the destination),
 * bracket-free because every stage writes a storage image. The AreaTex (160 x 560, RG8U)
 * and SearchTex (64 x 16, R8U) data live in `GFX/LteSmaaTableData.inc` with their MIT
 * attribution; `SmaaPass` uploads them once and `smaaResolveImage` reads the same bytes.
 *
 * The path is luma-edge SMAA 1x: no color/depth predication, no temporal 2x/4x subsampling
 * index (TAA is the temporal path), and no per-object blur. `SmaaSettings::maxBlend` stays for
 * source compatibility as a blend-strength scale (`0.5` = full SMAA; lower weakens the final
 * neighbourhood mix), while the standard search-step/corner/contrast knobs are exposed on the
 * same struct. The frame-graph node remains one `smaa` node, like the multi-dispatch `bloom`
 * node; it expands to the three dispatches.
 *
 * @section lte_post_chain_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | exposure, the tonemap curves, the CLUT fetch | `GradeSettings` + `ColorGradingPass` (`GFX/LteColorGrading.hpp`) | a second tonemap, a second 3D-texture fetch |
 * | the linear <-> display transform | `Material::linearToSrgb`, through `GradeSettings::shade` (`Material/LteShading.hpp`) | another sRGB curve |
 * | the scene/HDR targets and the pass brackets | `RenderTarget` / `RenderPassScope` (`GFX/LteRenderTarget.hpp`) | a second begin/end pair |
 * | the two-buffer requirement of a multi-pass filter | the down/up `RenderTarget` arrays - a pass never reads the target it writes, which is the rule `Gfx::PingPong` exists to state (`GFX/LtePingPong.hpp`, `docs/graphics/BLUR.md` §1) | a private swap flag |
 * | bilinear fetches with the clamped edge rule | `Elv::Util::bilinearSample` (`Elvavena/Util/Math/ElvInterpolation.hpp`) | a hand-written 4-tap lerp ladder |
 * | the SMAA edge/area lookup tables | canonical SMAA `AreaTex`/`SearchTex` byte arrays in `GFX/LteSmaaTableData.inc` (MIT, Jimenez et al.) and `ResourceFactory::createTexture2D` | a runtime area/pattern generator or a second LUT container |
 * | the order of the passes | `LinearFrameGraph` (`GFX/LteFrameGraph.hpp`), built by @ref Lotte::Gfx::HdrChain::buildPlan | a second scheduler |
 * | pipelines, samplers and payload lifetime | `ResourceFactory` (`GFX/LteResourceFactory.hpp`) | a second resource cache |
 * | the viewport rectangle | `ClipSpaceConventions::halRect` | a top-left/bottom-left conversion |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteClipSpaceConventions.hpp>
#include <Lotte/GFX/LteColorGrading.hpp>
#include <Lotte/GFX/LteFrameGraph.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/GFX/LteSsao.hpp>
#include <Lotte/GFX/LteScreenSpaceDisplacement.hpp>
#include <Lotte/GFX/LteFroxelFog.hpp>
#include <Lotte/GFX/LteTaa.hpp>
#include <Lotte/GFX/LteDepthHierarchy.hpp>
#include <Lotte/GFX/LteTransmission.hpp>
#include <Lotte/GFX/LteWboitPass.hpp>
#include <Lotte/GFX/LteOutlinePass.hpp>
#include <Lotte/GFX/LteDofPass.hpp>
#include <Lotte/GFX/LteBokehDof.hpp>
#include <Lotte/GFX/LteAutoExposure.hpp>
#include <Lotte/GFX/LteMotionBlurPass.hpp>
#include <Lotte/GFX/LteLensFlare.hpp>
#include <Lotte/GFX/LteGodRays.hpp>
#include <glm/glm.hpp>
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace Lotte {
namespace Gfx {


/**
 * @brief The bright pass and the mip chain's shape.
 *
 * The defaults are the "cheap and enormous" settings §5.7 describes: threshold at display white,
 * a soft knee so a surface crossing the threshold does not pop, and a small intensity because
 * bloom is added to the scene, not mixed with it.
 */
struct BloomSettings {
	/**
	 * @brief Brightness above which a texel contributes; below it the contribution is exactly zero.
	 *
	 * The threshold is in the camera's **exposed** (display-referred) units, not in scene nits:
	 * the bright pass multiplies the scene by the frame's exposure - `GradeSettings::exposure`
	 * times the 1x1 auto-exposure state when the chain measures one - before the test, and
	 * applies only the resulting dimensionless contribution ratio to the un-exposed radiance.
	 * So `threshold = 1.0` means "as bright as display white after exposure", the effective
	 * scene-radiance threshold is `threshold / exposure`, and stopping the camera down does stop
	 * a glow. The CPU twin is `bloomPrefilter(hdr, settings, exposure)`.
	 */
	float threshold = 1.0f;
	/// @brief Width of the soft knee in the same exposed units; `0` is a hard cut.
	float softKnee = 0.5f;
	/// @brief Multiplier applied to the composited result when it is added to the scene.
	float intensity = 0.05f;
	/// @brief Colour the bloom is tinted with; white is neutral.
	glm::fvec3 tint { 1.0f, 1.0f, 1.0f };
	/// @brief Levels in the chain, 1 to @ref MaximumLevels; level 0 is half resolution.
	std::uint8_t mipCount = 5;
	/** @brief Physically-inspired energy-preserving bright pass (normalises by luminance). */
	bool physical = false;

	/// @brief The largest chain the GPU pass allocates targets for.
	static constexpr std::uint8_t MaximumLevels = 8;
};

/**
 * @brief The bright pass, with the soft knee the shader implements.
 * @param hdr Linear HDR scene radiance (nits) of one texel.
 * @param settings Threshold and knee, in the camera's exposed units (@ref BloomSettings::threshold).
 * @param exposure The frame's exposure multiplier: `GradeSettings::exposure` times the 1x1
 *        auto-exposure state's `g`; `1` is an unexposed scene. Zero or negative exposes nothing,
 *        so nothing passes.
 * @return The colour that survives, already scaled by its contribution: `0` below the threshold.
 *
 * The curve is the standard soft-knee one: brightness is the largest channel of the *exposed*
 * colour `hdr * exposure`, the knee widens the transition into a quadratic, and the result is the
 * *un-exposed* input colour scaled by the dimensionless ratio
 * `max(soft, brightness - threshold) / brightness` - exposure cancels out of the ratio, so the
 * bloom contribution stays in scene radiance units and the effective scene-radiance threshold is
 * `threshold / exposure`. At `brightness == threshold` the contribution is exactly zero, which is
 * the property `[bloom]` pins; at `exposure == 1` this is the historical prefilter exactly.
 */
[[nodiscard]] MH_LOTTE_API glm::fvec3 bloomPrefilter(const glm::fvec3& hdr,
													 const BloomSettings& settings,
													 float exposure = 1.0f) noexcept;

/**
 * @brief The CPU reference of the bloom mip chain, and the energy contract it exists to prove.
 *
 * Level 0 is the bright pass at **half resolution** (one 2x2 area average of the bright-passed
 * source), and each further level halves again, exactly like the GPU targets @ref BloomPass
 * allocates. The composite walks back up: `acc = level[i]` for the topmost level, then
 * `acc = 0.5 * level[i] + 0.5 * upsample(acc)` for every level below, and a final bilinear
 * upsample to the source resolution.
 *
 * That construction conserves the integral: a 2x2 box average preserves the sum, a normalised
 * tent preserves it, and a convex combination of two equal-integral images preserves it - so the
 * composited energy is the bright-pass energy **for any level count**. That is §7.5's test, and it
 * is why the weights are `0.5/0.5` rather than a per-level curve.
 */
class MH_LOTTE_API BloomPyramid {
public:
	/// @brief An empty pyramid; @ref build produces a usable one.
	BloomPyramid() = default;

	/**
	 * @brief Runs the bright pass and the mip chain over one HDR image.
	 * @param hdr Row-major linear HDR texels (nits), `width * height` entries.
	 * @param width Source width in texels; must be non-zero.
	 * @param height Source height in texels; must be non-zero.
	 * @param settings Threshold, knee and level count; the threshold is in exposed units.
	 * @param exposure Exposure multiplier the bright pass applies before its threshold test
	 *        (`bloomPrefilter`); `1` is an unexposed scene.
	 * @return The pyramid; empty when the image or the dimensions are unusable.
	 */
	static BloomPyramid build(std::span<const glm::fvec3> hdr, std::uint32_t width,
							  std::uint32_t height, const BloomSettings& settings,
							  float exposure = 1.0f);

	/// @brief Source width the pyramid was built from.
	[[nodiscard]] std::uint32_t width() const noexcept { return width_; }
	/// @brief Source height the pyramid was built from.
	[[nodiscard]] std::uint32_t height() const noexcept { return height_; }
	/// @brief Number of levels; zero for an empty pyramid.
	[[nodiscard]] std::uint32_t levelCount() const noexcept
	{
		return static_cast<std::uint32_t>(levels_.size());
	}
	/// @brief Width of @p level, or zero when it does not exist.
	[[nodiscard]] std::uint32_t levelWidth(std::uint32_t level) const noexcept;
	/// @brief Height of @p level, or zero when it does not exist.
	[[nodiscard]] std::uint32_t levelHeight(std::uint32_t level) const noexcept;
	/// @brief Texels of @p level, row-major; empty when it does not exist.
	[[nodiscard]] std::span<const glm::fvec3> level(std::uint32_t level) const noexcept;
	/// @brief The bright-passed, composited image at the source resolution, before tint/intensity.
	[[nodiscard]] std::vector<glm::fvec3> composite() const;
	/// @brief @ref composite with @ref BloomSettings::intensity and @ref BloomSettings::tint applied.
	[[nodiscard]] std::vector<glm::fvec3> gradedComposite() const;
	/// @brief Sum of the composite's luminance: the number the level-count test compares.
	[[nodiscard]] float energy() const;
	/// @brief The settings the pyramid was built with.
	[[nodiscard]] const BloomSettings& settings() const noexcept { return settings_; }

private:
	/// @brief One resolution of the chain.
	struct Level {
		std::uint32_t width = 0;        ///< Level width in texels.
		std::uint32_t height = 0;       ///< Level height in texels.
		std::vector<glm::fvec3> texels; ///< Row-major payload.
	};

	std::vector<Level> levels_;
	BloomSettings settings_ {};
	std::uint32_t width_ = 0;
	std::uint32_t height_ = 0;
};

/// @brief Canonical SMAA AreaTex dimensions (RG8U, 160 x 560).
inline constexpr std::uint32_t SmaaAreaTexWidth = 160;
inline constexpr std::uint32_t SmaaAreaTexHeight = 560;
/// @brief Canonical SMAA SearchTex dimensions (R8U, 64 x 16).
inline constexpr std::uint32_t SmaaSearchTexWidth = 64;
inline constexpr std::uint32_t SmaaSearchTexHeight = 16;

/// @brief Raw AreaTex bytes (row-major RG8U, `SmaaAreaTexWidth * SmaaAreaTexHeight * 2`).
[[nodiscard]] MH_LOTTE_API std::span<const std::uint8_t> smaaAreaTexels() noexcept;
/// @brief Raw SearchTex bytes (row-major R8U, `SmaaSearchTexWidth * SmaaSearchTexHeight`).
[[nodiscard]] MH_LOTTE_API std::span<const std::uint8_t> smaaSearchTexels() noexcept;

/** @brief The full SMAA 1x resolve's constants, in the layout the compute blocks expect. */
struct SmaaSettings {
	/// @brief Luma delta threshold for edge detection (`SMAA_THRESHOLD`, reference default 0.1).
	float threshold = 0.1f;
	/// @brief Local-contrast adaptation factor (`SMAA_LOCAL_CONTRAST_ADAPTATION_FACTOR`).
	float localContrastAdaptationFactor = 2.0f;
	/// @brief Orthogonal edge-search limit (`16` is the reference Medium/High setting).
	std::uint32_t maxSearchSteps = 16;
	/// @brief Diagonal edge-search limit (`8` is the reference Medium/High setting).
	std::uint32_t maxSearchStepsDiagonal = 8;
	/// @brief Corner-rounding percentage (`SMAA_CORNER_ROUNDING`, 25 is the reference default).
	float cornerRounding = 25.0f;
	/**
	 * @brief Blend-strength scale; `0.5` is full SMAA and lower values weaken the resolve.
	 *
	 * The previous one-pass morphological resolve interpreted this as its largest blend in
	 * `[0, 0.5]`. Full SMAA keeps the field for caller compatibility: the uniform block maps
	 * `maxBlend / 0.5` to a `[0, 1]` scale applied to the final neighbourhood blend.
	 */
	float maxBlend = 0.5f;
};

/**
 * @brief The full SMAA 1x image reference: luma edges -> Area/Search weights -> neighbourhood blend.
 * @param ldr Row-major display-referred texels, `width * height` entries.
 * @param width Image width in texels.
 * @param height Image height in texels.
 * @param settings The same thresholds/search limits/corner rounding the compute passes use.
 * @return The resolved image, row-major, with the same extents as @p ldr.
 *
 * The CPU twin uses the embedded canonical AreaTex/SearchTex data and
 * `Elv::Util::bilinearSample` for the clamped bilinear fetches. It is intentionally
 * unoptimised and is meant for tests and reference comparisons, not per-frame use.
 */
[[nodiscard]] MH_LOTTE_API std::vector<glm::fvec3> smaaResolveImage(
	std::span<const glm::fvec3> ldr, std::uint32_t width, std::uint32_t height,
	const SmaaSettings& settings = {});

/**
 * @brief The AA pass's single-pixel CPU reference.
 * @param ldr Row-major display-referred texels, `width * height` entries.
 * @param width Image width in texels.
 * @param height Image height in texels.
 * @param x Column of the pixel to resolve; coordinates outside the image are clamped.
 * @param y Row of the pixel to resolve.
 * @param settings Threshold and full SMAA quality settings.
 * @return The resolved colour; the input pixel itself when the neighbourhood is flat.
 *
 * Convenience wrapper over @ref smaaResolveImage for callers that inspect one pixel. Flat
 * regions remain bit-for-bit unchanged because no edge reaches them.
 */
[[nodiscard]] MH_LOTTE_API glm::fvec3 smaaResolve(std::span<const glm::fvec3> ldr,
												  std::uint32_t width, std::uint32_t height,
												  std::uint32_t x, std::uint32_t y,
												  const SmaaSettings& settings) noexcept;

/// @brief The bloom shaders' per-level block: one texel, the bright-pass curve, the combine weight.
struct BloomUniforms {
	glm::fvec2 texelSize { 1.0f, 1.0f }; ///< One texel of the level's *source*.
	float threshold = 1.0f;              ///< Bright-pass threshold, in exposed units.
	float softKnee = 0.5f;               ///< Bright-pass knee width, in exposed units.
	float weight = 0.5f;                 ///< Weight of the current level in the combine.
	float physical = 0.0f;               ///< 1 selects the luminance-normalised prefilter.
	/// @brief `GradeSettings::exposure` the prefilter multiplies in before its threshold test.
	float exposure = 1.0f;
	/// @brief 1 samples the 1x1 exposure state image (slot 1) and multiplies its `g` in.
	float autoExposure = 0.0f;
	/// @brief x/y one destination texel, z/w destination size: the dispatch's own grid.
	glm::fvec4 targetRect { 1.0f, 1.0f, 1.0f, 1.0f };
};
static_assert(sizeof(BloomUniforms) == 48, "the bloom block must stay one 48-byte uniform block");

/**
 * @brief Records the bloom mip chain into one `RGBA16F` target pair per level.
 *
 * Move-only, like every recorder here: the proxies own Kaldi handles and record their own destroy
 * commands. Created once per target size, then @ref record is called every frame.
 */
class MH_LOTTE_API BloomPass {
public:
	/** @brief Creates an empty, invalid pass. */
	BloomPass();
	~BloomPass();
	BloomPass(const BloomPass&) = delete;
	BloomPass& operator=(const BloomPass&) = delete;
	BloomPass(BloomPass&&) noexcept;
	BloomPass& operator=(BloomPass&&) noexcept;

	/**
	 * @brief Records the pipelines, the sampler, the per-level targets and their blocks.
	 * @param factory Factory that records every create/destroy command.
	 * @param width Scene width in pixels; must be non-zero.
	 * @param height Scene height in pixels; must be non-zero.
	 * @param settings Threshold, knee and level count.
	 * @return The pass.
	 * @throws std::invalid_argument When an extent is zero.
	 */
	static BloomPass create(ResourceFactory& factory, std::uint16_t width, std::uint16_t height,
							const BloomSettings& settings = {});

	/** @brief True when the three pipelines and the level 0 target exist. */
	[[nodiscard]] bool isValid() const noexcept { return prefilterPipeline_.id() != 0; }
	/** @brief Number of levels the pass allocated (clamped from @ref BloomSettings::mipCount). */
	[[nodiscard]] std::uint8_t levelCount() const noexcept { return levelCount_; }
	/** @brief Width of @p level in pixels, or zero when it does not exist. */
	[[nodiscard]] std::uint16_t levelWidth(std::uint8_t level) const noexcept;
	/** @brief Height of @p level in pixels, or zero when it does not exist. */
	[[nodiscard]] std::uint16_t levelHeight(std::uint8_t level) const noexcept;
	/** @brief The composited colour image recorded by the last @ref record, or `0`. */
	[[nodiscard]] Kld::HandleId bloomTexture() const noexcept { return bloomTexture_; }

	/**
	 * @brief Records the whole chain: one bright pass, `levelCount - 1` downsamples, then the
	 *        combine walk back up.
	 * @param scene The HDR scene's colour image (a render target's colour image, or a texture).
	 * @param exposure The frame's `GradeSettings::exposure`: the bright pass multiplies it into
	 *        the scene before its threshold test, so @ref BloomSettings::threshold is in exposed
	 *        units and stopping down raises the scene-radiance threshold.
	 * @param exposureImage Optional 1x1 `RGBA32F` image whose `g` is an auto-exposure multiplier
	 *        (`AutoExposurePass::exposureImage()`); `0` multiplies `exposure` alone, and the
	 *        pass's neutral fallback is bound at the exposure slot.
	 * @return The scene-plus-bloom composite's handle; its size is the scene's.
	 * @throws std::logic_error When the pass is invalid.
	 *
	 * The mip chain stores only the bright contribution. The final pass mixes the original scene
	 * with that contribution by @ref BloomSettings::intensity, so the tonemap receives the complete
	 * radiance image rather than just the glow.
	 */
	Kld::HandleId record(Kld::HandleId scene, float exposure = 1.0f,
						 Kld::HandleId exposureImage = 0);

private:
	/// @brief The heap block the create commands keep pointers into until submission.
	struct Layout;
	/// @brief Records one fullscreen pass for @p level, reading one or two sources.
	///
	/// @p pipeline selects the stage: `0` prefilter (the scene plus the exposure image), `1`
	/// downsample (the previous level), `2` combine (the level and the accumulator). The number is
	/// the index into the three pipelines, so `record` names the walk rather than the shader; slot
	/// 1 is bound exactly for the two stages whose layouts declare it (`0` and `2`).
	void recordLevel(std::uint8_t level, std::uint8_t pipeline, Kld::HandleId source0,
					 Kld::HandleId source1);

	ResourceFactory* factory_ = nullptr;
	Lotte::ComputePipeline prefilterPipeline_;
	Lotte::ComputePipeline downsamplePipeline_;
	Lotte::ComputePipeline combinePipeline_;
	/// @brief Level targets of the downsample walk; the combine walk reads them.
	std::array<RenderTarget, BloomSettings::MaximumLevels> downPoly_;
	/// @brief Level targets of the combine walk; each holds one level's accumulated result.
	std::array<RenderTarget, BloomSettings::MaximumLevels> upPoly_;
	Sampler sampler_;
	/// @brief One 48-byte block per level; created once, so a frame allocates no buffer.
	std::array<Buffer, BloomSettings::MaximumLevels> buffers_;
	std::array<std::shared_ptr<BloomUniforms>, BloomSettings::MaximumLevels> bufferData_;
	/// @brief Neutral 1x1 exposure image bound at the prefilter's slot 1 when none is supplied.
	std::optional<Texture> fallbackExposure_;
	/// @brief Backing store of @ref fallbackExposure_ (`r` 0.18 luminance, `g` 1 exposure).
	std::array<float, 4> fallbackExposurePixels_ { 0.18f, 1.0f, 0.0f, 0.0f };
	/// @brief Full-resolution scene-plus-bloom image the tonemap reads.
	RenderTarget composite_;
	Buffer compositeBuffer_;
	std::shared_ptr<BloomUniforms> compositeData_;
	std::uint8_t levelCount_ = 0;
	Kld::HandleId bloomTexture_ = 0;
};

/**
 * @brief Records the full three-pass SMAA 1x resolve into a storage image.
 *
 * `record` dispatches three compute grids: luma edge detection into an internal `RGBA8U`
 * target, blending-weight calculation from the embedded AreaTex/SearchTex tables into a
 * second `RGBA8U` target, and neighborhood blending from the source + weights into
 * @p destination. The destination must be a storage-capable image (a `RenderTarget`
 * colour attachment qualifies; see `GFX/LteRenderTarget.hpp`).
 *
 * The pass is luma-edge SMAA 1x: no color/depth predication and no temporal 2x/4x
 * subsampling (`subsampleIndices` is zero). The settings and the CPU twin
 * @ref smaaResolveImage use the same lookup tables.
 */
class MH_LOTTE_API SmaaPass {
public:
	/** @brief Creates an empty, invalid pass. */
	SmaaPass();
	~SmaaPass();
	SmaaPass(const SmaaPass&) = delete;
	SmaaPass& operator=(const SmaaPass&) = delete;
	SmaaPass(SmaaPass&&) noexcept;
	SmaaPass& operator=(SmaaPass&&) noexcept;

	/**
	 * @brief Records the three pipelines, the LUT textures, the intermediate targets and the block.
	 * @param factory Factory that records the create/destroy commands.
	 * @param width Width of the display-referred source in pixels; must be non-zero.
	 * @param height Height of the display-referred source in pixels; must be non-zero.
	 * @param settings Edge/search/corner settings and blend scale.
	 * @param conventions Clip-space conventions of the target (kept for API compatibility).
	 * @return The pass.
	 * @throws std::invalid_argument When an extent is zero.
	 *
	 * The extents are a creation parameter rather than a `record` argument because they are a
	 * property of the *source the caller keeps*, and because the block they fill is then uploaded
	 * once instead of once per frame.
	 */
	static SmaaPass create(ResourceFactory& factory, std::uint16_t width, std::uint16_t height,
						   const SmaaSettings& settings = {},
						   ClipSpaceConventions conventions = {});

	/** @brief True when all three pipelines, the LUTs and the intermediate targets exist. */
	[[nodiscard]] bool isValid() const noexcept;
	/** @brief The final neighborhood-blend compute pipeline handle. */
	[[nodiscard]] Kld::HandleId pipeline() const noexcept { return blendPipeline_.id(); }
	/** @brief The luma edge-detection pipeline handle. */
	[[nodiscard]] Kld::HandleId edgePipeline() const noexcept { return edgePipeline_.id(); }
	/** @brief The blending-weight pipeline handle. */
	[[nodiscard]] Kld::HandleId weightsPipeline() const noexcept { return weightsPipeline_.id(); }
	/** @brief The final neighborhood-blending pipeline handle. */
	[[nodiscard]] Kld::HandleId blendPipeline() const noexcept { return blendPipeline_.id(); }
	/** @brief The settings the pass was built from. */
	[[nodiscard]] const SmaaSettings& settings() const noexcept { return settings_; }
	/** @brief Internal `RGBA8U` luma-edge target. */
	[[nodiscard]] const RenderTarget& edgesTarget() const noexcept { return edges_; }
	/** @brief Internal `RGBA8U` blending-weight target. */
	[[nodiscard]] const RenderTarget& weightsTarget() const noexcept { return weights_; }
	/** @brief The embedded AreaTex (160 x 560, RG8U) bound by the weights pass. */
	[[nodiscard]] Kld::HandleId areaTexture() const noexcept { return areaTexture_.id(); }
	/** @brief The embedded SearchTex (64 x 16, R8U) bound by the weights pass. */
	[[nodiscard]] Kld::HandleId searchTexture() const noexcept { return searchTexture_.id(); }

	/**
	 * @brief Records one full SMAA resolve: edge -> weights -> blend.
	 * @param source Display-referred colour image to resolve (a render target's colour image).
	 * @param destination Storage-capable destination image (a render target's colour image).
	 * @throws std::logic_error When the pass is invalid.
	 */
	void record(Kld::HandleId source, Kld::HandleId destination);

private:
	/// @brief The 48-byte block all three SMAA compute shaders read.
	struct Uniforms {
		glm::fvec2 texelSize { 1.0f, 1.0f };              ///< One source texel.
		float flipV = 1.0f;                              ///< 1 uses the post-chain y-down convention.
		float blendScale = 1.0f;                         ///< 1 at maxBlend 0.5; lower weakens blending.
		float threshold = 0.1f;                          ///< Edge threshold.
		float localContrastAdaptationFactor = 2.0f;       ///< Edge contrast adaptation.
		float cornerRounding = 25.0f;                    ///< Corner rounding percentage.
		float pad0 = 0.0f;                               ///< Alignment pad.
		std::uint32_t maxSearchSteps = 16;               ///< Orthogonal search limit.
		std::uint32_t maxSearchStepsDiagonal = 8;        ///< Diagonal search limit.
		std::uint32_t pad1 = 0;                          ///< Alignment pad.
		std::uint32_t pad2 = 0;                          ///< Alignment pad.
	};
	static_assert(sizeof(Uniforms) == 48, "the SMAA block must stay one 48-byte uniform block");

	ResourceFactory* factory_ = nullptr;
	Lotte::ComputePipeline edgePipeline_;
	Lotte::ComputePipeline weightsPipeline_;
	Lotte::ComputePipeline blendPipeline_;
	Sampler sampler_;
	Texture areaTexture_;
	Texture searchTexture_;
	RenderTarget edges_;
	RenderTarget weights_;
	Buffer uniforms_;
	std::shared_ptr<Uniforms> uniformData_;
	/// @brief The source extents the targets and block were built from.
	std::uint32_t width_ = 0;
	std::uint32_t height_ = 0;
	SmaaSettings settings_ {};
	ClipSpaceConventions conventions_;
};


/** @brief FXAA constants, in the layout the shader's uniform block expects. */
struct FxaaSettings {
	/// @brief Relative luma-contrast threshold below which a neighbourhood is left untouched.
	float threshold = 0.1f;
	/// @brief Absolute luma-contrast floor, so a dark region is not treated as an edge.
	float thresholdMin = 0.0312f;
	/// @brief Largest blend applied towards the chosen neighbour, in `[0, 0.5]`.
	float maxBlend = 0.5f;
};

/**
 * @brief The FXAA CPU reference: one display-referred pixel from its four cardinal neighbours.
 * @param ldr Row-major display-referred texels, `width * height` entries.
 * @param width Image width in texels.
 * @param height Image height in texels.
 * @param x Column of the pixel to resolve; coordinates outside the image are clamped.
 * @param y Row of the pixel to resolve.
 * @param settings Thresholds and maximum blend.
 * @return The resolved colour; the input pixel itself when the neighbourhood is flat or sub-threshold.
 *
 * The rule is the one `fxaa.comp.hlsl` implements: compare the centre with its four cardinal
 * neighbours, take their Rec. 709 luma range, classify the edge axis from the second difference,
 * choose the neighbour with the larger luma difference, and blend towards it by
 * `clamp01(difference / range) * clamp01(maxBlend)`. It is the cheap luma-edge FXAA family, not a
 * temporal or subpixel-coverage filter.
 */
[[nodiscard]] MH_LOTTE_API glm::fvec3 fxaaResolve(std::span<const glm::fvec3> ldr,
												  std::uint32_t width, std::uint32_t height,
												  std::uint32_t x, std::uint32_t y,
												  const FxaaSettings& settings) noexcept;

/**
 * @brief Records the one-pass FXAA resolve from a display-referred image into the open pass.
 *
 * Same contract as @ref SmaaPass - `record` draws three vertices and the caller brackets it with its
 * output target's pass.
 */
class MH_LOTTE_API FxaaPass {
public:
	/** @brief Creates an empty, invalid pass. */
	FxaaPass();
	~FxaaPass();
	FxaaPass(const FxaaPass&) = delete;
	FxaaPass& operator=(const FxaaPass&) = delete;
	FxaaPass(FxaaPass&&) noexcept;
	FxaaPass& operator=(FxaaPass&&) noexcept;

	/**
	 * @brief Records the pipeline, the sampler and the FXAA block.
	 * @param factory Factory that records the create/destroy commands.
	 * @param width Width of the display-referred source in pixels; must be non-zero.
	 * @param height Height of the display-referred source in pixels; must be non-zero.
	 * @param settings Thresholds and maximum blend.
	 * @param conventions Clip-space conventions of the target; the vertex stage needs the y sign.
	 * @return The pass.
	 * @throws std::invalid_argument When an extent is zero.
	 */
	static FxaaPass create(ResourceFactory& factory, std::uint16_t width, std::uint16_t height,
						   const FxaaSettings& settings = {},
						   ClipSpaceConventions conventions = {});

	/** @brief True when the pipeline exists. */
	[[nodiscard]] bool isValid() const noexcept { return pipeline_.id() != 0; }
	/** @brief The compute pipeline handle the pass binds. */
	[[nodiscard]] Kld::HandleId pipeline() const noexcept { return pipeline_.id(); }
	/** @brief The settings the block was built from. */
	[[nodiscard]] const FxaaSettings& settings() const noexcept { return settings_; }

	/**
	 * @brief Records one FXAA resolve dispatch.
	 * @param source Display-referred colour image to resolve (a render target's colour image).
	 * @param destination Storage-capable destination image (a render target's colour image).
	 * @throws std::logic_error When the pass is invalid.
	 */
	void record(Kld::HandleId source, Kld::HandleId destination);

private:
	/// @brief The block the shader reads, std140-aligned to 32 bytes.
	struct Uniforms {
		glm::fvec2 texelSize { 1.0f, 1.0f };   ///< One texel of the source.
		float threshold = 0.1f;                ///< Relative luma threshold.
		float thresholdMin = 0.0312f;          ///< Absolute luma floor.
		float maxBlend = 0.5f;                 ///< Largest blend applied.
		float flipV = 0.0f;                    ///< 1 flips the sampled v (the resolve always does).
		float padding[2] { 0.0f, 0.0f };       ///< Keeps the block 32 bytes.
	};
	static_assert(sizeof(Uniforms) == 32, "the FXAA block must stay one 32-byte uniform block");

	ResourceFactory* factory_ = nullptr;
	Lotte::ComputePipeline pipeline_;
	Sampler sampler_;
	Buffer uniforms_;
	std::shared_ptr<Uniforms> uniformData_;
	/// @brief The source extents the dispatch grid is computed from.
	std::uint32_t width_ = 0;
	std::uint32_t height_ = 0;
	FxaaSettings settings_ {};
	ClipSpaceConventions conventions_;
};

/** @brief Which anti-aliasing resolve the chain records after the tonemap. */
enum class AntialiasMode : std::uint8_t {
	None,  ///< No AA pass; the tonemap writes straight into the output target.
	Smaa,  ///< Full three-pass SMAA 1x (`SmaaPass`, AreaTex/SearchTex LUTs).
	Fxaa   ///< Luma-edge FXAA (`FxaaPass`).
};

/** @brief The chain's shape: the scene extents and the two stage settings. */
struct HdrChainDescription {
	/// @brief Scene width in pixels; must be non-zero.
	std::uint16_t width = 0;
	/// @brief Scene height in pixels; must be non-zero.
	std::uint16_t height = 0;
	/**
	 * @brief Multisample count for the scene target (`1` = single-sample).
	 *
	 * When above one, @ref HdrChain::resolve records the scene target's colour and depth
	 * resolves before any post stage samples `sceneTarget().colorImage()` or
	 * `sceneTarget().depthImage()`, so SSAO, TAA, fog and the other depth consumers see the
	 * resolved single-sample images. Requires a Kaldi device that supports depth resolve for
	 * Vulkan; GL and Direct3D resolve depth directly.
	 */
	std::uint8_t sceneSamples = 1;
	/**
	 * @brief Depth (or combined depth-stencil) format for @ref HdrChain::sceneTarget().
	 *
	 * Defaults to `DEPTH_COMPONENT24`. Select `DEPTH24_STENCIL8` or `DEPTH32F_STENCIL8` when the
	 * scene pass needs hardware stencil for masks, outlines, decals, or opt-in stencil portals.
	 */
	Kld::TextureFormat sceneDepthFormat = Kld::TextureFormat::DEPTH_COMPONENT24;
	/**
	 * @brief Texel format of the display-referred LDR target (the AA source); `RGBA8U` by default.
	 *
	 * `RGB10A2U` opts the chain's LDR stage into a 10-bit output - the matching choice to a 10-bit
	 * presentation (`HalCapabilities::presentationFormat`). Set @ref GradeSettings::ditherDepth to
	 * @ref DitherDepth::TenBit alongside it so the dither step matches the target, and check
	 * `HalCapabilities::supportsTenBitStorageImage`: every pass of the chain writes its
	 * destination through a storage image.
	 */
	Kld::TextureFormat outputFormat = Kld::TextureFormat::RGBA8U;
	/// @brief Bright-pass and mip-chain settings.
	BloomSettings bloom;
	/// @brief AA resolve settings for the full SMAA 1x pass.
	SmaaSettings smaa;
	/// @brief AA resolve settings for the FXAA pass.
	FxaaSettings fxaa;
	/// @brief Optional pre-TAA bounded fog composite; disabled by default.
	FogSettings fog;
	/// @brief Optional pre-bloom temporal resolve; disabled by default.
	TaaSettings taa;
	/// @brief Which AA resolve to record; defaults to full SMAA 1x.
	AntialiasMode antialias = AntialiasMode::Smaa;
	/// @brief Optional normal/depth AO stage before bloom.
	SsaoSettings ao;
	/// @brief Enables @ref ao; kept separate because `SsaoSettings` is the shared reference shape.
	bool aoEnabled = false;
	/// @brief When true, evaluates SSAO at half resolution with a depth-aware bilateral upsample.
	bool aoHalfResolution = false;
	/// @brief Optional Screen Space Displacement stage running before SSAO/transmission/fog.
	ScreenSpaceDisplacementSettings screenSpaceDisplacement;
	/// @brief Optional bounded screen-space transmission/refraction resolve before bloom.
	TransmissionSettings transmission;
	/// @brief Enables @ref transmission and its resolved scene-colour target.
	bool transmissionEnabled = false;
	/// @brief Allocates the two-channel GPU Hi-Z chain (`DepthHierarchyPass`) even when
	///        @ref transmissionEnabled is false (for live occlusion culling or SSR).
	bool depthHierarchyEnabled = false;
	/// @brief Optional weighted-blended OIT resolve before fog/TAA; disabled by default.
	bool wboitEnabled = false;
	/// @brief WBOIT layers per pixel, `1..Material::kWboitMaxLayers` (`Material/LteTransparency.hpp`).
	///
	/// `1` is the plain single-bucket WBOIT; `2` or `3` enables the stochastic layered variant
	/// (`WboitPass` picks a layer per fragment with `Material::wboitLayerIndex` and composites the
	/// layers by mean depth). Ignored when @ref wboitEnabled is false.
	std::uint8_t wboitLayers = 1;
	/**
	 * @brief Which transparency tier the OIT stage runs: weighted-blended (the default) or
	 *        moment-based.
	 *
	 * @ref WboitTier::Moment is the accurate tier above the weighted blend: two additive
	 * geometry passes over absorbance power moments, no layers (so @ref wboitLayers must stay
	 * `1` with it) and a reconstructed transmittance in the resolve.
	 */
	WboitTier wboitTier = WboitTier::Weighted;
	/// @brief Optional selection-outline composite before bloom; disabled by default.
	///
	/// The caller fills `HdrChain::outline()`'s mask target before @ref HdrChain::resolve; the
	/// mask is depth-tested against the scene depth in the mask pass, and the composite tints its
	/// inner silhouette boundary over the resolved scene colour.
	bool outlineEnabled = false;
	/// @brief Selection-outline colour, opacity and thickness (`OutlineSettings`).
	OutlineSettings outline;
	/// @brief Optional bounded depth-of-field after TAA; disabled by default.
	DofSettings dof;
	/// @brief Enables @ref dof.
	bool dofEnabled = false;
	/// @brief Optional near/far bokeh depth of field after DOF; disabled by default.
	BokehSettings bokeh;
	/// @brief Enables @ref bokeh.
	bool bokehEnabled = false;
	/// @brief Optional per-pixel motion blur after TAA/DOF; disabled by default.
	MotionBlurSettings motionBlur;
	/// @brief Enables @ref motionBlur when a velocity texture is supplied to @ref HdrChain::resolve.
	bool motionBlurEnabled = false;
	/// @brief Optional additive image-space lens flare over the resolved `ScreenFlare` list.
	LensFlareLookSettings lensFlare;
	/// @brief Enables @ref lensFlare when @ref HdrChain::resolve receives a non-empty flare list.
	bool lensFlareEnabled = false;
	/// @brief Optional screen-space light shafts (crepuscular rays) before bloom.
	GodRaySettings godRays;
	/// @brief Optional histogram auto exposure measured before bloom; disabled by default.
	ExposureSettings autoExposure;
};

/**
 * @brief External scene images passed to @ref HdrChain::resolveWithInputs().
 *
 * Allows a caller outside the forward @ref HdrChain::sceneTarget() (such as @ref DeferredPass)
 * to reuse the entire HDR post-processing chain without allocating a duplicate resolve pass.
 * Optional attachments may be @c 0; stages that require a missing attachment are skipped.
 */
struct HdrSceneInputs {
	/** @brief Linear HDR scene colour image; must be non-zero. */
	Kld::HandleId colour = 0;
	/** @brief Scene hardware depth image (`0` skips depth-dependent stages). */
	Kld::HandleId depth = 0;
	/** @brief Geometric world-normal image (`0` skips SSD and SSAO). */
	Kld::HandleId normal = 0;
	/** @brief Forward ambient-only irradiance image (`0` skips SSD and SSAO). */
	Kld::HandleId ambient = 0;
	/** @brief Surface/displacement auxiliary image (`0` skips SSD). */
	Kld::HandleId surface = 0;
};

/**
 * @brief The HDR chain: the scene target, bloom, the tonemap composite and the AA resolve.
 *
 * ```cpp
 * Gfx::HdrChain chain = Gfx::HdrChain::create(factory, { 1280, 720 });
 * // ... per frame
 * forward.record(chain.sceneTarget(), frame, surface, mesh, range);   // HDR radiance
 * chain.resolve(grade, outputTarget, lutHandle);                      // bloom -> tonemap -> AA
 * ```
 *
 * The scene pass belongs to the caller (`ForwardPass`, or any other recorder) because *what* is
 * drawn is not the chain's business; @ref buildPlan still describes it, so the graph an application
 * reads is the whole frame and not three quarters of one.
 */
class MH_LOTTE_API HdrChain {
public:
	/** @brief Creates an empty, invalid chain. */
	HdrChain();
	~HdrChain();
	HdrChain(const HdrChain&) = delete;
	HdrChain& operator=(const HdrChain&) = delete;
	HdrChain(HdrChain&&) noexcept;
	HdrChain& operator=(HdrChain&&) noexcept;

	/**
	 * @brief Creates the scene and LDR targets and the three passes.
	 * @param factory Factory that records every create/destroy command.
	 * @param description Extents and stage settings.
	 * @return The chain.
	 * @throws std::invalid_argument When an extent is zero.
	 */
	static HdrChain create(ResourceFactory& factory, const HdrChainDescription& description);

	/** @brief True when the scene target and every pass exist. */
	[[nodiscard]] bool isValid() const noexcept
	{
		return scene_.isValid() && bloom_.isValid() && grade_.isValid() && smaa_.isValid()
			&& fxaa_.isValid()
			&& (!description_.fog.enabled || (fog_.isValid() && fogTarget_.isValid()))
			&& (!description_.taa.enabled || taa_.isValid())
			&& (!description_.depthHierarchyEnabled || depthHierarchy_.isValid())
			&& (!description_.transmissionEnabled
				|| (transmission_.isValid() && transmissionTarget_.isValid()
					&& transmissionSurface_.isValid() && depthHierarchy_.isValid()))
		&& (!description_.wboitEnabled || wboit_.isValid())
		&& (!description_.outlineEnabled || outline_.isValid())
		&& (!description_.dofEnabled || dof_.isValid())
		&& (!description_.bokehEnabled || bokeh_.isValid())
		&& (!description_.autoExposure.enabled || autoExposure_.isValid())
		&& (!description_.motionBlurEnabled || (motionBlur_.isValid() && velocity_.isValid()))
		&& (!description_.lensFlareEnabled || lensFlare_.isValid())
		&& (!description_.godRays.enabled || godRays_.isValid())
		&& (!description_.screenSpaceDisplacement.enabled || ssd_.isValid());
	}
	/** @brief The `RGBA16F` target the opaque scene pass renders into. */
	[[nodiscard]] const RenderTarget& sceneTarget() const noexcept { return scene_; }
	/** @brief The transmissive-surface G-buffer target (same MRT layout plus depth). */
	[[nodiscard]] const RenderTarget& transmissionSurfaceTarget() const noexcept
	{
		return transmissionSurface_;
	}
	/** @brief The `RGBA8U` intermediate the tonemap writes and the AA pass reads. */
	[[nodiscard]] const RenderTarget& ldrTarget() const noexcept { return ldr_; }
	/** @brief The composited bloom image recorded by the last @ref resolve, or `0`. */
	[[nodiscard]] Kld::HandleId bloomTexture() const noexcept { return bloom_.bloomTexture(); }
	/** @brief The bloom pass, for a caller that wants its extents or its level count. */
	[[nodiscard]] const BloomPass& bloom() const noexcept { return bloom_; }
	/** @brief The optional screen-space god-ray pass. */
	[[nodiscard]] const GodRaysPass& godRays() const noexcept { return godRays_; }
	/** @brief Updates Screen Space Displacement settings (lazy-allocating resources on first enable). */
	void setScreenSpaceDisplacement(const ScreenSpaceDisplacementSettings& settings);
	/** @brief Current Screen Space Displacement settings. */
	[[nodiscard]] const ScreenSpaceDisplacementSettings& screenSpaceDisplacement() const noexcept
	{
		return description_.screenSpaceDisplacement;
	}
	/** @brief The chain's description. */
	[[nodiscard]] const HdrChainDescription& description() const noexcept { return description_; }
	/**
	 * @brief The 1x1 `RGBA32F` exposure state the last @ref resolve wrote (`r` luminance, `g`
	 *        exposure), or `0` when @ref HdrChainDescription::autoExposure is disabled.
	 */
	[[nodiscard]] Kld::HandleId exposureImage() const noexcept
	{
		return description_.autoExposure.enabled && autoExposure_.isValid()
			? autoExposure_.exposureImage()
			: Kld::HandleId(0);
	}
	/**
	 * @brief Records the readback of @ref exposureImage for a HUD or eye-adaptation readout.
	 * @param commands Command buffer to append the `OpReadImage2D` to.
	 * @param callback Receives the `RGBA32F` pixel bytes; decode them with
	 *        @ref decodeExposureReadback.
	 * @param userData Passed through to @p callback unchanged.
	 *
	 * Call it after @ref resolve - the state image then holds the adaptation this frame wrote. A
	 * null callback or a chain without auto exposure records nothing.
	 */
	void recordExposureReadback(CommandBuffer& commands, Kld::ImageReadbackCallback callback,
			void* userData) const;
	/**
	 * @brief Replaces the AO stage's scene-scale settings for subsequent resolves.
	 * @param settings Radius/strength/bias/world-radius; the default Sponza-scale values are
	 *        only meaningful for a scene measured in tens of units.
	 */
	void setSsaoSettings(const SsaoSettings& settings) noexcept { description_.ao = settings; }

	/**
	 * @brief Enables or skips the screen-space transmission resolve for subsequent frames.
	 * @param active True to execute the transmission pass when enabled in description.
	 *
	 * Defaults to @c true so existing callers run unchanged. A scene with no transmissive
	 * draws can pass @c false to avoid dispatching the full-resolution refraction shader.
	 */
	void setTransmissionActive(bool active) noexcept { transmissionActive_ = active; }

	/**
	 * @brief Installs an optional timestamp query pool for per-stage GPU profiling in @ref resolve.
	 * @param pool Timestamp query pool handle, or @c 0 to disable timestamps.
	 * @param firstQuery First query index; four slots (`+0..+3`) are written:
	 *        after SSAO, before bloom, after bloom, and after grade/AA.
	 */
	void setTimestampPool(Kld::HandleId pool, std::uint32_t firstQuery) noexcept
	{
		timestampPool_ = pool;
		timestampFirstQuery_ = firstQuery;
	}

	/** @brief Clears temporal history on the next resolve (resize, teleport, scene change). */
	void resetHistory() noexcept
	{
		taa_.resetHistory();
		autoExposure_.resetHistory();
	}

	/**
	 * @brief Records bloom, the tonemap composite and the AA resolve.
	 * @param grade Exposure, curve and CLUT strength (`GradeSettings`, §5.10).
	 * @param output Final target; receives display-referred, AA-resolved colour.
	 * @param lut Optional 3D colour table; `0` binds the grading pass's identity cube.
	 * @param inverseViewProjection Inverse of the frame's **canonical** view-projection
	 *        (`Gfx::Camera::canonicalViewProjection()`: `+y` up, `[0, 1]` depth, not the
	 *        backend-mirrored one). The screen-space stages reconstruct world positions from the
	 *        depth buffer, which lives in canonical clip space - a mirrored matrix puts them
	 *        upside down on a y-down backend. Used by the optional depth-only AO stage, the
	 *        transmission resolve, fog and temporal AA; the identity disables AO even when the
	 *        description enabled it.
	 * @param cameraPosition World-space camera position for the screen-space transmission pass.
	 * @param previousViewProjection Previous frame's unjittered **canonical** view-projection for
	 *        temporal AA.
	 * @param velocityTexture Optional screen-space velocity image for the motion-blur stage. `0`
	 *        lets the chain produce one itself (`VelocityPass`, from depth and
	 *        @p previousViewProjection); a first frame (`previousViewProjection` identity) skips
	 *        the stage and keeps the previous stage's colour.
	 * @param deltaSeconds Frame time in seconds for the optional histogram auto exposure; `0`
	 *        freezes a non-reset adaptation (the first frame and @ref resetHistory seed from the
	 *        measured luminance).
	 * @param screenFlares Resolved screen flares for the optional image-space lens flare
	 *        (`GFX/LteLensFlare.hpp`); empty skips the stage. It is recorded between the
	 *        exposure measurement and bloom, so the flare layer neither moves the exposure nor
	 *        escapes the bloom.
	 * @throws std::logic_error When the chain or @p output is invalid.
	 *
	 * The scene must already have been drawn into @ref sceneTarget() this frame; the method does
	 * not open a pass on it, so a caller may record the scene and the resolve into one submission.
	 * When @ref HdrChainDescription::autoExposure is enabled, the histogram and adapt passes run
	 * on the final pre-bloom scene colour and the grading pass multiplies the derived exposure
	 * into `GradeSettings::exposure`; the histogram never modifies the scene image.
	 */
	void resolve(const GradeSettings& grade, const RenderTarget& output, Kld::HandleId lut = 0,
		const glm::mat4& inverseViewProjection = glm::mat4(1.0f),
		const glm::vec3& cameraPosition = glm::vec3(0.0f),
		const glm::mat4& previousViewProjection = glm::mat4(1.0f),
		Kld::HandleId velocityTexture = 0, float deltaSeconds = 0.0f,
		std::span<const ScreenFlare> screenFlares = {});

	/**
	 * @brief Runs the post-processing chain over caller-supplied scene images (e.g. @ref DeferredPass).
	 * @param inputs Linear HDR colour plus optional depth, normal, ambient and surface images.
	 * @param grade Exposure, curve and CLUT strength.
	 * @param output Final target; receives display-referred, AA-resolved colour.
	 * @param lut Optional 3D colour table; `0` binds the grading pass's identity cube.
	 * @param inverseViewProjection Inverse canonical view-projection (`+y` up, `[0, 1]` depth).
	 * @param cameraPosition World-space camera position.
	 * @param previousViewProjection Previous frame's unjittered canonical view-projection.
	 * @param velocityTexture Optional screen-space velocity image for motion blur.
	 * @param deltaSeconds Frame time in seconds for optional histogram auto exposure.
	 * @param screenFlares Resolved screen flares for optional image-space lens flare.
	 * @throws std::logic_error When the chain, @p output, or `inputs.colour` is invalid.
	 *
	 * Stages whose required optional attachment is @c 0 are skipped cleanly (`ssd_` requires
	 * depth, normal, ambient and surface; `ssao_` requires depth, normal and ambient;
	 * `transmission_`, `fog_`, `taa_`, `dof_`, `bokeh_` and `velocity_` require depth).
	 */
	void resolveWithInputs(const HdrSceneInputs& inputs, const GradeSettings& grade,
		const RenderTarget& output, Kld::HandleId lut = 0,
		const glm::mat4& inverseViewProjection = glm::mat4(1.0f),
		const glm::vec3& cameraPosition = glm::vec3(0.0f),
		const glm::mat4& previousViewProjection = glm::mat4(1.0f),
		Kld::HandleId velocityTexture = 0, float deltaSeconds = 0.0f,
		std::span<const ScreenFlare> screenFlares = {});

	/**
	 * @brief Records this frame's Hi-Z chain from @p sceneDepth (the scene target's depth).
	 *
	 * The chain is the scene's, built once per frame: a caller that records a pass consuming it
	 * *before* @ref resolve (a screen-space reflection resolve recorded ahead of the chain) calls
	 * this first and takes the handles from @ref depthHierarchyNearestImage /
	 * @ref depthHierarchyFarthestImage; @ref resolve then reuses the recorded chain for the
	 * transmission resolve instead of building it again. Without a call, @ref resolve records it
	 * itself before the transmission pass. Call at most once per frame; the flag clears when
	 * @ref resolve uses the chain.
	 *
	 * The chain exists when @ref HdrChainDescription::transmissionEnabled is set; otherwise the
	 * handles are `0` and @ref resolve keeps the bounded transmission march.
	 */
	void recordDepthHierarchy(Kld::HandleId sceneDepth);
	/** @brief The chain's nearest-channel image (reflection skip), or `0` when it has none. */
	[[nodiscard]] Kld::HandleId depthHierarchyNearestImage() const noexcept
	{
		return depthHierarchy_.isValid() ? depthHierarchy_.nearestImageHandle() : 0u;
	}
	/** @brief The chain's farthest-channel image (refraction skip), or `0` when it has none. */
	[[nodiscard]] Kld::HandleId depthHierarchyFarthestImage() const noexcept
	{
		return depthHierarchy_.isValid() ? depthHierarchy_.farthestImageHandle() : 0u;
	}
	/** @brief The chain's level count, or `0` when it has no chain. */
	[[nodiscard]] std::uint32_t depthHierarchyLevels() const noexcept
	{
		return depthHierarchy_.isValid() ? depthHierarchy_.levelCount() : 0u;
	}

	/** @brief The WBOIT pass, for a caller that fills its emit targets before @ref resolve. */
	[[nodiscard]] WboitPass& wboit() noexcept { return wboit_; }
	[[nodiscard]] const WboitPass& wboit() const noexcept { return wboit_; }

	/** @brief The WBOIT layer target of @p layer when enabled; invalid otherwise. */
	[[nodiscard]] const RenderTarget& wboitAccumulationTarget(std::uint8_t layer = 0) const noexcept
	{
		return wboit_.accumulationTarget(layer);
	}

	/** @brief The selection-outline pass, for a caller that fills its mask before @ref resolve. */
	[[nodiscard]] OutlinePass& outline() noexcept { return outline_; }
	[[nodiscard]] const OutlinePass& outline() const noexcept { return outline_; }
	/** @brief Controls whether @ref resolve executes the outline composite pass. */
	void setOutlineActive(bool active) noexcept { outlineActive_ = active; }
	/** @brief Returns whether @ref resolve executes the outline composite pass. */
	[[nodiscard]] bool outlineActive() const noexcept { return outlineActive_; }
	/** @brief The selection mask target when enabled; invalid otherwise. */
	[[nodiscard]] const RenderTarget& outlineMaskTarget() const noexcept
	{
		return outline_.maskTarget();
	}

	/**
	 * @brief Fills @p graph with the four-pass plan this chain records.
	 * @param graph Graph to reset and rebuild; its previous contents are dropped.
	 *
	 * The resources are the scene target, the bloom result, the LDR intermediate and the frame's
	 * output, and the passes are `scene` -> `bloom` -> `tonemap` -> `smaa`; optional stages add
	 * their own nodes (`depthHierarchy` -> `transmission`, `wboit`, `fog`, `taa`, `dof`, `bokeh`, `velocity`,
	 * `motionblur`, `lensflare`) and
	 * auto exposure adds `exposure.histogram` -> `exposure.adapt` before bloom, with the tonemap
	 * reading the `exposure` resource. Compiling the graph is the caller's job, because only the
	 * caller knows whether it wants the hazard plan or the alias plan as well -
	 * `docs/graphics/FRAME_GRAPH.md` §5 records what a graph still defers.
	 */
	void buildPlan(LinearFrameGraph& graph) const;

private:
	ResourceFactory* factory_ = nullptr;
	/// @brief The `RGBA16F` scene: colour plus depth, sampleable.
	RenderTarget scene_;
	/// @brief The `RGBA8U` display-referred intermediate the tonemap writes.
	RenderTarget ldr_;
	/// @brief Optional AO-modulated scene colour.
	RenderTarget ssaoTarget_;
	/// @brief Optional fog-composited scene colour.
	RenderTarget fogTarget_;
	/// @brief Optional transmissive-surface G-buffer (colour, normal, ambient, transmission, volume, depth).
	RenderTarget transmissionSurface_;
	/// @brief Optional transmission-resolved scene colour.
	RenderTarget transmissionTarget_;
	/// @brief The scene's two-channel Hi-Z chain (nearest for SSR, farthest for the transmission
	///        march); created with @ref HdrChainDescription::transmissionEnabled.
	DepthHierarchyPass depthHierarchy_;
	/// @brief True between @ref recordDepthHierarchy and the @ref resolve that consumes the chain.
	bool depthHierarchyRecorded_ = false;
	/// @brief Allows callers with no transmissive geometry to skip the transmission resolve.
	bool transmissionActive_ = true;
	/// @brief Allows callers with no active selection to skip the outline composite.
	bool outlineActive_ = true;
	/// @brief Optional timestamp query pool for profiling @ref resolve stages.
	Kld::HandleId timestampPool_ = 0u;
	/// @brief First of four consecutive timestamp slots written inside @ref resolve.
	std::uint32_t timestampFirstQuery_ = 0u;
	BloomPass bloom_;
	ColorGradingPass grade_;
	SmaaPass smaa_;
	FxaaPass fxaa_;
	SsaoPass ssao_;
	ScreenSpaceDisplacementPass ssd_;
	FroxelFogPass fog_;
	TaaPass taa_;
	TransmissionPass transmission_;
	WboitPass wboit_;
	OutlinePass outline_;
	DofPass dof_;
	BokehDofPass bokeh_;
	AutoExposurePass autoExposure_;
	MotionBlurPass motionBlur_;
	VelocityPass velocity_;
	LensFlarePass lensFlare_;
	GodRaysPass godRays_;
	ClipSpaceConventions conventions_;
	HdrChainDescription description_ {};
};

} // namespace Gfx
} // namespace Lotte

#endif // LTEPOSTCHAIN_HPP

