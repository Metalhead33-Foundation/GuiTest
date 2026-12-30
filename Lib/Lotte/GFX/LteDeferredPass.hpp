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
#include <Lotte/GFX/LteInstancing.hpp>
#include <Lotte/GFX/LteLightClusters.hpp>
#include <Lotte/GFX/LteMesh.hpp>
#include <Lotte/GFX/LteMorphUpload.hpp>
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

/**
 * @brief True when a draw can be shaded accurately by the Tier-5 G-buffer + deferred lighting pass.
 *
 * Returns @c false for frame-level or extended material features handled only by the forward
 * uber-shader (probes, hashed alpha, SSD, custom IOR/specular/dispersion, clearcoat, sheen,
 * iridescence, anisotropy, transmission/volume, scatter/multiscatter, parallax/height maps,
 * detail/macro layers, portals, or non-identity UV transforms / UV1 selection) so a hybrid
 * renderer can route them straight to `ForwardPass` targeting @ref DeferredPass::litTarget().
 */
[[nodiscard]] MH_LOTTE_API bool isDeferredGBufferEligible(
	const FrameUniforms& frame, const Material::SurfaceConstants& surface,
	const MaterialSurfaceUniforms& materialSurface, const MaterialTextureHandles& textures,
	bool ssdEnabled) noexcept;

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
	/** @brief `(mode, intensity, diffuseMip, maxSpecularMip)` where mode 0=ambient, 1=raw cube, 2=prefiltered IBL. */
	glm::fvec4 environmentParameters { 0.0f, 1.0f, 6.0f, 9.0f };
	/** @brief `(enableSkybox, skyboxIntensity, 0, 0)`. */
	glm::fvec4 skyParameters { 0.0f, 1.0f, 0.0f, 0.0f };
	/** @brief Exponential distance fog `(rgb linear colour, w density)`. */
	glm::fvec4 fogParameters { 0.0f };
};
static_assert(sizeof(DeferredLightingUniforms) == 240,
			  "DeferredLightingUniforms must match std140 layout");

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
	/** @brief Optional morph target buffer for animated blend-shape meshes (`lambert_morph.vert`). */
	UploadedMorphTargets* morph = nullptr;
	/** @brief CPU morph target set paired with @ref morph (weights updated before the pass). */
	const MorphTargetSet* morphSet = nullptr;
	/** @brief First vertex index of this draw inside @ref morph's vertex buffer. */
	std::uint32_t morphVertexBase = 0u;
	/** @brief Optional `InstanceBuffer` handle for instanced draws (`lambert_instanced.vert`). */
	Kld::HandleId instanceBuffer = 0u;
	/** @brief Number of instance records uploaded in @ref instanceBuffer. */
	std::uint32_t instanceCount = 0u;
};

/** @brief Shadow uniform block matching `deferred_lighting.comp.hlsl` `b1`. */
struct DeferredShadowUniforms {
	/** @brief Cascade 0 light view-projection matrix. */
	glm::mat4 lightViewProjection { 1.0f };
	/** @brief Cascade 1 light view-projection matrix. */
	glm::mat4 lightViewProjection1 { 1.0f };
	/** @brief Cascade 2 light view-projection matrix. */
	glm::mat4 lightViewProjection2 { 1.0f };
	/** @brief `(enabled, oneTexel, normalBias, slopeBias)` for directional cascades. */
	glm::fvec4 shadowParameters { 0.0f };
	/** @brief `(split0, split1, cascadeCount, blendBandFraction)`. */
	glm::fvec4 shadowCascadeSplits { 0.0f };
	/** @brief `(cascadeAtlasCols, cascadeAtlasRows, spotAtlasCols, pointAtlasCols)`. */
	glm::fvec4 shadowAtlas { 0.0f };
	/** @brief `(pcfGridSize, spotAtlasRows, pointAtlasRows, filterMode)`. */
	glm::fvec4 shadowQuality { 0.0f };
	/** @brief PCSS `(lightSize, blockerRadius, samples, maxPenumbra)` or VSM `(minVar, bleed, 0, 0)`. */
	glm::fvec4 shadowFilterParameters { 0.0f };
	/** @brief Per-slot spot shadow `(enabled, oneTexel, normalBias, lightIndex)`. */
	std::array<glm::fvec4, MaxSpotShadowLights> spotShadowArrayParameters {};
	/** @brief Per-slot spot shadow view-projection matrices. */
	std::array<glm::mat4, MaxSpotShadowLights> spotShadowViewProjections {};
	/** @brief Per-slot point shadow `(enabled, oneTexel, normalBias, lightIndex)`. */
	std::array<glm::fvec4, MaxPointShadowLights> pointShadowArrayParameters {};
	/** @brief Per-slot, per-face point shadow view-projection matrices. */
	std::array<std::array<glm::mat4, 6>, MaxPointShadowLights> pointShadowViewProjections {};
};
static_assert(sizeof(DeferredShadowUniforms) == 2192,
			  "DeferredShadowUniforms must match std140 layout");

