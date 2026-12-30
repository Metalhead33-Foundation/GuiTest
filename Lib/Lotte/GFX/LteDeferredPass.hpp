#ifndef LTEDEFERREDPASS_HPP
#define LTEDEFERREDPASS_HPP
/**
 * @file LteDeferredPass.hpp
 * @brief Tier-5 Clustered Deferred opaque G-buffer + compute lighting pass and WBOIT composition.
 *
 * Implements the two-stage deferred path (`docs/SDK_ROADMAP.md` §7):
 *
 * 1. **G-buffer geometry pass** (`lambert.vert` + `gbuffer.frag`): writes four MRT targets
 *    (`RGBA8U` albedo+metallic, `RGBA16F` normal+roughness, `RGBA16F` emissive+AO, `RGBA16F`
 *    UV+flags) plus hardware depth. Per-draw `ObjectUniforms` and `DeferredSurfaceUniforms`
 *    buffers are pre-allocated **before** opening `RenderPassScope`.
 * 2. **Clustered lighting compute pass** (`deferred_lighting.comp`): evaluates directional sun
 *    plus clustered punctual point/spot lights sharing `pbr_shading.hlsl` with the forward pass
 *    (lifting the 32-sampled-texture / 16-sampler forward limit) and writes linear HDR radiance
 *    into a `StorageTarget`.
 * 3. **Transparent composition** (`recordWithWboit`): pairs directly with `WboitPass` sharing
 *    `depthImageHandle()` so forward WBOIT transparents depth-test against opaque geometry and
 *    composite over `litImageHandle()`.
 *
 * Also provides the CPU reference functions `packGBuffer`, `unpackGBuffer` and
 * `shadeDeferredSample` reusing `Material::shadePbr`, `Material::shadePunctualLights` and
 * `Material::multiBounceAO`.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteCamera.hpp>
#include <Lotte/GFX/LteForwardPass.hpp>
#include <Lotte/GFX/LteGraphMaterial.hpp>
#include <Lotte/GFX/LteLightClusters.hpp>
#include <Lotte/GFX/LteMesh.hpp>
#include <Lotte/GFX/LtePipeline.hpp>
#include <Lotte/GFX/LtePipelineCache.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/GFX/LteShaderLibrary.hpp>
#include <Lotte/GFX/LteWboitPass.hpp>
#include <Lotte/Material/LteLighting.hpp>
#include <Lotte/Material/LteShading.hpp>
#include <glm/glm.hpp>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace Lotte {
namespace Gfx {

/** @brief Unpacked surface attributes stored inside one Tier-5 G-buffer texel. */
struct GBufferSample {
	/** @brief Linear base albedo in `[0, 1]`. */
	glm::vec3 albedo { 1.0f };
	/** @brief Metalness in `[0, 1]`. */
	float metallic = 0.0f;
	/** @brief World-space unit shading normal. */
	glm::vec3 normal { 0.0f, 1.0f, 0.0f };
	/** @brief Perceptual roughness in `[kMinRoughness, 1]`. */
	float roughness = 0.5f;
	/** @brief Linear emissive radiance. */
	glm::vec3 emissive { 0.0f };
	/** @brief Ambient occlusion in `[0, 1]`. */
	float ambientOcclusion = 1.0f;
	/** @brief Base texture coordinates retained for detail/macro resolve. */
	glm::fvec2 baseUv { 0.0f };
	/** @brief True when lighting is bypassed (`albedo + emissive`). */
	bool unlit = false;
};

/** @brief Packed four-attachment G-buffer texel matching `gbuffer.frag.hlsl`. */
struct GBufferEncoded {
	/** @brief `SV_Target0`: `(albedo.rgb, metallic)`. */
	glm::fvec4 rt0 { 1.0f, 1.0f, 1.0f, 0.0f };
	/** @brief `SV_Target1`: `(normal.rgb * 0.5 + 0.5, roughness)`. */
	glm::fvec4 rt1 { 0.5f, 1.0f, 0.5f, 0.5f };
	/** @brief `SV_Target2`: `(emissive.rgb, ambientOcclusion)`. */
	glm::fvec4 rt2 { 0.0f, 0.0f, 0.0f, 1.0f };
	/** @brief `SV_Target3`: `(uv.xy, flags, 0)`. */
	glm::fvec4 rt3 { 0.0f };
};

/** @brief Packs @p sample into the four MRT attachments written by `gbuffer.frag.hlsl`. */
[[nodiscard]] MH_LOTTE_API GBufferEncoded packGBuffer(const GBufferSample& sample) noexcept;
/** @brief Unpacks four MRT attachments back into a @ref GBufferSample. */
[[nodiscard]] MH_LOTTE_API GBufferSample unpackGBuffer(const GBufferEncoded& encoded) noexcept;

/**
 * @brief CPU reference matching `deferred_lighting.comp.hlsl`.
 * @param sample Unpacked G-buffer surface sample.
 * @param worldPosition Reconstructed world-space surface position.
 * @param cameraPosition World-space eye position.
 * @param sun Directional sun + ambient light set.
 * @param lights Punctual point/spot lights assigned to this sample's cluster.
 * @return Linear HDR radiance.
 */
