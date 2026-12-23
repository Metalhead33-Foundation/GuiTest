#ifndef LTETAA_HPP
#define LTETAA_HPP
/**
 * @file LteTaa.hpp
 * @brief Temporal anti-aliasing pass: reproject the previous resolved colour, clamp it to the
 *        current neighbourhood and blend it with the current HDR scene colour.
 *
 * The pass owns a ping-pong pair of `RGBA16F` history targets. It reads the scene colour and
 * depth, reconstructs the world position, reprojects it with the previous unjittered
 * view-projection and writes the blended result into the other history target. `HdrChain` calls
 * it before bloom, so both the hashed-alpha noise and any future stochastic screen-space effect
 * are resolved before the tonemap.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/GFX/LteClipSpaceConventions.hpp>
#include <Lotte/GFX/LtePingPong.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/GFX/LteScreenSpace.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>

namespace Lotte {
namespace Gfx {

/** @brief Records one temporal resolve into its ping-pong history pair. */
class MH_LOTTE_API TaaPass {
public:
	TaaPass();
	~TaaPass();
	TaaPass(const TaaPass&) = delete;
	TaaPass& operator=(const TaaPass&) = delete;
	TaaPass(TaaPass&&) noexcept;
	TaaPass& operator=(TaaPass&&) noexcept;

	/** @brief Creates the pipeline, sampler, history targets and uniform block. */
	[[nodiscard]] static TaaPass create(ResourceFactory& factory, std::uint16_t width,
			std::uint16_t height, const TaaSettings& settings = {},
			ClipSpaceConventions conventions = {});

	/** @brief True when the pipeline and both history targets exist. */
	[[nodiscard]] bool isValid() const noexcept
	{
		return pipeline_.id() != 0 && targets_.read().colorImage().id() != 0
			&& targets_.write().colorImage().id() != 0;
	}

	/** @brief The settings the pass was created with. */
	[[nodiscard]] const TaaSettings& settings() const noexcept { return settings_; }

	/** @brief Clears history on the next @ref record (first frame, resize, scene change). */
	void resetHistory() noexcept { resetPending_ = true; }

	/**
	 * @brief Records one temporal resolve into the ping-pong pair.
	 * @param currentColor Current HDR scene colour image.
	 * @param sceneDepth Scene depth attachment (`[0, 1]`).
	 * @param inverseViewProjection Inverse of the current (possibly jittered) view-projection.
	 * @param previousViewProjection Previous frame's unjittered view-projection.
	 */
	void record(Kld::HandleId currentColor, Kld::HandleId sceneDepth,
			const glm::mat4& inverseViewProjection, const glm::mat4& previousViewProjection);

	/** @brief The colour image containing the resolved result of the latest @ref record. */
	[[nodiscard]] Kld::HandleId resultImage() const noexcept
	{
		return targets_.read().colorImage().id();
	}
	/** @brief The render target containing the resolved result. */
	[[nodiscard]] const RenderTarget& result() const noexcept { return targets_.read(); }

private:
	struct Uniforms {
		glm::mat4 inverseViewProjection { 1.0f };
		glm::mat4 previousViewProjection { 1.0f };
		/// x history weight, y reset flag, z/w reserved.
		glm::fvec4 parameters { 0.9f, 0.0f, 0.0f, 0.0f };
		/// x/y one source texel, z y-flip flag, w reserved.
		glm::fvec4 texelSize { 0.0f, 0.0f, 0.0f, 0.0f };
	};
	static_assert(sizeof(Uniforms) == 160,
				  "the TAA block must stay one 160-byte std140 uniform block");

	ResourceFactory* factory_ = nullptr;
	Lotte::ComputePipeline pipeline_;
	Sampler sampler_;
	PingPong<RenderTarget> targets_;
	Buffer uniforms_;
	std::shared_ptr<Uniforms> uniformData_;
	TaaSettings settings_ {};
	ClipSpaceConventions conventions_;
	bool resetPending_ = true;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTETAA_HPP