/** @brief Shadow map handles, constants and ambient darkening passed to @ref DeferredPass::recordLighting(). */
struct DeferredShadowInputs {
	/** @brief Directional cascade 0 depth image, or the combined cascade atlas when `shadowAtlas` is active. */
	Kld::HandleId directionalMap0 = 0;
	/** @brief Optional separate cascade 1 depth image (unused in atlas mode). */
	Kld::HandleId directionalMap1 = 0;
	/** @brief Optional separate cascade 2 depth image (unused in atlas mode). */
	Kld::HandleId directionalMap2 = 0;
	/** @brief Optional 2x2 spot shadow atlas depth image. */
	Kld::HandleId spotAtlas = 0;
	/** @brief Optional 6x4 point shadow face atlas depth image. */
	Kld::HandleId pointAtlas = 0;
	/** @brief Shadow matrices and parameters uploaded to `b1`. */
	DeferredShadowUniforms uniforms {};
	/** @brief Strength in `[0, 1]` by which sun shadow visibility darkens ambient radiance (`frame.ambient.w`). */
	float ambientShadowStrength = 0.0f;

	/**
	 * @brief Populates shadow constants and handles from a @ref FrameUniforms block.
	 *
	 * Disables directional, spot, or point shadow flags when their corresponding handle is `0`.
	 */
	[[nodiscard]] MH_LOTTE_API static DeferredShadowInputs fromFrame(
		const FrameUniforms& frame,
		Kld::HandleId cascadeAtlasOrMap0,
		Kld::HandleId spotShadowAtlas = 0,
		Kld::HandleId pointShadowAtlas = 0,
		Kld::HandleId cascadeMap1 = 0,
		Kld::HandleId cascadeMap2 = 0) noexcept;
};

/** @brief Environment IBL, skybox and exponential fog inputs for @ref DeferredPass::recordLighting(). */
struct DeferredEnvironmentInputs {
	/** @brief Optional environment `TextureCube` used for skybox background and mode-1 IBL. */
	Kld::HandleId environmentCube = 0;
	/** @brief Optional precomputed diffuse irradiance `Texture2DArray` (6 layers) for mode-2 IBL. */
	Kld::HandleId irradianceCube = 0;
	/** @brief Optional precomputed specular prefiltered `Texture2DArray` (6 layers) for mode-2 IBL. */
	Kld::HandleId prefilteredCube = 0;
	/** @brief Optional split-sum BRDF LUT `Texture2D` for mode-2 IBL. */
	Kld::HandleId brdfLut = 0;
	/** @brief `(mode, intensity, diffuseMip, maxSpecularMip)` matching `FrameUniforms::environmentParameters`. */
	glm::fvec4 environmentParameters { 0.0f, 1.0f, 6.0f, 9.0f };
	/** @brief Exponential distance fog `(rgb linear colour, w density)` matching `FrameUniforms::fogParameters`. */
	glm::fvec4 fogParameters { 0.0f };
	/** @brief Linear radiance multiplier applied to background skybox pixels. */
	float skyboxIntensity = 1.0f;
	/** @brief When true and @ref environmentCube is non-zero, background depth pixels sample the skybox cubemap. */
	bool renderSkybox = false;

