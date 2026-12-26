#ifndef LTEMOTIONBLURPASS_HPP
#define LTEMOTIONBLURPASS_HPP
/**
 * @file LteMotionBlurPass.hpp
 * @brief Bounded per-pixel motion blur from a screen-space velocity texture.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteClipSpaceConventions.hpp>
#include <Lotte/GFX/LteMesh.hpp>
#include <Lotte/GFX/LteMorphUpload.hpp>
#include <Lotte/GFX/LtePipeline.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/GFX/LteScreenSpace.hpp>
#include <Lotte/GFX/LteSkinPalette.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>
#include <span>

namespace Lotte {
namespace Gfx {

/** @brief Motion blur's scale, sample bound and velocity clamp. */
struct MotionBlurSettings {
	float scale = 0.5f;               ///< Multiplier on the velocity texture.
	std::uint32_t samples = 8;        ///< Samples along the velocity segment; bounded to 32.
	float maxVelocityPixels = 32.0f;  ///< Maximum segment length in pixels; `<= 0` disables.
};

/**
 * @brief CPU reference for one motion-blurred pixel.
 * @param colour Row-major linear colour.
 * @param velocity Row-major screen-space `(u, v)` velocity per pixel, as @ref velocityOf returns.
 * @param width Image width, @param height Image height.
 * @param x Pixel column, @param y Pixel row.
 * @param settings Scale, sample bound and clamp.
 * @return The averaged colour along the clamped velocity segment.
 */
[[nodiscard]] MH_LOTTE_API glm::fvec3 motionBlurPixel(std::span<const glm::fvec3> colour,
		std::span<const glm::fvec2> velocity, std::uint32_t width, std::uint32_t height,
		std::uint32_t x, std::uint32_t y, const MotionBlurSettings& settings);

/** @brief Records one bounded motion-blur resolve into an `RGBA16F` target. */
class MH_LOTTE_API MotionBlurPass {
public:
	MotionBlurPass();
	~MotionBlurPass();
	MotionBlurPass(const MotionBlurPass&) = delete;
	MotionBlurPass& operator=(const MotionBlurPass&) = delete;
	MotionBlurPass(MotionBlurPass&&) noexcept;
	MotionBlurPass& operator=(MotionBlurPass&&) noexcept;

	[[nodiscard]] static MotionBlurPass create(ResourceFactory& factory, std::uint16_t width,
			std::uint16_t height, const MotionBlurSettings& settings = {},
			ClipSpaceConventions conventions = {});
	[[nodiscard]] bool isValid() const noexcept { return pipeline_.id() != 0 && result_.isValid(); }
	[[nodiscard]] Kld::HandleId resultImage() const noexcept { return result_.colorImage().id(); }
	[[nodiscard]] const RenderTarget& resultTarget() const noexcept { return result_; }
	[[nodiscard]] const MotionBlurSettings& settings() const noexcept { return settings_; }

	/** @brief Records the fullscreen motion-blur resolve into @ref resultTarget. */
	void record(Kld::HandleId sceneColor, Kld::HandleId velocityTexture);

private:
	struct Uniforms {
		glm::fvec4 parameters { 0.5f, 32.0f, 8.0f, 0.0f };
		glm::fvec4 texelSize { 0.0f, 0.0f, 0.0f, 0.0f };
	};
	static_assert(sizeof(Uniforms) == 32,
			"the motion-blur block must stay one 32-byte uniform block");

	ResourceFactory* factory_ = nullptr;
	Lotte::ComputePipeline pipeline_;
	Sampler sampler_;
	RenderTarget result_;
	Buffer uniforms_;
	std::shared_ptr<Uniforms> uniformData_;
	MotionBlurSettings settings_ {};
	ClipSpaceConventions conventions_;
};