[[nodiscard]] MH_LOTTE_API glm::vec3 shadeDeferredSample(
	const GBufferSample& sample, const glm::vec3& worldPosition,
	const glm::vec3& cameraPosition, const Material::LightSet& sun,
	std::span<const Material::PunctualLight> lights) noexcept;

/** @brief Per-draw material uniform block matching `gbuffer.frag.hlsl` `b1` (64 bytes). */
struct DeferredSurfaceUniforms {
	/** @brief Linear base colour RGBA factor. */
	glm::fvec4 baseColour { 1.0f };
	/** @brief `(metallic, roughness, normalScale, occlusionStrength)`. */
	glm::fvec4 mrEmissive { 0.0f, 0.5f, 1.0f, 1.0f };
	/** @brief `(emissive.rgb, flags)` where bit 0 = unlit, bit 1 = alphaMask. */
	glm::fvec4 emissiveFlags { 0.0f };
	/** @brief `(alphaCutoff, 0, 0, 0)`. */
	glm::fvec4 alphaCutoff { 0.5f, 0.0f, 0.0f, 0.0f };
};
static_assert(sizeof(DeferredSurfaceUniforms) == 64, "DeferredSurfaceUniforms must be 64 bytes");

/** @brief Compute uniform block matching `deferred_lighting.comp.hlsl` `b0`. */
struct DeferredLightingUniforms {
	glm::mat4 inverseViewProjection { 1.0f };
	glm::fvec4 cameraPosition { 0.0f };
	glm::fvec4 lightDirection { 0.0f, 1.0f, 0.0f, 0.0f };
	glm::fvec4 lightColour { 0.0f };
	glm::fvec4 ambient { 0.0f };
	glm::fvec4 viewportInfo { 1.0f, 1.0f, 1.0f, 1.0f };
	glm::uvec4 clusterGrid { 0u, 0u, 0u, 0u };
	glm::fvec4 clusterSliceDepth { 0.0f, 0.0f, 0.0f, 0.0f };
	glm::fvec4 clearColour { 0.0f };
};

/** @brief Optional precompiled SPIR-V overrides for @ref DeferredPass. */
struct DeferredShaderOverrides {
	/** @brief Optional custom G-buffer vertex shader (defaults to `"lambert.vert"`). */
	std::optional<ShaderBinary> gbufferVertex;
	/** @brief Optional custom G-buffer fragment shader (defaults to `"gbuffer.frag"`). */
	std::optional<ShaderBinary> gbufferFragment;
	/** @brief Optional custom deferred lighting compute shader (defaults to `"deferred_lighting.comp"`). */
	std::optional<ShaderBinary> lightingCompute;
};

/** @brief One opaque draw submitted to @ref DeferredPass::recordGeometry(). */
struct DeferredDraw {
	MeshView mesh;
	MeshDrawRange range;
	glm::mat4 model { 1.0f };
	glm::fvec4 tint { 1.0f };
	DeferredSurfaceUniforms surface;
	Kld::HandleId baseColourTexture = 0;
	Kld::HandleId metallicRoughnessTexture = 0;
	Kld::HandleId normalTexture = 0;
	Kld::HandleId occlusionTexture = 0;
	Kld::HandleId emissiveTexture = 0;
	Kld::CullMode cull = Kld::CullMode::Back;
	/** @brief Optional per-draw custom G-buffer graphics pipeline. */
	const Pipeline* customPipeline = nullptr;
	/** @brief Optional node-graph material (`SurfaceOutput`, 4 MRTs); requires @ref pipelineCache. */
	const GraphMaterialInstance* graphMaterial = nullptr;
	/** @brief Pipeline cache used when @ref customPipeline or @ref graphMaterial is non-null. */
	MaterialPipelineCache* pipelineCache = nullptr;
};

/** @brief Frame lighting inputs for @ref DeferredPass::recordLighting(). */
struct DeferredLightingSettings {
	Camera camera;
	Material::LightSet sun;
	std::span<const Material::PunctualLight> punctualLights;
	ClusterGrid clusterGrid;
	const ClusterLightLists* clusterLists = nullptr;
	glm::vec3 clearColor { 0.0f };
};

/** @brief Tier-5 Clustered Deferred opaque renderer with WBOIT transparent composition seam. */
class MH_LOTTE_API DeferredPass {
public:
	DeferredPass();
	~DeferredPass();

	DeferredPass(const DeferredPass&) = delete;
	DeferredPass& operator=(const DeferredPass&) = delete;
	DeferredPass(DeferredPass&&) noexcept;
	DeferredPass& operator=(DeferredPass&&) noexcept;