	/**
	 * @brief Populates environment, skybox and fog inputs from a @ref FrameUniforms block.
	 *
	 * Falls back cleanly from prefiltered IBL (mode 2) to raw cubemap IBL (mode 1) when any
	 * prefiltered handle is `0`, and to constant ambient (mode 0) when @p environmentCubeHandle is `0`.
	 */
	[[nodiscard]] MH_LOTTE_API static DeferredEnvironmentInputs fromFrame(
		const FrameUniforms& frame,
		Kld::HandleId environmentCubeHandle,
		Kld::HandleId irradianceHandle = 0,
		Kld::HandleId prefilteredHandle = 0,
		Kld::HandleId brdfLutHandle = 0,
		bool enableSkybox = true,
		float skyIntensity = 1.0f) noexcept;
};

/** @brief Rectangular area-light uniform block matching `deferred_lighting.comp.hlsl` `b2`. */
struct DeferredAreaLightUniforms {
	/** @brief `x`: active rectangular area light count (`<= MaxAreaLights`). */
	glm::uvec4 areaCount { 0u };
	/** @brief Per-light `(centre.xyz, width)`. */
	std::array<glm::fvec4, MaxAreaLights> areaPositionWidth {};
	/** @brief Per-light `(right.xyz, height)`. */
	std::array<glm::fvec4, MaxAreaLights> areaRightHeight {};
	/** @brief Per-light `(up.xyz, 0)`. */
	std::array<glm::fvec4, MaxAreaLights> areaUp {};
	/** @brief Per-light linear RGB radiance. */
	std::array<glm::fvec4, MaxAreaLights> areaColour {};

	/** @brief Copies rectangular area lights from a @ref PunctualLightBlock, clamping count to @ref MaxAreaLights. */
	[[nodiscard]] MH_LOTTE_API static DeferredAreaLightUniforms fromLights(
		const PunctualLightBlock& lights) noexcept;
};
static_assert(sizeof(DeferredAreaLightUniforms) == 528,
			  "DeferredAreaLightUniforms must match std140 layout");

/** @brief Frame lighting inputs for @ref DeferredPass::recordLighting(). */
struct DeferredLightingSettings {
	Camera camera;
	Material::LightSet sun;
	std::span<const Material::PunctualLight> punctualLights;
	ClusterGrid clusterGrid;
	const ClusterLightLists* clusterLists = nullptr;
	DeferredShadowInputs shadows {};
	DeferredEnvironmentInputs environment {};
	DeferredAreaLightUniforms areaLights {};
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

	/** @brief True when G-buffer, HDR lit target and all deferred pipelines are valid. */
	[[nodiscard]] bool isValid() const noexcept
	{
		return gbuffer_.isValid() && litTarget_.isValid()
			&& gbufferPipeline_.id() != 0 && gbufferMorphPipeline_.id() != 0
			&& gbufferInstancedPipeline_.id() != 0 && lightingPipeline_.id() != 0;
	}
	/** @brief Render width in pixels. */
	[[nodiscard]] std::uint16_t width() const noexcept { return width_; }
	/** @brief Render height in pixels. */
	[[nodiscard]] std::uint16_t height() const noexcept { return height_; }
	/** @brief The four-attachment MRT G-buffer render target. */
	[[nodiscard]] const RenderTarget& gbuffer() const noexcept { return gbuffer_; }
	/**
	 * @brief The 5-MRT lit HDR render target written by @ref recordLighting() and shared with
	 *        hybrid forward overlays (`ForwardPass`, `WaterPass`, `GrassDraw`).
	 *
	 * Attachment 0 is linear HDR colour, attachment 1 aliases `gbuffer().colorImage(1)` (world
	 * normal), attachment 2 is indirect ambient + specular share, attachments 3/4 are the
	 * forward transmission/volume slots, and depth aliases `gbuffer().depthImage()`.
	 */
	[[nodiscard]] const RenderTarget& litTarget() const noexcept { return litTarget_; }
	/** @brief Depth image handle shared with @ref WboitPass, @ref litTarget(), and post-processing passes. */
	[[nodiscard]] Kld::HandleId depthImageHandle() const noexcept
	{
		return gbuffer_.depthImage().id();
	}
	/** @brief Lit HDR image handle written by @ref recordLighting() (attachment 0 of @ref litTarget()). */
	[[nodiscard]] Kld::HandleId litImageHandle() const noexcept { return litTarget_.colorImageHandle(0); }
	/** @brief Shared world-space normal image handle (G-buffer attachment 1 / @ref litTarget() attachment 1). */
	[[nodiscard]] Kld::HandleId normalImageHandle() const noexcept { return gbuffer_.colorImage(1).id(); }
	/** @brief Indirect ambient + specular-share image handle consumed by `HdrChain::resolveWithInputs()` SSAO. */
	[[nodiscard]] Kld::HandleId ambientImageHandle() const noexcept { return litTarget_.colorImageHandle(2); }

