#ifndef LTEIBLPREFILTER_HPP
#define LTEIBLPREFILTER_HPP
/**
 * @file LteIblPrefilter.hpp
 * @brief GPU image-based-lighting prefilter: irradiance, GGX radiance mip chain and BRDF LUT.
 *
 * The pass is the GPU counterpart of `Material/LteEnvironment.*`'s CPU preprocessing. It
 * writes six-layer `Texture2DArray`s through the existing `StorageTextureArray` seam and a
 * 2D `StorageTarget` for the split-sum LUT; the forward shader then samples the arrays with
 * the shared cubemap face mapping in `Shaders/ibl_common.hlsl`. No cube texture is created,
 * because Kaldi's cube textures are upload-only and HLSL has no storage-cube type.
 *
 * @section lte_ibl_prefilter_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | compute-writable six-face targets | `StorageTextureArray` (`GFX/LteRenderTarget.hpp`) | a cube storage resource or a second array proxy |
 * | the 2D BRDF target | `StorageTarget` (`GFX/LteRenderTarget.hpp`) | a standalone storage-image wrapper |
 * | pipelines, sampler, uniforms and payload lifetime | `ResourceFactory` (`GFX/LteResourceFactory.hpp`) | a second resource cache |
 * | the cubemap face/UV rules and sampling math | `ibl_common.hlsl` (shared with `lambert.frag.hlsl`) and the CPU references in `Material/LteEnvironment.*` | a second cubemap implementation |
 * | barriers | `recordImageBarrier` (`GFX/LteRenderTarget.hpp`) | a private barrier encoder |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <cstdint>
#include <memory>
#include <vector>

namespace Lotte {
namespace Gfx {

/** @brief Dimensions and sample counts for the GPU IBL prefilter. */
struct IblPrefilterSettings {
	/** @brief Irradiance cube face edge in texels. */
	std::uint16_t irradianceSize = 16;
	/** @brief Prefiltered radiance level-0 face edge in texels. */
	std::uint16_t prefilterBaseSize = 64;
	/** @brief Number of GGX roughness mips (level 0 smooth, last roughness 1). */
	std::uint8_t prefilterLevelCount = 5;
	/** @brief Split-sum BRDF LUT edge in texels. */
	std::uint16_t brdfSize = 64;
	/** @brief Cosine-convolution sample count. */
	std::uint32_t irradianceSamples = 64;
	/** @brief GGX importance sample count per prefiltered texel. */
	std::uint32_t prefilterSamples = 64;
	/** @brief BRDF importance sample count per LUT texel. */
	std::uint32_t brdfSamples = 64;
};
/**
 * @brief Records the three GPU IBL preprocess dispatches and owns their target textures.
 *
 * Move-only, like the other GFX passes. The source is a sampled `TextureCube`; the outputs
 * are two `Texture2DArray`s (six faces, `+X,-X,+Y,-Y,+Z,-Z`) and one 2D BRDF LUT.
 */
class MH_LOTTE_API IblPrefilterPass {
public:
	IblPrefilterPass();
	~IblPrefilterPass();
	IblPrefilterPass(const IblPrefilterPass&) = delete;
	IblPrefilterPass& operator=(const IblPrefilterPass&) = delete;
	IblPrefilterPass(IblPrefilterPass&&) noexcept;
	IblPrefilterPass& operator=(IblPrefilterPass&&) noexcept;

	/**
	 * @brief Creates the three pipelines, the sampler, the output targets and uniform buffers.
	 * @param factory Factory that records every create/destroy command.
	 * @param settings Target extents and sample counts; zero extents or mip count are refused.
	 * @return The pass.
	 * @throws std::invalid_argument When an extent, level count or sample count is zero.
	 */
	[[nodiscard]] static IblPrefilterPass create(ResourceFactory& factory,
			const IblPrefilterSettings& settings = {});

	/** @brief True when all pipelines, targets and uniform buffers exist. */
	[[nodiscard]] bool isValid() const noexcept;
	/** @brief The settings the pass was built from. */
	[[nodiscard]] const IblPrefilterSettings& settings() const noexcept { return settings_; }
	/** @brief The six-layer irradiance `Texture2DArray` handle. */
	[[nodiscard]] Kld::HandleId irradianceTexture() const noexcept { return irradiance_.imageHandle(); }
	/** @brief The six-layer, multi-mip prefiltered radiance `Texture2DArray` handle. */
	[[nodiscard]] Kld::HandleId prefilteredTexture() const noexcept { return prefiltered_.imageHandle(); }
	/** @brief The 2D BRDF LUT image handle. */
	[[nodiscard]] Kld::HandleId brdfLutTexture() const noexcept { return brdfLut_.imageHandle(); }
	/** @brief Number of roughness mips in @ref prefilteredTexture. */
	[[nodiscard]] std::uint32_t prefilteredMipCount() const noexcept
	{
		return settings_.prefilterLevelCount;
	}
	/** @brief The irradiance pipeline handle. */
	[[nodiscard]] Kld::HandleId irradiancePipeline() const noexcept { return irradiancePipeline_.id(); }
	/** @brief The prefilter pipeline handle. */
	[[nodiscard]] Kld::HandleId prefilterPipeline() const noexcept { return prefilterPipeline_.id(); }
	/** @brief The BRDF pipeline handle. */
	[[nodiscard]] Kld::HandleId brdfPipeline() const noexcept { return brdfPipeline_.id(); }

	/**
	 * @brief Records irradiance, one prefilter dispatch per mip, and the BRDF LUT.
	 * @param sourceCube A sampled `TextureCube` holding the source radiance.
	 * @throws std::logic_error When the pass is invalid.
	 */
	void record(Kld::HandleId sourceCube);

private:
	/// @brief 16-byte block shared by the three IBL compute shaders.
	struct Uniforms {
		std::uint32_t faceSize = 0;
		std::uint32_t sampleCount = 0;
		float roughness = 0.0f;
		float pad0 = 0.0f;
	};
	static_assert(sizeof(Uniforms) == 16, "the IBL block must stay one 16-byte uniform block");

	ResourceFactory* factory_ = nullptr;
	IblPrefilterSettings settings_ {};
	Lotte::ComputePipeline irradiancePipeline_;
	Lotte::ComputePipeline prefilterPipeline_;
	Lotte::ComputePipeline brdfPipeline_;
	Sampler sampler_;
	StorageTextureArray irradiance_;
	StorageTextureArray prefiltered_;
	StorageTarget brdfLut_;
	Buffer irradianceUniform_;
	std::shared_ptr<Uniforms> irradianceUniformData_;
	std::vector<Buffer> prefilterUniforms_;
	std::vector<std::shared_ptr<Uniforms>> prefilterUniformData_;
	Buffer brdfUniform_;
	std::shared_ptr<Uniforms> brdfUniformData_;
};
} // namespace Gfx
} // namespace Lotte

#endif // LTEIBLPREFILTER_HPP