/**
 * @brief CPU reference for dynamic per-object screen-space velocity.
 *
 * Matches `velocity_dynamic.frag.hlsl` and agrees with `screenVelocity` when
 * @p currentWorld == @p previousWorld.
 *
 * @param currentWorld World-space position in the current frame.
 * @param previousWorld World-space position in the previous frame.
 * @param currentCanonicalViewProjection Current canonical (y-up, `[0, 1]`) view-projection.
 * @param previousCanonicalViewProjection Previous canonical view-projection.
 * @param conventions Clip-space conventions supplying the target y-up flag.
 * @return `currentSampleUv - previousSampleUv`, or zero if either position is behind its camera.
 */
[[nodiscard]] MH_LOTTE_API glm::fvec2 dynamicScreenVelocity(
		glm::fvec3 currentWorld, glm::fvec3 previousWorld,
		const glm::mat4& currentCanonicalViewProjection,
		const glm::mat4& previousCanonicalViewProjection,
		ClipSpaceConventions conventions = {}) noexcept;

/** @brief One rigid, skinned, or morphed-skinned object drawn into @ref VelocityPass::recordDynamic. */
struct DynamicVelocityDraw {
	MeshView mesh;                                     ///< Uploaded mesh (`loc 0` pos; `6/7` joints/weights when skinned).
	MeshDrawRange range;                               ///< Submesh draw range.
	glm::mat4 currentModel { 1.0f };                   ///< Current object-to-world transform.
	glm::mat4 previousModel { 1.0f };                  ///< Previous frame's object-to-world transform.
	UploadedSkinPalette* currentSkin = nullptr;        ///< Current frame's skin palette, or null for rigid draws.
	UploadedSkinPalette* previousSkin = nullptr;       ///< Previous frame's skin palette (falls back to `currentSkin`).
	const UploadedMorphTargets* morphTargets = nullptr; ///< Optional current morph targets.
	const MorphPreviousWeights* previousMorphWeights = nullptr; ///< Optional previous-frame morph weights.
	std::uint32_t morphVertexBase = 0u;                ///< First vertex index of the morph range.
};

/**
 * @brief Produces the screen-space velocity texture @ref MotionBlurPass consumes from depth.
 *
 * `Shaders/velocity.comp.hlsl` is the GPU twin of @ref screenVelocity (`GFX/LteScreenSpace.hpp`):
 * every non-far pixel's world position is reprojected through the previous view-projection and
 * `currentUv - previousUv` is written into an `RG16F` target. @ref recordDynamic overlays moving
 * rigid, skinned, and morphed-skinned actors onto that same velocity target.
 */
class MH_LOTTE_API VelocityPass {
public:
	VelocityPass();
	~VelocityPass();
	VelocityPass(const VelocityPass&) = delete;
	VelocityPass& operator=(const VelocityPass&) = delete;
	VelocityPass(VelocityPass&&) noexcept;
	VelocityPass& operator=(VelocityPass&&) noexcept;

	/**
	 * @brief Creates the velocity target and compute pipeline.
	 * @param factory Resource factory.
	 * @param width Target width in pixels.
	 * @param height Target height in pixels.
	 * @param conventions Clip-space conventions.
	 * @param sharedDepth Optional scene depth image attached to @ref resultTarget so
	 *        @ref recordDynamic can depth-test against opaque geometry (`LessOrEqual`, write off).
	 * @return Created pass.
	 */
	[[nodiscard]] static VelocityPass create(ResourceFactory& factory, std::uint16_t width,
			std::uint16_t height, ClipSpaceConventions conventions = {},
			Kld::HandleId sharedDepth = 0);
	[[nodiscard]] bool isValid() const noexcept { return pipeline_.id() != 0 && velocity_.isValid(); }
	[[nodiscard]] Kld::HandleId resultImage() const noexcept { return velocity_.colorImage().id(); }
	[[nodiscard]] const RenderTarget& resultTarget() const noexcept { return velocity_; }

	/**
	 * @brief Installs the rigid and optional skinned/morphed dynamic velocity pipelines.
	 * @param rigidPipeline `velocity_dynamic.vert` + `velocity_dynamic.frag`.
	 * @param skinnedPipeline Optional `velocity_dynamic_skinned.vert` + `velocity_dynamic.frag`.
	 */
	void setDynamicPipelines(const Pipeline& rigidPipeline,
			const Pipeline& skinnedPipeline = Pipeline());