	/**
	 * @brief Transitions @ref litTarget() attachments for forward rendering after @ref recordLighting().
	 *
	 * Moves colour/ambient/normal from `ShaderRead` to `ColorAttachment` and depth from
	 * `ShaderRead` to `DepthStencilAttachment` so hybrid forward draws can load and update them.
	 */
	void recordPrepareForwardOverlay();

	/**
	 * @brief Transitions @ref litTarget() attachments back to `ShaderRead` for SSR or post-processing.
	 */
	void recordPreparePostResolve();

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
	struct GBufferMorphLayout;
	struct GBufferInstancedLayout;
	struct LightingLayout;

	ResourceFactory* factory_ = nullptr;
	std::uint16_t width_ = 0;
	std::uint16_t height_ = 0;

	// `gbuffer_` MUST be declared before `litTarget_` because `litTarget_` borrows
	// `gbuffer_.colorImage(1)` and `gbuffer_.depthImage()` as non-owning external attachments.
	RenderTarget gbuffer_;
	RenderTarget litTarget_;
	std::shared_ptr<GBufferLayout> gbufferLayout_;
	std::shared_ptr<GBufferMorphLayout> gbufferMorphLayout_;
	std::shared_ptr<GBufferInstancedLayout> gbufferInstancedLayout_;
	Lotte::Pipeline gbufferPipeline_;
	Lotte::Pipeline gbufferMorphPipeline_;
	Lotte::Pipeline gbufferInstancedPipeline_;
	Lotte::ComputePipeline lightingPipeline_;
	std::shared_ptr<glm::fvec4> morphFallbackData_;
	Lotte::Buffer morphFallback_;
	std::shared_ptr<std::vector<glm::fvec4>> instanceFallbackData_;
	Lotte::Buffer instanceFallback_;
	Lotte::Sampler linearSampler_;
	Lotte::Sampler shadowSampler_;
	Lotte::Sampler environmentSampler_;
	Lotte::Sampler materialSampler_;
	Lotte::Texture whiteFallback_;
	Lotte::Texture flatNormalFallback_;
	Lotte::Texture blackFallback_;
	Lotte::Texture shadowFallback_;
	Lotte::Texture environmentFallback_;
	Lotte::Texture environmentArrayFallback_;

	std::shared_ptr<Buffer> frameBuffer_;
	std::vector<Buffer> lastGeometryBuffers_;
	std::shared_ptr<Buffer> lightingUniformBuffer_;
	std::shared_ptr<Buffer> shadowUniformBuffer_;
	std::shared_ptr<Buffer> areaLightUniformBuffer_;
	std::shared_ptr<Buffer> punctualBuffer_;
	std::shared_ptr<Buffer> clusterCountBuffer_;
	std::shared_ptr<Buffer> clusterIndexBuffer_;
	std::shared_ptr<std::vector<glm::fvec4>> ltcTableData_;
	Lotte::Buffer ltcTableBuffer_;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTEDEFERREDPASS_HPP
