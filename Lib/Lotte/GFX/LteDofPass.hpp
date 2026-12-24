#ifndef LTEDOFPASS_HPP
#define LTEDOFPASS_HPP
/**
 * @file LteDofPass.hpp
 * @brief Bounded depth-of-field reference and fullscreen pass on top of `circleOfConfusion`.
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

/**
 * @brief CPU reference for one DOF pixel: a bounded golden-angle disc average.
 * @param colour Row-major linear colour (`width * height`).
 * @param depth Row-major view-space depth (`width * height`).
 * @param width Image width, @param height Image height.
 * @param x Pixel column, @param y Pixel row; out of range clamps to the image.
 * @param settings Lens and sample bound.
 * @return The blurred colour; exactly the centre texel when its circle of confusion is zero.
 */
[[nodiscard]] MH_LOTTE_API glm::fvec3 dofPixel(std::span<const glm::fvec3> colour,
		std::span<const float> depth, std::uint32_t width, std::uint32_t height,
		std::uint32_t x, std::uint32_t y, const DofSettings& settings);

/** @brief Records one bounded depth-of-field resolve into an `RGBA16F` target. */
class MH_LOTTE_API DofPass {
public:
	DofPass();
	~DofPass();
	DofPass(const DofPass&) = delete;
	DofPass& operator=(const DofPass&) = delete;
	DofPass(DofPass&&) noexcept;
	DofPass& operator=(DofPass&&) noexcept;

	[[nodiscard]] static DofPass create(ResourceFactory& factory, std::uint16_t width,
			std::uint16_t height, const DofSettings& settings = {},
			ClipSpaceConventions conventions = {});
	[[nodiscard]] bool isValid() const noexcept { return pipeline_.id() != 0 && result_.isValid(); }
	[[nodiscard]] Kld::HandleId resultImage() const noexcept { return result_.colorImage().id(); }
	[[nodiscard]] const RenderTarget& resultTarget() const noexcept { return result_; }
	[[nodiscard]] const DofSettings& settings() const noexcept { return settings_; }

	/** @brief Records the fullscreen DOF resolve into @ref resultTarget. */
	void record(Kld::HandleId sceneColor, Kld::HandleId sceneDepth);

private:
	struct Uniforms {
		glm::fvec4 lens { 10.0f, 0.02f, 0.05f, 8.0f };
		glm::fvec4 texelSize { 0.0f, 0.0f, 0.0f, 16.0f };
		glm::fvec4 depthParams { 0.1f, 1000.0f, 0.0f, 0.0f };
	};
	static_assert(sizeof(Uniforms) == 48,
			"the DOF block must stay one 48-byte uniform block");

	ResourceFactory* factory_ = nullptr;
	Lotte::ComputePipeline pipeline_;
	Sampler sampler_;
	RenderTarget result_;
	Buffer uniforms_;
	std::shared_ptr<Uniforms> uniformData_;
	DofSettings settings_ {};
	ClipSpaceConventions conventions_;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTEDOFPASS_HPP