	/** @brief True when the rigid dynamic velocity pipeline is installed. */
	[[nodiscard]] bool hasDynamicPipelines() const noexcept
	{
		return rigidDynamicHandle_.id() != 0;
	}

	/** @brief True when the skinned/morphed dynamic velocity pipeline is installed. */
	[[nodiscard]] bool hasSkinnedDynamicPipeline() const noexcept
	{
		return skinnedDynamicHandle_.id() != 0;
	}

	/**
	 * @brief Records one camera-reprojection velocity resolve from @p sceneDepth into @ref resultTarget.
	 * @param sceneDepth Depth image in the canonical `[0, 1]` range; far pixels write zero.
	 * @param inverseViewProjection Inverse of the current **canonical** view-projection.
	 * @param previousViewProjection Previous frame's unjittered canonical view-projection.
	 */
	void record(Kld::HandleId sceneDepth, const glm::mat4& inverseViewProjection,
			const glm::mat4& previousViewProjection);

	/**
	 * @brief Overlays dynamic per-object, skinned, and morphed motion vectors onto @ref resultTarget.
	 *
	 * Loads the existing velocity contents (`LoadOp::Load`), depth-tests against `sharedDepth`
	 * when attached (`LessOrEqual`, depth write off), emits per-draw velocity updates, and inserts
	 * a barrier from color-attachment write to shader read.
	 *
	 * @param currentViewProjection Current canonical view-projection.
	 * @param previousViewProjection Previous frame's canonical view-projection.
	 * @param draws Moving rigid, skinned, and/or morphed-skinned draws.
	 * @param currentWorldOrigin Current floating-origin offset.
	 * @param previousWorldOrigin Previous frame's floating-origin offset.
	 */
	void recordDynamic(const glm::mat4& currentViewProjection,
			const glm::mat4& previousViewProjection,
			std::span<const DynamicVelocityDraw> draws,
			glm::fvec3 currentWorldOrigin = glm::fvec3(0.0f),
			glm::fvec3 previousWorldOrigin = glm::fvec3(0.0f));

private:
	struct Uniforms {
		glm::mat4 inverseViewProjection { 1.0f };
		glm::mat4 previousViewProjection { 1.0f };
		glm::fvec4 texelSize { 0.0f, 0.0f, 0.0f, 0.0f };
	};
	static_assert(sizeof(Uniforms) == 144, "the velocity block must stay 144 bytes");

	struct DynamicUniforms {
		glm::mat4 currentViewProjection { 1.0f };
		glm::mat4 previousViewProjection { 1.0f };
		glm::mat4 currentModel { 1.0f };
		glm::mat4 previousModel { 1.0f };
		glm::fvec4 currentWorldOrigin { 0.0f };  // w = yUp flag
		glm::fvec4 previousWorldOrigin { 0.0f };
	};
	static_assert(sizeof(DynamicUniforms) == 288, "DynamicVelocityConstants must stay 288 bytes");

	ResourceFactory* factory_ = nullptr;
	Lotte::ComputePipeline pipeline_;
	Sampler sampler_;
	RenderTarget velocity_;
	Buffer uniforms_;
	std::shared_ptr<Uniforms> uniformData_;
	ClipSpaceConventions conventions_;
	Pipeline rigidDynamicPipeline_;
	Pipeline skinnedDynamicPipeline_;
	Lotte::Pipeline rigidDynamicHandle_;
	Lotte::Pipeline skinnedDynamicHandle_;
	std::vector<Buffer> dynamicUniformBuffers_;
	std::vector<std::shared_ptr<DynamicUniforms>> dynamicUniformPayloads_;
	std::vector<Buffer> morphUniformBuffers_;
	std::vector<std::shared_ptr<MorphUniforms>> morphUniformPayloads_;
	Buffer morphFallback_;
	Buffer morphPrevFallback_;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTEMOTIONBLURPASS_HPP
