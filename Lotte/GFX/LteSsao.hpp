#ifndef LTESSAO_HPP
#define LTESSAO_HPP
/**
 * @file LteSsao.hpp
 * @brief A deliberately small, depth-only screen-space ambient-occlusion pass.
 *
 * The pass is the cheapest AO tier: it reads the scene's sampleable depth attachment, reconstructs
 * world positions with the inverse view-projection, and compares a short spiral of neighbours. It
 * does not need a normal G-buffer, which is why it can sit in front of the existing forward shading
 * without changing the renderer's architecture.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteClipSpaceConventions.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/GFX/LteScreenSpace.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>

namespace Lotte {
namespace Gfx {

/** @brief Records the depth-only AO composite into whatever pass is open. */
class MH_LOTTE_API SsaoPass {
public:
	SsaoPass();
	~SsaoPass();
	SsaoPass(const SsaoPass&) = delete;
	SsaoPass& operator=(const SsaoPass&) = delete;
	SsaoPass(SsaoPass&&) noexcept;
	SsaoPass& operator=(SsaoPass&&) noexcept;

	/** @brief Creates the shader pipeline, sampler and uniform block. */
	[[nodiscard]] static SsaoPass create(ResourceFactory& factory,
		ClipSpaceConventions conventions = {});
	[[nodiscard]] bool isValid() const noexcept { return pipeline_.id() != 0; }

	/**
	 * @brief Records the AO-modulated scene colour.
	 * @param sceneColor Linear HDR scene colour.
	 * @param sceneDepth Sampleable depth attachment of the scene.
	 * @param inverseViewProjection Inverse of the frame's view-projection.
	 * @param settings AO radius/strength/bias.
	 * @param width Target width in pixels.
	 * @param height Target height in pixels.
	 */
	void record(Kld::HandleId sceneColor, Kld::HandleId sceneDepth,
		const glm::mat4& inverseViewProjection, const SsaoSettings& settings,
		std::uint16_t width, std::uint16_t height);

private:
	struct Uniforms;
	ResourceFactory* factory_ = nullptr;
	Lotte::Pipeline pipeline_;
	Sampler sampler_;
	Buffer uniforms_;
	std::shared_ptr<Uniforms> uniformData_;
	ClipSpaceConventions conventions_;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTESSAO_HPP
