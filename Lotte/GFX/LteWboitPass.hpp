#ifndef LTEWBOITPASS_HPP
#define LTEWBOITPASS_HPP
/**
 * @file LteWboitPass.hpp
 * @brief Weighted-blended order-independent transparency pass and resolve target.
 *
 * The CPU reference is `Material::WeightedBlendedBuffer`; this class owns the two `RGBA16F`
 * accumulation/revealage targets a transparent pass renders into and the resolve fullscreen draw
 * that composites them over the opaque scene. It is an op-stream recorder, not a scene graph:
 * the caller fills the two targets with its own transparent draws, then calls
 * `WboitPass::record`.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteClipSpaceConventions.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>

namespace Lotte {
namespace Gfx {

/** @brief Owns the WBOIT accumulation/revealage targets and records the resolve. */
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
	 */
	[[nodiscard]] static WboitPass create(ResourceFactory& factory, std::uint16_t width,
			std::uint16_t height, ClipSpaceConventions conventions = {});

	[[nodiscard]] bool isValid() const noexcept
	{
		return pipeline_.id() != 0 && accumulation_.isValid() && revealage_.isValid()
			&& result_.isValid();
	}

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

	ResourceFactory* factory_ = nullptr;
	Lotte::ComputePipeline pipeline_;
	Sampler sampler_;
	RenderTarget accumulation_;
	RenderTarget revealage_;
	RenderTarget result_;
	Buffer uniforms_;
	std::shared_ptr<Uniforms> uniformData_;
	ClipSpaceConventions conventions_;
};

/// @brief The transparency pass name used by the roadmap; the implementation is @ref WboitPass.
using TransparencyPass = WboitPass;

} // namespace Gfx
} // namespace Lotte

#endif // LTEWBOITPASS_HPP
