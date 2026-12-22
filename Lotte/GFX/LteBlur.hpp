#ifndef LTEBLUR_HPP
#define LTEBLUR_HPP
/**
 * @file LteBlur.hpp
 * @brief Separable box and Gaussian blur references and the reusable GPU blur pass.
 *
 * `docs/graphics/BLUR.md` §7 places the ping-pong buffer first, then separable box and Gaussian
 * blurs. The CPU helpers below are the reference for the fragment shader and use clamped edges,
 * matching the sampler the pass binds.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/GFX/LtePostChain.hpp>
#include <Lotte/GFX/LtePingPong.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <span>
#include <vector>

namespace Lotte {
namespace Gfx {

/// @brief Which separable kernel a blur uses.
enum class BlurKind : std::uint8_t {
	Box,      ///< Uniform weights over `[-radius, radius]`.
	Gaussian  ///< Gaussian weights with @ref BlurSettings::sigma.
};

/// @brief Shape of a separable blur.
struct BlurSettings {
	BlurKind kind = BlurKind::Box;
	float radius = 2.0f;  ///< Tap radius in texels, rounded to an integer and clamped.
	float sigma = 0.0f;   ///< Gaussian standard deviation; non-positive derives from radius.
};

/// @brief The effective Gaussian sigma a setting resolves to (shared by CPU and GPU).
[[nodiscard]] MH_LOTTE_API float effectiveBlurSigma(const BlurSettings& settings) noexcept;

/// @brief The CPU reference of the separable blur on a row-major HDR image.
[[nodiscard]] MH_LOTTE_API std::vector<glm::fvec3> blurImage(std::span<const glm::fvec3> source,
		std::uint32_t width, std::uint32_t height, const BlurSettings& settings);

/**
 * @brief Records a horizontal and vertical separable blur through two ping-pong targets.
 *
 * The pass owns two sampleable `RGBA16F` render targets (storage-capable, so the compute
 * shader writes them directly). `record()` leaves the result in `resultImage()`; both passes
 * are dispatches of `blur.comp`.
 */
class MH_LOTTE_API BlurPass {
public:
	BlurPass();
	~BlurPass();
	BlurPass(const BlurPass&) = delete;
	BlurPass& operator=(const BlurPass&) = delete;
	BlurPass(BlurPass&&) noexcept;
	BlurPass& operator=(BlurPass&&) noexcept;

	[[nodiscard]] static BlurPass create(ResourceFactory& factory, std::uint16_t width,
			std::uint16_t height, const BlurSettings& settings = {},
			ClipSpaceConventions conventions = {});

	[[nodiscard]] bool isValid() const noexcept
	{
		return pipeline_.id() != 0 && targets_.read().colorImage().id() != 0
			&& targets_.write().colorImage().id() != 0;
	}
	[[nodiscard]] const BlurSettings& settings() const noexcept { return settings_; }
	/// @brief The image containing the result of the most recent @ref record.
	[[nodiscard]] Kld::HandleId resultImage() const noexcept
	{
		return targets_.read().colorImage().id();
	}
	[[nodiscard]] const RenderTarget& result() const noexcept { return targets_.read(); }

	/// @brief Records horizontal then vertical passes from @p source into the ping-pong pair.
	void record(Kld::HandleId source);

private:
	struct Uniforms {
		glm::fvec2 texelSize { 1.0f, 1.0f };
		float radius = 2.0f;
		float sigma = 1.0f;
		float kind = 0.0f;
		float direction = 0.0f;
		float flipV = 0.0f;
		float padding = 0.0f;
	};
	static_assert(sizeof(Uniforms) == 32, "the blur block must stay one 32-byte uniform block");

	ResourceFactory* factory_ = nullptr;
	Lotte::ComputePipeline pipeline_;
	Sampler sampler_;
	PingPong<RenderTarget> targets_;
	Buffer horizontalUniforms_;
	Buffer verticalUniforms_;
	std::shared_ptr<Uniforms> horizontalData_;
	std::shared_ptr<Uniforms> verticalData_;
	BlurSettings settings_ {};
	ClipSpaceConventions conventions_;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTEBLUR_HPP