	/**
	 * @brief Creates the 4-MRT G-buffer, HDR storage target and deferred pipelines.
	 * @param factory Factory owning all created resources.
	 * @param width Render width in pixels; must be non-zero.
	 * @param height Render height in pixels; must be non-zero.
	 * @param hdrFormat Output radiance target format.
	 * @param depthFormat G-buffer depth format.
	 */
	[[nodiscard]] static DeferredPass create(
		ResourceFactory& factory, std::uint16_t width, std::uint16_t height,
		Kld::TextureFormat hdrFormat = Kld::TextureFormat::RGBA16F,
		Kld::TextureFormat depthFormat = Kld::TextureFormat::DEPTH_COMPONENT24);

	/** @brief Creates a @ref DeferredPass with custom precompiled SPIR-V shader overrides. */
	[[nodiscard]] static DeferredPass create(
		ResourceFactory& factory, std::uint16_t width, std::uint16_t height,
		const DeferredShaderOverrides& shaders,
		Kld::TextureFormat hdrFormat = Kld::TextureFormat::RGBA16F,
		Kld::TextureFormat depthFormat = Kld::TextureFormat::DEPTH_COMPONENT24);

	/** @brief Creates a @ref DeferredPass resolving stages through @p library. */
	[[nodiscard]] static DeferredPass create(
		ResourceFactory& factory, std::uint16_t width, std::uint16_t height,
		const ShaderLibrary& library,
		const Material::CustomShaderSpec& spec,
		Kld::TextureFormat hdrFormat = Kld::TextureFormat::RGBA16F,
		Kld::TextureFormat depthFormat = Kld::TextureFormat::DEPTH_COMPONENT24);

	/** @brief True when G-buffer, HDR target and both pipelines are valid. */
	[[nodiscard]] bool isValid() const noexcept
	{
		return gbuffer_.isValid() && litTarget_.isValid()
			&& gbufferPipeline_.id() != 0 && lightingPipeline_.id() != 0;
	}
	/** @brief Render width in pixels. */
	[[nodiscard]] std::uint16_t width() const noexcept { return width_; }
	/** @brief Render height in pixels. */
	[[nodiscard]] std::uint16_t height() const noexcept { return height_; }
	/** @brief The four-attachment MRT G-buffer render target. */
	[[nodiscard]] const RenderTarget& gbuffer() const noexcept { return gbuffer_; }
	/** @brief The lit HDR storage target written by @ref recordLighting(). */
	[[nodiscard]] const StorageTarget& litTarget() const noexcept { return litTarget_; }
	/** @brief Depth image handle shared with @ref WboitPass and post-processing passes. */
	[[nodiscard]] Kld::HandleId depthImageHandle() const noexcept
	{
		return gbuffer_.depthImage().id();
	}
	/** @brief Lit HDR image handle written by @ref recordLighting(). */
	[[nodiscard]] Kld::HandleId litImageHandle() const noexcept { return litTarget_.imageHandle(); }

	/**
	 * @brief Records the opaque G-buffer geometry pass.
	 *
	 * All uniform buffers (`FrameUniforms`, per-draw `ObjectUniforms` and
	 * `DeferredSurfaceUniforms`) are pre-created before `RenderPassScope` opens.
	 */
	void recordGeometry(std::span<const DeferredDraw> draws, const Camera& camera,
						bool clear = true);

	/**
	 * @brief Transitions G-buffer attachments and dispatches clustered deferred lighting.
	 */
	void recordLighting(const DeferredLightingSettings& settings);

	/**
	 * @brief Records G-buffer geometry, clustered lighting, and forward WBOIT composition.
	 * @param opaqueDraws Opaque geometry rendered into the G-buffer.
	 * @param settings Camera, sun and clustered punctual lights.
	 * @param wboit WBOIT pass (created with `sharedDepth = depthImageHandle()` for depth rejection).
	 * @param transparentDraws Transparent geometry drawn through WBOIT.
	 * @param clearGBuffer Whether to clear the G-buffer before opaque draws.
	 */
	void recordWithWboit(std::span<const DeferredDraw> opaqueDraws,
						 const DeferredLightingSettings& settings,
						 WboitPass& wboit,
						 std::span<const WboitEmitDraw> transparentDraws,
						 bool clearGBuffer = true);

private:
	struct GBufferLayout;
	struct LightingLayout;

	ResourceFactory* factory_ = nullptr;
	std::uint16_t width_ = 0;
	std::uint16_t height_ = 0;

	RenderTarget gbuffer_;
	StorageTarget litTarget_;
	std::shared_ptr<GBufferLayout> gbufferLayout_;
	Lotte::Pipeline gbufferPipeline_;
	Lotte::ComputePipeline lightingPipeline_;
	Lotte::Sampler linearSampler_;
	Lotte::Sampler materialSampler_;
	Lotte::Texture whiteFallback_;
	Lotte::Texture flatNormalFallback_;
	Lotte::Texture blackFallback_;

	std::shared_ptr<Buffer> frameBuffer_;
	std::vector<Buffer> lastGeometryBuffers_;
	std::shared_ptr<Buffer> lightingUniformBuffer_;
	std::shared_ptr<Buffer> punctualBuffer_;
	std::shared_ptr<Buffer> clusterCountBuffer_;
	std::shared_ptr<Buffer> clusterIndexBuffer_;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTEDEFERREDPASS_HPP
