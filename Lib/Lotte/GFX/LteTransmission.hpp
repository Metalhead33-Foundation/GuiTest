#ifndef LTETRANSMISSIONPASS_HPP
#define LTETRANSMISSIONPASS_HPP
/**
 * @file LteTransmission.hpp
 * @brief The bounded screen-space transmission/refraction pass.
 *
 * Reads the scene colour, depth, geometric normal, a per-pixel transmission record and a
 * per-pixel volume record written by the forward pass, reconstructs world positions and marches
 * the refracted ray a bounded number of screen-space steps. Writes resolved linear scene colour
 * to a separate target so the chain can sample the source without a feedback loop.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteClipSpaceConventions.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <glm/glm.hpp>
#include <array>
#include <cstdint>
#include <memory>
#include <optional>

namespace Lotte {
namespace Gfx {

/** @brief Bounds and tolerances of the screen-space refraction pass. */
struct TransmissionSettings {
	std::uint32_t maxSteps = 24;  ///< Hard bound on samples per refracted channel.
	float stepLength = 0.05f;     ///< World-space length projected per step.
	float hitTolerance = 0.01f;   ///< Depth margin for a background hit.
	float thicknessScale = 1.0f;  ///< Multiplier on the solid path length (`RefractionType::Solid`); a shell ignores it.
};

/** @brief Records the bounded screen-space transmission resolve into the open pass. */
class MH_LOTTE_API TransmissionPass {
public:
	TransmissionPass();
	~TransmissionPass();
	TransmissionPass(const TransmissionPass&) = delete;
	TransmissionPass& operator=(const TransmissionPass&) = delete;
	TransmissionPass(TransmissionPass&&) noexcept;
	TransmissionPass& operator=(TransmissionPass&&) noexcept;

	/** @brief Creates the shader pipeline, sampler and uniform block. */
	[[nodiscard]] static TransmissionPass create(ResourceFactory& factory,
		ClipSpaceConventions conventions = {});
	/** @brief True when the pipeline exists. */
	[[nodiscard]] bool isValid() const noexcept { return pipeline_.id() != 0; }

	/**
	 * @brief Records the fullscreen transmission resolve.
	 * @param opaqueColor Linear opaque scene colour (background for refraction/misses).
	 * @param opaqueDepth Opaque scene depth attachment (`[0, 1]`).
	 * @param surfaceColor Forward colour of the transmissive surface itself.
	 * @param surfaceDepth Depth of the transmissive surface.
	 * @param surfaceNormal Encoded world normal of the transmissive surface.
	 * @param transmissionData `r` the screen-space transmission request (the forward shader zeroes
	 *        it for a `RefractionMode::Cubemap` material, whose transmitted light it already added,
	 *        so the pass hands the pixel back), `g` IOR, `b` the refraction offset length
	 *        (`Material::refractionOffsetLength`: zero for a `RefractionType::Thin` shell),
	 *        `a` dispersion.
	 * @param volumeData `rgb` attenuation colour, `a` attenuation distance (`<= 0`/huge disables);
	 *        **negative** when the material is a `RefractionType::Thin` shell - the magnitude is
	 *        the distance and the sign is the shell flag, so the pass still absorbs over the micro
	 *        thickness in `transmissionData.b` while marching nothing.
	 * @param inverseViewProjection Inverse of the frame's view-projection.
	 * @param cameraPosition World-space camera position.
	 * @param settings Step bounds and scale.
	 * @param width Target width in pixels.
	 * @param height Target height in pixels.
	 * @param destination Storage-capable output image (a render target's colour image).
	 * @param hierarchy Optional farthest-channel Hi-Z chain (`DepthHierarchyPass::farthestImageHandle()`,
	 *        built from @p opaqueDepth this frame); `0` runs the bounded step march.
	 * @param hierarchyLevels Level count of @p hierarchy (`DepthHierarchyPass::levelCount()`);
	 *        ignored when @p hierarchy is `0`. With a chain bound the shader traverses its
	 *        farthest channel (`transmission.comp.hlsl`: `traceHierarchy`), the GPU twin of
	 *        `marchScreenSpaceRefraction`'s Hi-Z path: tiles whose every depth is in front of the
	 *        transmissive entry plane are skipped, because a refraction hit needs a background
	 *        *behind* it.
	 */
	void record(Kld::HandleId opaqueColor, Kld::HandleId opaqueDepth,
		Kld::HandleId surfaceColor, Kld::HandleId surfaceDepth,
		Kld::HandleId surfaceNormal, Kld::HandleId transmissionData,
		Kld::HandleId volumeData,
		const glm::mat4& inverseViewProjection, const glm::vec3& cameraPosition,
		const TransmissionSettings& settings, std::uint16_t width, std::uint16_t height,
		Kld::HandleId destination, Kld::HandleId hierarchy = 0,
		std::uint32_t hierarchyLevels = 0);

private:
	struct Uniforms {
		glm::mat4 inverseViewProjection { 1.0f };
		glm::mat4 viewProjection { 1.0f };
		glm::fvec4 cameraPosition { 0.0f };
		glm::fvec4 parameters { 0.05f, 0.01f, 1.0f, 24.0f };
		glm::fvec4 texelSize { 0.0f };
		/// x level count of the Hi-Z chain, y 1 to traverse it, z/w reserved.
		glm::fvec4 hierarchyInfo { 0.0f, 0.0f, 0.0f, 0.0f };
	};
	static_assert(sizeof(Uniforms) == 192,
				  "TransmissionPass uniforms must stay a 192-byte std140 block");
	ResourceFactory* factory_ = nullptr;
	Lotte::ComputePipeline pipeline_;
	Sampler sampler_;
	Buffer uniforms_;
	std::shared_ptr<Uniforms> uniformData_;
	ClipSpaceConventions conventions_;
	/// @brief "No Hi-Z chain" fallback bound at slot 7: one `R32F` texel, never read when the
	///        traversal flag is clear (a declared binding must still have a descriptor).
	std::optional<Texture> hierarchyFallback_;
	std::array<float, 1> hierarchyFallbackTexel_ { 0.0f };
};

}
}
#endif // LTETRANSMISSIONPASS_HPP
