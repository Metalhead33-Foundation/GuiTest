#ifndef LTEMOTIONBLURPASS_HPP
#define LTEMOTIONBLURPASS_HPP
/**
 * @file LteMotionBlurPass.hpp
 * @brief Bounded per-pixel motion blur from a screen-space velocity texture.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteClipSpaceConventions.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/GFX/LteScreenSpace.hpp>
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
 * @brief Produces the screen-space velocity texture @ref MotionBlurPass consumes from depth.
 *
 * `Shaders/velocity.comp.hlsl` is the GPU twin of @ref screenVelocity (`GFX/LteScreenSpace.hpp`):
 * every non-far pixel's world position is reprojected through the previous view-projection and
 * `currentUv - previousUv` is written into an `RG16F` target. `HdrChain` records this pass itself
 * when motion blur is enabled and the caller supplies no velocity texture of its own.
 */
class MH_LOTTE_API VelocityPass {
public:
	VelocityPass();
	~VelocityPass();
	VelocityPass(const VelocityPass&) = delete;
	VelocityPass& operator=(const VelocityPass&) = delete;
	VelocityPass(VelocityPass&&) noexcept;
	VelocityPass& operator=(VelocityPass&&) noexcept;

	[[nodiscard]] static VelocityPass create(ResourceFactory& factory, std::uint16_t width,
			std::uint16_t height, ClipSpaceConventions conventions = {});
	[[nodiscard]] bool isValid() const noexcept { return pipeline_.id() != 0 && velocity_.isValid(); }
	[[nodiscard]] Kld::HandleId resultImage() const noexcept { return velocity_.colorImage().id(); }
	[[nodiscard]] const RenderTarget& resultTarget() const noexcept { return velocity_; }

	/**
	 * @brief Records one velocity resolve from @p sceneDepth into @ref resultTarget.
	 * @param sceneDepth Depth image in the canonical `[0, 1]` range; far pixels write zero.
	 * @param inverseViewProjection Inverse of the current **canonical** view-projection.
	 * @param previousViewProjection Previous frame's unjittered canonical view-projection.
	 */
	void record(Kld::HandleId sceneDepth, const glm::mat4& inverseViewProjection,
			const glm::mat4& previousViewProjection);

private:
	struct Uniforms {
		glm::mat4 inverseViewProjection { 1.0f };
		glm::mat4 previousViewProjection { 1.0f };
		glm::fvec4 texelSize { 0.0f, 0.0f, 0.0f, 0.0f };
	};
	static_assert(sizeof(Uniforms) == 144, "the velocity block must stay 144 bytes");

	ResourceFactory* factory_ = nullptr;
	Lotte::ComputePipeline pipeline_;
	Sampler sampler_;
	RenderTarget velocity_;
	Buffer uniforms_;
	std::shared_ptr<Uniforms> uniformData_;
	ClipSpaceConventions conventions_;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTEMOTIONBLURPASS_HPP
