#ifndef LTESKYBOX_HPP
#define LTESKYBOX_HPP
/**
 * @file LteSkybox.hpp
 * @brief Fullscreen cube-map skybox pass.
 *
 * A skybox is one fullscreen draw before the opaque scene: the fragment stage reconstructs a
 * world-space ray from the pixel and the inverse view-projection, samples a `TextureCube` and
 * returns linear radiance. It has no depth test and no depth write, so the forward geometry
 * covers it; whatever the scene leaves uncovered shows the sky.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteClipSpaceConventions.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>
#include <optional>

namespace Lotte {
namespace Gfx {

/**
 * @brief The skybox constants, matching `skybox.comp.hlsl`'s cbuffer.
 */
struct SkyboxUniforms {
	glm::mat4 inverseViewProjection { 1.0f };
	glm::fvec4 skyParameters { 1.0f, 0.0f, 0.0f, 0.0f };
	/// @brief `x` atmosphere enabled, `yz` sun direction (world space), `w` reserved.
	glm::fvec4 atmosphereParameters { 0.0f, 0.0f, 1.0f, 0.0f };
	/// @brief x/y one destination texel, z/w destination size.
	glm::fvec4 targetRect { 1.0f, 1.0f, 1.0f, 1.0f };
	/// @brief x enables the 3D azimuth sky-view LUT at slot 2.
	glm::fvec4 skyViewParameters { 0.0f, 0.0f, 0.0f, 0.0f };
};
static_assert(sizeof(SkyboxUniforms) == 128, "SkyboxUniforms must match the std140 block");

/** @brief Records the fullscreen cube-map skybox draw. Move-only. */
class MH_LOTTE_API SkyboxPass {
public:
	SkyboxPass();
	~SkyboxPass();
	SkyboxPass(const SkyboxPass&) = delete;
	SkyboxPass& operator=(const SkyboxPass&) = delete;
	SkyboxPass(SkyboxPass&&) noexcept;
	SkyboxPass& operator=(SkyboxPass&&) noexcept;

	/**
	 * @brief Creates the pipeline, sampler and embedded shader modules.
	 * @param factory Factory that records create/destroy commands.
	 * @param conventions Clip-space conventions used to convert the viewport.
	 */
	[[nodiscard]] static SkyboxPass create(ResourceFactory& factory,
						  ClipSpaceConventions conventions = {});

	/** @brief True when the pipeline and sampler exist. */
	[[nodiscard]] bool isValid() const noexcept { return pipeline_.id() != 0; }

	/**
	 * @brief Prepares the per-frame uniform buffer; must be called outside a render pass.
	 * @param inverseViewProjection Inverse of the frame's **canonical** view-projection
	 *        (`Gfx::Camera::canonicalViewProjection()`). The shader builds the view ray in
	 *        canonical (`+y` up) clip space from a top-left uv, so a backend-mirrored matrix would
	 *        flip the sky on Vulkan.
	 * @param intensity Sky radiance multiplier.
	 */
	void prepare(const glm::mat4& inverseViewProjection, float intensity = 1.0f);
	/** @brief Enables the precomputed atmosphere LUT term and stores the sun direction. */
	void prepareAtmosphere(const glm::vec3& sunDirection, bool enabled = true) noexcept;
	/** @brief Selects the 3D azimuth sky-view LUT (slot 2) when enabled. */
	void prepareSkyView(bool enabled = true) noexcept;
	/**
	 * @brief Records one skybox draw into the currently open render pass.
	 * @param target Scene target whose viewport is set.
	 * @param cube `TextureCube` handle; `0` skips the draw.
	 * @throws std::logic_error When the pass is invalid.
	 */
	void record(const RenderTarget& target, Kld::HandleId cube);
	/** @brief Records one skybox draw with an optional atmosphere LUT texture at slot 1. */
	void record(const RenderTarget& target, Kld::HandleId cube, Kld::HandleId atmosphereLut);
	/** @brief Records one skybox draw with the 2D LUT and optional 3D sky-view LUT at slot 2. */
	void record(const RenderTarget& target, Kld::HandleId cube, Kld::HandleId atmosphereLut,
			Kld::HandleId skyViewLut);

private:
	ResourceFactory* factory_ = nullptr;
	Lotte::ComputePipeline pipeline_;
	Lotte::Sampler sampler_;
	Lotte::Sampler atmosphereSampler_;
	Lotte::Sampler skyViewSampler_;
	std::optional<Texture> atmosphereFallback_;
	std::optional<Texture> skyViewFallback_;
	glm::fvec4 atmosphereState { 0.0f, 0.0f, 1.0f, 0.0f };
	glm::fvec4 skyViewState { 0.0f, 0.0f, 0.0f, 0.0f };
	std::shared_ptr<SkyboxUniforms> uniformData_;
	Lotte::Buffer uniforms_;
	ClipSpaceConventions conventions_;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTESKYBOX_HPP
