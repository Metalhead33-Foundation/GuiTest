#ifndef LTEFORWARDPASS_HPP
#define LTEFORWARDPASS_HPP
/**
 * @file LteForwardPass.hpp
 * @brief The first renderer: a camera, a target, one Lambert surface, one draw.
 *
 * This is step 2 of `docs/graphics/RENDERING_ROADMAP.md` §7, and it is deliberately the smallest
 * thing that can be called a renderer: it records **one** pass into a `RenderTarget`, binds **one**
 * pipeline, binds **one** mesh and draws **one** range. Tier 0 of the roadmap is "something
 * visible", not "a scene graph", and a pass that draws one mesh is what a scene loop is written
 * around.
 *
 * The recorded sequence is fixed, and `UnitTests '[forwardpass]'` asserts it command by command:
 *
 * ```text
 * BeginRenderPass -> SetViewport -> BindPipeline -> BindVertexBuffer -> BindIndexBuffer
 *     -> BindTexture(0, shadow) -> BindSampler(0) -> BindUniformBuffer(0, frame)
 *     -> BindUniformBuffer(1, surface) -> DrawIndexedTriangles -> EndRenderPass
 * ```
 *
 * @section lte_forward_pass_uniforms The two uniform blocks
 *
 * | Slot | Contents | Owner |
 * |---|---|---|
 * | 0 | `FrameUniforms`: `mat4 viewProjection`, `mat4 lightViewProjection`, the light direction, the light colour, ambient, the camera position, the shadow parameters | the pass, from @ref Lotte::Gfx::frameUniformsOf or @ref Lotte::Gfx::ForwardPass::record |
 * | 1 | `Material::SurfaceConstants`: base-colour factor and the unlit flag | the caller, per draw |
 *
 * Both are std140 blocks (2912 bytes with the shadow arrays and 64 bytes surface) and both are created by @ref Lotte::Gfx::ResourceFactory, so their
 * payloads are retained until submission exactly like every other recorded command. A block is
 * rebuilt only when its contents change, the same policy `Gfx::ColorGradingPass` uses - the
 * alternative is one GPU buffer allocation per frame for a 464-byte payload.
 *
 * The frame block holds the camera and the lights because those change per frame; the surface block
 * holds the material because that is what changes per draw. Splitting them is what lets a batching
 * renderer (§5.8) rebind only the second one between draws that share a camera.
 *
 * @section lte_forward_pass_shadow The shadow binding
 *
 * The fragment stage declares one sampled texture at slot 0 and one sampler at slot 0, which is the
 * directional shadow map's depth image (§5.3). Three things make that safe to declare
 * unconditionally:
 *
 * 1. `FrameUniforms::shadowParameters.x` is the enable flag, so a frame without a map never samples
 *    it and the fragment stage returns full visibility.
 * 2. A declared binding still needs a descriptor on Vulkan, so the pass keeps a 1x1 `R32F` texture
 *    holding `1.0` and binds it when the caller passes `0`. That texture is created on first use and
 *    owned by the pass, like `ColorGradingPass`'s identity cube.
 * 3. The light matrix and the biases travel in the frame block, filled by
 *    `DirectionalShadowMap::applyTo(FrameUniforms&)`. The CPU reference for the same lookup is
 *    `DirectionalShadowMap::visibility`, and `[shadow]` pins the two against each other.
 *
 * @section lte_forward_pass_instancing The instanced variant
 *
 * `createInstanced` builds the same pass around `lambert_instanced.vert.hlsl` instead of
 * `lambert.vert.hlsl`: the vertex module reads one `Gfx::InstanceRecord` per `SV_InstanceID` from
 * the read-only storage buffer at slot 1 of set 3 (the slot beside `palette`'s slot 0 and the
 * cluster lists' slots 2/4), applies its model matrix to the *local* vertex position, its cofactor
 * to the normal and tangent and its tint to the vertex colour, and the floating origin is added
 * after the transform - the same order `lambert_skinned.vert.hlsl` applies a palette in. The
 * fragment module is the unchanged `lambert.frag`, so every material feature the world-space pass
 * has (textures, shadows, clusters, the BRDF ladder) is the same code for an instance.
 *
 * The layout declares slot 1 for every pipeline, like the palette at slot 0: a non-instanced pass
 * binds a one-record identity fallback, so the descriptor is valid and the vertex shader never
 * reads it. An instanced pass takes the caller's `InstanceBuffer::handle()` through
 * @ref Lotte::Gfx::ForwardPass::setInstanceBuffer and refuses a draw whose
 * `MeshDrawRange::instanceCount` exceeds the uploaded count, rather than reading past the
 * buffer. The draw itself is
 * `Gfx::recordDrawInstanced` (`GFX/LteMesh.hpp`) - the same op-stream vocabulary, one
 * `instanceCount` field the range already carries.
 *
 * @section lte_forward_pass_skinning The skinned variants
 *
 * A skinned pass binds its palette one of two ways and packs it in one of two forms; the
 * vertex module differs in each case (`Shaders/skin_common.hlsl` owns the gather, the
 * wrappers are `lambert_skinned[_dq][_tex].vert.hlsl` over the unchanged `lambert.frag`):
 *
 * | Palette | Storage buffer (default) | `RGBA32F` texture (no-SSBO fallback) |
 * |---|---|---|
 * | Matrix | `lambert_skinned.vert`: slot 0 of set 3, four `float4` columns a joint | `lambert_skinned_tex.vert`: four texels a joint at sampled-texture slot `SkinPaletteTextureSlot` |
 * | Dual quaternion | `lambert_skinned_dq.vert`: slot 0 of set 3, two `float4`s a joint | `lambert_skinned_dq_tex.vert`: two texels a joint at the same slot |
 *
 * `createSkinned` and `createMorphedSkinned` take the pair, `record` takes the uploaded
 * palette that matches it, and each pair has its own pipeline. The texture form adds one
 * sampled-texture layout row (vertex stage) and changes nothing else; a pass created for
 * one pair refuses a palette of the other form or binding with `std::logic_error`.
 *
 * @section lte_forward_pass_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the surface function the pass draws | `Material::shade`, `SurfaceInputs`, `LightSet`, `SurfaceConstants` (`Material/LteShading.hpp`) | a second Lambert |
 * | the shadow lookup's numbers | `DirectionalShadowMap`, `ShadowPass` (`GFX/LteShadowMap.hpp`) | a second light matrix or PCF tap |
 * | the pass bracket and its descriptor | `RenderTarget::beginPass` / `RenderPassScope` | a second begin/end pair |
 * | the camera and its backend-adapted projection | `Gfx::Camera` | a second view-projection |
 * | the mesh bindings and the indexed draw | `Gfx::recordBind` / `Gfx::recordDraw` (`GFX/LteMesh.hpp`) | a third copy of the stride and byte-offset arithmetic |
 * | the per-instance record and its upload | `InstanceRecord`, `instanceTexels`, `InstanceBuffer` (`GFX/LteInstancing.hpp`) | a second matrix-texel packing or a fatter instance struct |
 * | morph target upload and weights | `MorphTargetSet`, `UploadedMorphTargets`, `MorphUniforms` (`GFX/LteMorphUpload.hpp`) | a second morph data model or weight format |
 * | the instanced draw | `recordDrawInstanced` (`GFX/LteMesh.hpp`), `MeshDrawRange::instanceCount` | a second draw op |
 * | the viewport rectangle | `ClipSpaceConventions::halRect` | a top-left/bottom-left conversion |
 * | pipelines, buffers and their payload lifetime | `Gfx::ResourceFactory`, `Gfx::Pipeline` | a second resource cache |
 * | per-binding material samplers | `Material::SamplerDescription`, `Material::samplerFor`, `ResourceFactory::createSampler` | a second sampler-resolution order or a private sampler cache |
 * | precomputed IBL arrays | `Gfx::IblPrefilterPass` outputs (`GFX/LteIblPrefilter.hpp`), `StorageTextureArray` layout, `ibl_common.hlsl` face mapping | a cubemap upload/readback path or a second face-mapping table |
 *
 * @section lte_forward_pass_limits What this pass deliberately is not
 *
 * No depth state, blend state or rasterizer state is recorded: those are the *material's*
 * (`MaterialDescription::RenderState`) and belong to whatever keys pipelines on them, which is a
 * later step. No MSAA (§3.2), no resize policy (the caller recreates the target), and no frame graph
 * translation (§7.1 lists all three as not yet owned). What it does own is the ordering, because the
 * ordering is the part a backend cannot fix for you.
 *
 * The sampler table is capped at 16 bindings by D3D11/12. Slot 0 is the shadow lookup and slot 6
 * the environment/IBL/portal lookup; the 14 material channels cover the five core textures
 * individually and share a channel for the extension companion textures (`forwardSamplerSlotFor`
 * documents the exact mapping). A caller with >16 distinct sampler states in one material is
 * outside what the portable shader can express; the family channel uses the first bound slot's
 * sampler.
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteCamera.hpp>
#include <Lotte/GFX/LteInstancing.hpp>
#include <Lotte/GFX/LteMesh.hpp>
#include <Lotte/GFX/LteMorphUpload.hpp>
#include <Lotte/GFX/LtePipeline.hpp>
#include <Lotte/GFX/LtePipelineCache.hpp>
#include <Lotte/GFX/LteShaderLibrary.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/GFX/LteSkinPalette.hpp>
#include <Lotte/Material/LteShading.hpp>
#include <Lotte/Material/LteMaterialModel.hpp>
#include <glm/glm.hpp>
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace Lotte {
namespace Gfx {

class GraphicsPipelineCache;
class MaterialPipelineCache;
struct GraphMaterialInstance;

/**
 * @brief The five material texture handles one draw binds.
 *
 * Zero means "use the pass's neutral fallback": white for base colour, metallic-roughness and
 * occlusion, flat for the normal map, black for emission. Keeping the slots explicit is what lets
 * the shader have one code path for textured and untextured materials.
 */
struct MaterialTextureHandles {
	Kld::HandleId baseColour = 0;
	Kld::HandleId metallicRoughness = 0;
	Kld::HandleId normal = 0;
	Kld::HandleId occlusion = 0;
	Kld::HandleId emissive = 0;
	/** @brief Height map bound at slot 33; `0` binds the black fallback (zero height). */
	Kld::HandleId heightMap = 0;
	Kld::HandleId clearcoat = 0;
	Kld::HandleId clearcoatRoughness = 0;
	Kld::HandleId clearcoatNormal = 0;
	Kld::HandleId sheenColour = 0;
	Kld::HandleId sheenRoughness = 0;
	Kld::HandleId transmission = 0;
	Kld::HandleId thickness = 0;
	Kld::HandleId iridescence = 0;
	Kld::HandleId iridescenceThickness = 0;
	Kld::HandleId anisotropy = 0;
	Kld::HandleId specular = 0;
	Kld::HandleId specularColour = 0;
	Kld::HandleId multiscatterColour = 0;
	/** @brief Detail multiplier bound at slot 30; `0` binds the white fallback (identity). */
	Kld::HandleId detail = 0;
	/** @brief Detail normal map (`TextureSlot::DetailNormal`), bound at slot 30 *instead of*
	 *         @ref detail when the material's detail normal layer is active (`detail.w > 0` in the
	 *         surface block); `0` binds the flat-normal fallback. The detail layer has one sampled
	 *         unit because the 32-unit fragment table is full (`docs/graphics/TEXTURE_SLOTS.md`
	 *         §1) - a material's detail layer is a colour multiplier or a normal map. */
	Kld::HandleId detailNormal = 0;
	/** @brief Macro-variation multiplier bound at slot 31; `0` binds the white fallback. */
	Kld::HandleId macro = 0;
	/** @brief Portal/mirror target colour bound at slot 32; `0` binds the white fallback. */
	Kld::HandleId portal = 0;
};

/// @brief Sampler binding slots the forward shader declares: D3D11/12's per-stage ceiling.
inline constexpr std::uint32_t ForwardPassSamplerSlotLimit = 16;

/**
 * @brief The sampler description each forward material sampler binding uses for one draw.
 *
 * Indexed by the forward shader's sampler binding slot (`0..15`). Slot 0 is the shadow lookup
 * and slot 6 the environment/IBL/portal lookup, both owned by the pass; the material channels
 * are 1..5 and 7..15. `materialSamplerDescriptions(material)` fills them from
 * `Material::samplerFor`, so the model's per-binding -> override -> default order is reused
 * rather than re-derived here.
 */
struct MaterialSamplerDescriptions {
	std::array<Material::SamplerDescription, ForwardPassSamplerSlotLimit> slots {};
};

/**
 * @brief The forward shader's sampler binding slot for one material texture slot.
 * @param slot Material texture slot.
 * @return `1..5` or `7..15` for a slot the forward shader binds; `0` for a legacy/unbound slot.
 *
 * There are 16 sampler bindings on every backend (D3D11/12's per-stage limit): 0 shadow, 6
 * environment/IBL/portal, and 14 material channels. The five core textures each own a channel;
 * the extension companion textures share a feature-family channel (clearcoat, sheen,
 * transmission, iridescence, anisotropy/multiscatter, specular), while detail, macro and height
 * have their own. `materialSamplerDescriptions` resolves a family channel from the first bound
 * slot in it, which is the documented limit of fitting the forward shader inside 16 bindings.
 */
[[nodiscard]] MH_LOTTE_API std::uint32_t forwardSamplerSlotFor(
	Material::TextureSlot slot) noexcept;

/// @brief Resolves the 16 sampler binding descriptions from @p material's bindings.
[[nodiscard]] MH_LOTTE_API MaterialSamplerDescriptions materialSamplerDescriptions(
	const Material::MaterialDescription& material) noexcept;

/**
 * @brief The extension factors the forward fragment shader reads, in its `b3` block layout.
 *
 * The factors travel separately from `Material::SurfaceConstants` so the base block stays the
 * pinned 64-byte layout. The texture *channels* are sampled from the named slots directly; these
 * values are the factors and ranges that modulate them.
 */
struct MaterialSurfaceUniforms {
	glm::fvec4 clearcoat { 0.0f, 0.0f, 1.0f, 0.0f };      ///< factor, roughness, normal scale, unused
	glm::fvec4 sheen { 0.0f, 0.0f, 0.0f, 0.0f };          ///< colour rgb, roughness
	glm::fvec4 transmission { 0.0f, 0.0f, 0.0f, 0.0f };   ///< transmission, thickness, attenuationDistance, iridescence
	glm::fvec4 attenuation { 1.0f, 1.0f, 1.0f, 0.0f };    ///< attenuation colour rgb, unused
	glm::fvec4 iridescence { 1.3f, 100.0f, 400.0f, 0.0f };///< ior, thickness min, thickness max, unused
	glm::fvec4 anisotropy { 0.0f, 0.0f, 0.0f, 0.0f };     ///< strength, rotation, unused, unused
	glm::fvec4 specular { 1.0f, 1.0f, 1.0f, 1.0f };       ///< factor, colour rgb
	glm::fvec4 surface { 1.5f, 0.0f, 0.0f, 0.0f };        ///< ior, dispersion, unused, unused
	glm::fvec4 scatter { 1.0f, 1.0f, 1.0f, 0.0f };        ///< multiscatter colour rgb, strength
	glm::uvec4 features { 0u, 0u, 0u, 0u };                ///< MaterialFeature mask
	/** @brief Detail layer: `x` strength, `y` tiling scale, `z` quality (0 off, 1 cheap, 2 full),
	 *         `w` detail normal strength (`DetailSettings::normalStrength`; `> 0` selects the
	 *         detail normal reading of the layer's one sampled unit). */
	glm::fvec4 detail { 0.5f, 8.0f, 2.0f, 0.0f };
	/** @brief Macro layer: `x` strength, `y` tiling scale, `z/w` reserved. */
	glm::fvec4 macro { 0.0f, 1.0f, 0.0f, 0.0f };
	/** @brief Portal/mirror sampling: `x` enabled, `y/z` reciprocal target width/height, `w` reserved. */
	glm::fvec4 portal { 0.0f, 0.0f, 0.0f, 0.0f };
	/** @brief SPOM switches: `x` silhouette clip, `y` curved horizon, `z` self-shadow, `w` steps. */
	glm::fvec4 parallax { 0.0f, 0.0f, 0.0f, 16.0f };
	/** @brief SPOM height-field curvature: `xy` per-axis curvature, `zw` reserved. */
	glm::fvec4 curvature { 0.0f, 0.0f, 0.0f, 0.0f };
	/// Per-slot affine UV rows: row0 = (a, b, offsetX, texCoordSet), row1 = (c, d, offsetY, 0).
	/// Slots are indexed by `TextureSlot`; `HeightMap` (5) carries the identity.
	glm::fvec4 uvRow0[Material::MaterialUniformSlotCount] {};
	glm::fvec4 uvRow1[Material::MaterialUniformSlotCount] {};
};
/**
 * @brief Per-object transform and tint block (`b4`, vertex stage).
 *
 * `model` maps local vertex positions/normals/tangents into world space before the floating-origin
 * offset; `tint` multiplies the vertex colour. The layout is the same model-columns-plus-tint
 * convention as `Gfx::InstanceRecord` (four `float4` columns + one `float4`), so a scene graph
 * node can feed either the static or the instanced vertex module with one convention. The default
 * is identity, which keeps every existing world-space caller and capture unchanged.
 */
struct ObjectUniforms {
	glm::mat4 model { 1.0f };
	glm::fvec4 tint { 1.0f, 1.0f, 1.0f, 1.0f };
};
static_assert(sizeof(ObjectUniforms) == 80,
			  "ObjectUniforms must stay the 80-byte model-columns-plus-tint block");
static_assert(sizeof(MaterialSurfaceUniforms) == 880,
			  "MaterialSurfaceUniforms must stay one 880-byte std140 uniform block");

/**
 * @brief Sampled-texture slots the forward shader declares, one per bound texture.
 *
 * A GL fragment stage has `GL_MAX_TEXTURE_IMAGE_UNITS` sampler units - 32 on every profile this
 * tree targets and the hard ceiling of NVidia's driver - and the SPIR-V -> GLSL translation
 * turns every statically used image into one combined sampler, so the number of declared
 * slots *is* the number of samplers. The pass therefore declares
 * `ForwardPassSampledTextureSlotCount` slots and the layout's `static_assert` plus
 * `UnitTests '[forwardpass]'` keep the table from outgrowing
 * `ForwardPassSampledTextureSlotLimit`. The six point-shadow faces were folded into one atlas
 * (`Gfx::PointShadowAtlasColumns` x `Gfx::PointShadowAtlasRows`) for exactly this reason.
 */
inline constexpr std::uint32_t ForwardPassSampledTextureSlotLimit = 32;
/// @brief Rows of the pass's sampled-texture table: 0..14 and 17..33 of the shader's slots.
inline constexpr std::uint32_t ForwardPassSampledTextureSlotCount = 32;
/// @brief Most probes the forward shader's probe grid binding reads (`counts.x*y*z`); each probe
///        is `Material::ShProbeFloat4s` `float4`s (its L2 spherical-harmonic irradiance).
inline constexpr std::uint32_t ForwardPassProbeLimit = 1024;
/** @brief Levels a cascade read-out descriptor describes (`RadianceCascadeReadoutMaxLevels`). */
inline constexpr std::uint32_t ForwardPassCascadeMaxLevels = 8;
/**
 * @brief Most instances the instanced pipeline's storage binding declares.
 *
 * The instance record is `InstanceTexels` (five) `float4`s (`GFX/LteInstancing.hpp`), the same
 * texel form `Gfx::instanceTexels` packs and `lambert_instanced.vert.hlsl` indexes by
 * `SV_InstanceID`. A GPU-driven path that uploads more binds its own buffer and its own byte
 * size, exactly like the skin palette: this is the declared range, not a hard limit of the draw.
 */
inline constexpr std::uint32_t ForwardPassInstanceLimit = 256;

/**
 * @brief Packs a material's core surface fields into the forward shader's factor block.
 * @param material Material description to pack.
 * @return The uniform values, including the derived feature mask.
 */
[[nodiscard]] MH_LOTTE_API MaterialSurfaceUniforms materialSurfaceUniforms(
	const Material::MaterialDescription& material) noexcept;

/**
 * @brief One punctual light as the fragment shader consumes it.
 *
 * `positionRange.xyz` is world position, `w` intensity; `colourIntensity.rgb` is linear colour,
 * `w` range; `directionKind.xyz` is the spot direction, `w` is 1 for a spot and 0 for a point;
 * `cone.x/y` are the inner and outer cone cosines. Point lights leave the direction/cone unused.
 */
struct GpuPunctualLight {
	glm::fvec4 positionRange { 0.0f, 0.0f, 0.0f, 0.0f };
	glm::fvec4 colourIntensity { 1.0f, 1.0f, 1.0f, 1.0f };
	glm::fvec4 directionKind { 0.0f, -1.0f, 0.0f, 0.0f };
	glm::fvec4 cone { 1.0f, 1.0f, 0.0f, 0.0f };
};

/** @brief Maximum number of punctual lights one frame carries. */
inline constexpr std::size_t MaxPunctualLights = 32;

/// @brief Maximum number of rectangular area lights one frame carries.
inline constexpr std::size_t MaxAreaLights = 8;

/** @brief Maximum number of spot lights with a shadow map in one frame. */
inline constexpr std::uint32_t MaxSpotShadowLights = 4;
/** @brief Maximum number of point lights with a shadow atlas in one frame. */
inline constexpr std::uint32_t MaxPointShadowLights = 4;

/** @brief The punctual-light uniform block, kept separate from the frame block. */
struct PunctualLightBlock {
	std::array<glm::fvec4, MaxPunctualLights> positionRange {};
	std::array<glm::fvec4, MaxPunctualLights> colourIntensity {};
	std::array<glm::fvec4, MaxPunctualLights> directionKind {};
	std::array<glm::fvec4, MaxPunctualLights> cone {};
	std::array<glm::fvec4, MaxAreaLights> areaPositionWidth {};
	std::array<glm::fvec4, MaxAreaLights> areaRightHeight {};
	std::array<glm::fvec4, MaxAreaLights> areaUp {};
	std::array<glm::fvec4, MaxAreaLights> areaColour {};
	glm::uvec4 count { 0u, 0u, 0u, 0u };
	glm::uvec4 areaCount { 0u, 0u, 0u, 0u };
	/**
	 * @brief Cluster selection: `x/y/z` grid dimensions, `w` mode
	 *        (`0` = bounded array, `1` = CPU RGBA8 map, `2` = GPU compute lists).
	 *
	 * `w == 0` disables the cluster lookup and the shader falls back to the bounded array. That is
	 * what a caller with no cluster map (the reference floor, a unit test) gets.
	 */
	glm::uvec4 clusterGrid { 0u, 0u, 0u, 0u };
	/// @brief Target extent (x/y), per-cell capacity (z), y-down flip (w).
	glm::fvec4 clusterViewport { 0.0f, 0.0f, 0.0f, 0.0f };
	/**
	 * @brief Depth-slice distribution: `x` near plane, `y` far plane, `z` logarithmic flag.
	 *
	 * `z > 0.5` makes the fragment shader map its depth the way
	 * `ClusterSliceDistribution::Logarithmic` does (`z * ln(view / near) / ln(far / near)`);
	 * anything else keeps the linear-in-unit-depth slices. Must agree with the grid the cluster
	 * lists were built for - the producer is the same code that filled `clusterGrid`.
	 */
	glm::fvec4 clusterSliceDepth { 0.0f, 0.0f, 0.0f, 0.0f };
};

/**
 * @brief The per-frame uniform block: two matrices, then five `vec4`s.
 *
 * The layout is std140, which is what both the shader's `cbuffer FrameConstants : register(b0)`
 * and a WGSL `struct` of `mat4x4<f32>` values plus `vec4<f32>`s produce: 128 + 5 x 16 bytes. The
 * `w` components are padding - a `vec3` in a uniform block still occupies a `vec4`, so making the
 * padding explicit is what keeps the C++ side and the shader from drifting apart.
 */
struct FrameUniforms {
	/// @brief `projection * view`, as @ref Camera::viewProjection returns it.
	glm::mat4 viewProjection { 1.0f };
	/// @brief The directional light camera's world-to-clip matrix, from @ref DirectionalShadowMap.
	///
	/// Added with step 4 of `RENDERING_ROADMAP.md` §7: the shadow map is sampled in the fragment
	/// stage, so the matrix that projects a receiver into it belongs to the frame block rather than
	/// to a block of its own - every draw in a frame shares one light camera.
	glm::mat4 lightViewProjection { 1.0f };
	/// @brief The second and third cascade's light cameras; the first is @ref lightViewProjection.
	glm::mat4 lightViewProjection1 { 1.0f };
	glm::mat4 lightViewProjection2 { 1.0f };
	/// @brief Direction **towards** the light in world space; `w` unused.
	glm::fvec4 lightDirection { 0.0f, 1.0f, 0.0f, 0.0f };
	/// @brief Linear radiance of the directional light; `w` unused.
	glm::fvec4 lightColour { 1.0f, 1.0f, 1.0f, 0.0f };
	/// @brief Ambient radiance; `w` is the main-light shadow weight applied to the ambient term.
	glm::fvec4 ambient { 0.0f, 0.0f, 0.0f, 0.0f };
	/// @brief World-space camera position; `w` unused.
	///
	/// Added with the GGX step: the specular lobe needs a view vector, and the shader derives it as
	/// `cameraPosition - worldPosition`. Everything before Cook-Torrance ignored it.
	glm::fvec4 cameraPosition { 0.0f, 0.0f, 0.0f, 0.0f };
	/**
	 * @brief The shadow lookup's parameters, the ones `DirectionalShadowMap` computes its
	 *        reference from: `x` 1 when a map is bound, `y` one texel in `[0, 1]` UV units,
	 *        `z` the normal bias, `w` the slope bias.
	 *
	 * `x == 0` is the documented "no map" state, and the fragment shader returns full visibility
	 * without sampling - which is also why the pass can bind a 1x1 fallback texture and still draw
	 * a complete pipeline.
	 */
	glm::fvec4 shadowParameters { 0.0f, 1.0f, 0.0f, 0.0f };
	/// @brief `x`/`y` are the first/second cascade far distances; `z` is count; `w` the blend band fraction.
	glm::fvec4 shadowCascadeSplits { 1.0e9f, 1.0e9f, 1.0f, 0.0f };
	/// @brief Legacy single-spot mirror of slot 0 (`spotShadowViewProjections[0]`).
	glm::mat4 spotViewProjection { 1.0f };
	/// @brief `x` enabled, `y` one texel, `z` normal bias, `w` light index.
	glm::fvec4 spotShadowParameters { 0.0f, 1.0f, 0.0f, 0.0f };
	/// @brief `rgb` fog colour, `a` density (1/world unit); zero disables it.
	glm::fvec4 fogParameters { 0.0f, 0.0f, 0.0f, 0.0f };
	/// @brief `x` environment cube enabled, `y` intensity, `z` diffuse mip, `w` max specular mip.
	glm::fvec4 environmentParameters { 0.0f, 1.0f, 6.0f, 9.0f };
	/// @brief The six face cameras of the first point light's cube shadow.
	std::array<glm::mat4, 6> pointViewProjection {
		glm::mat4(1.0f), glm::mat4(1.0f), glm::mat4(1.0f),
		glm::mat4(1.0f), glm::mat4(1.0f), glm::mat4(1.0f)
	};
	/// @brief `x` enabled, `y` one texel, `z` normal bias, `w` light index.
	glm::fvec4 pointShadowParameters { 0.0f, 1.0f, 0.0f, 0.0f };
	/**
	 * @brief Hashed-alpha coverage: `x` enables it, `y` is the frame seed, `z` picks the
	 *        object-space hash (`1`) over the screen-space one (`0`), `w` is the object-space
	 *        lattice cell size.
	 *
	 * `z = 1` feeds `Material::hashedAlphaObjectSpace`: a two-scale lattice hash of the
	 * fragment's object-space position, stable with no temporal history (no TAA). `z = 0`
	 * keeps the screen-space, per-frame interleaved-gradient noise the TAA resolve converges.
	 */
	glm::fvec4 alphaTestParameters { 0.0f, 0.0f, 0.0f, 0.0f };
	/// @brief Floating-origin translation added back to local-space vertex positions.
	glm::fvec4 worldOrigin { 0.0f, 0.0f, 0.0f, 0.0f };
	/**
	 * @brief The probe grid the fragment shader's ambient term reads (`IrradianceProbeGrid`).
	 *
	 * `xyz` is the grid's world-space minimum; `w` is `1` when a probe grid is bound, and the
	 * shader falls back to the constant `ambient` term (or the sky cube) while it is `0`.
	 */
	glm::fvec4 probeBoundsMin { 0.0f, 0.0f, 0.0f, 0.0f };
	/// @brief Probe grid world-space maximum (`xyz`); `w` reserved.
	glm::fvec4 probeBoundsMax { 0.0f, 0.0f, 0.0f, 0.0f };
	/// @brief Probe counts along x/y/z; `w` reserved. A zero count disables the grid lookup.
	glm::fvec4 probeCounts { 0.0f, 0.0f, 0.0f, 0.0f };
	/**
	 * @brief Shadow atlas metadata: `x/y` cascade atlas columns/rows (`0` = separate cascade
	 * textures); `z` spot atlas columns; `w` point atlas columns.
	 */
	glm::fvec4 shadowAtlas { 0.0f, 0.0f, 0.0f, 0.0f };
	/// @brief `x` PCF grid size (2, 3 or 5), `y` spot atlas rows, `z` point atlas rows, `w` filter mode.
	glm::fvec4 shadowQuality { 2.0f, 0.0f, 0.0f, 0.0f };
	/**
	 * @brief Shader-side soft-shadow parameters: PCSS uses `(lightSize, blockerRadius, samples,
	 * maxPenumbra)`; VSM uses `(minVariance, lightBleedReduction, 0, 0)`.
	 */
	glm::fvec4 shadowFilterParameters { 0.02f, 0.02f, 12.0f, 0.1f };
	/// @brief Per-slot spot shadow constants: enabled, texel, normal bias, light index.
	std::array<glm::fvec4, MaxSpotShadowLights> spotShadowArrayParameters {};
	/// @brief Per-slot spot shadow light camera.
	std::array<glm::mat4, MaxSpotShadowLights> spotShadowViewProjections {};
	/// @brief Per-slot point shadow constants: enabled, texel, normal bias, light index.
	std::array<glm::fvec4, MaxPointShadowLights> pointShadowArrayParameters {};
	/// @brief Per-slot, per-face point shadow light cameras (`[slot][face]`).
	std::array<std::array<glm::mat4, 6>, MaxPointShadowLights> pointShadowViewProjections {};
};

/// @brief The frame block must stay one 2912-byte std140 block.
static_assert(sizeof(FrameUniforms) == 2912,
			  "FrameUniforms must stay one 2912-byte std140 uniform block");

/**
 * @brief Fills the per-frame block from a camera and a light set.
 * @param camera Camera whose `viewProjection()` is uploaded.
 * @param lights The directional light and the ambient term.
 * @return The block; the light direction is passed through unnormalized (the shader normalizes it).
 */
[[nodiscard]] MH_LOTTE_API FrameUniforms frameUniformsOf(const Camera& camera,
														  const Material::LightSet& lights) noexcept;

struct PortalChildPass;

/**
 * @brief Derives the frame block for a portal child pass from the main frame.
 * @param parent Main-view frame block (lights, shadows, environment and probe fields reused).
 * @param pass Child pass from @ref recordPortalChildViews; its oblique projection and virtual
 *        eye replace the main view's camera fields.
 * @return A frame block ready for `ForwardPass::record` into the child target.
 */
[[nodiscard]] MH_LOTTE_API FrameUniforms portalChildFrame(const FrameUniforms& parent,
		const PortalChildPass& pass) noexcept;

/**
 * @brief True when a draw uses only the Core-PBR feature subset implemented by
 *        `lambert_core.frag` / `lambert_core_opaque.frag`.
 * @param frame Frame constants (probes, cascades, shadow filter mode, hashed-alpha).
 * @param surface Core surface constants.
 * @param materialSurface Extended material constants.
 * @param textures Bound texture handles for the draw.
 * @param ssdEnabled True when Screen Space Displacement is active.
 * @return True iff the lean Core-PBR shader produces identical output for this draw.
 */
[[nodiscard]] MH_LOTTE_API bool isCorePbrEligible(
	const FrameUniforms& frame, const Material::SurfaceConstants& surface,
	const MaterialSurfaceUniforms& materialSurface, const MaterialTextureHandles& textures,
	bool ssdEnabled) noexcept;

/**
 * @brief Records the forward pass: one pipeline, one mesh range, one draw.
 *
 * Move-only (the buffer and pipeline proxies own Kaldi handles and record their own destroy
 * commands). Create it once - it owns the pipeline and the two uniform buffers - then call
 * @ref record every frame.
 *
 * The object must outlive submission of the commands `record` produced: `CreatePipeline` keeps
 * pointers into the shader descriptors and the layout block it was given, and the vertex
 * descriptor points at the `Pipeline`'s attribute array. That is the same contract every recorder
 * in this tree follows (`GFX/LteResourceFactory.hpp`).
 */
class MH_LOTTE_API ForwardPass {
public:
	/** @brief Creates an empty, invalid pass. */
	ForwardPass();
	~ForwardPass();

	ForwardPass(const ForwardPass&) = delete;
	ForwardPass& operator=(const ForwardPass&) = delete;
	ForwardPass(ForwardPass&&) noexcept;
	ForwardPass& operator=(ForwardPass&&) noexcept;

	/**
	 * @brief Records the pipeline - its two shader modules and its vertex layout.
	 * @param factory Factory that records every create/destroy command.
	 * @param pipeline The shader binaries and the vertex input the pass draws with; copied, so the
	 *        caller may drop its own copy afterwards.
	 * @param skinned Declare the joint-palette storage buffer at slot 0 of set 3. The caller must
	 *        then use the palette overload of @ref record; a non-skinned pass cannot bind one.
	 * @param cache Optional pipeline cache; when given the pass borrows its handle instead of
	 *        creating a private pipeline.
	 * @return The pass.
	 * @throws std::invalid_argument When @p pipeline has no shader binary.
	 *
	 * The pipeline is built for that pipeline's own vertex layout - `Pipeline::vertexInput()` - so
	 * the descriptor the backend sees and the one `Gfx::recordBind` takes the stride from cannot
	 * disagree. The two uniform blocks are declared for the stages that read them: the frame block
	 * for vertex and fragment, the surface block for the fragment stage only. A skinned pipeline
	 * adds one read-only vertex-stage storage buffer for the `mat4` palette. The shadow texture and
	 * its sampler are declared for the fragment stage on **every** pipeline, because the same
	 * fragment module reads them (see the file comment's shadow section).
	 */
	static ForwardPass create(ResourceFactory& factory, const Pipeline& pipeline,
							  bool skinned = false,
							  GraphicsPipelineCache* cache = nullptr);

	/**
	 * @brief Creates a forward pass by resolving custom stages through @p library.
	 *
	 * Falls back to @p fallbackVertex / @p fallbackFragment for stages omitted by @p spec.
	 */
	static ForwardPass createFromShaders(ResourceFactory& factory,
										 const ShaderLibrary& library,
										 const Material::CustomShaderSpec& spec,
										 std::vector<Kld::AttributeDescriptor> attributes,
										 std::size_t stride,
										 bool skinned = false,
										 GraphicsPipelineCache* cache = nullptr,
										 std::string_view fallbackVertex = "lambert.vert",
										 std::string_view fallbackFragment = "lambert.frag");

	/**
	 * @brief Creates the instanced pipeline: the per-instance SSBO at slot 1 of set 3.
	 * @param factory Factory that records every create/destroy command.
	 * @param pipeline The shader binaries and vertex input; the vertex module is
	 *        `lambert_instanced.vert.hlsl`, which reads the `Gfx::InstanceRecord` texel form by
	 *        `SV_InstanceID`, and the fragment module is the same `lambert.frag` a world-space
	 *        pass draws with.
	 * @param cache Optional pipeline cache; when given the pass borrows its handle.
	 * @return The pass.
	 * @throws std::invalid_argument When @p pipeline has no shader binary.
	 *
	 * One vertex buffer is drawn once per instance, so the caller supplies an `InstanceBuffer`
	 * through @ref setInstanceBuffer and the draw count rides `MeshDrawRange::instanceCount`.
	 * The instance transform is applied to the *local* vertex position and the floating origin is
	 * added afterwards, the same order `lambert_skinned.vert.hlsl` applies its palette in.
	 */
	static ForwardPass createInstanced(ResourceFactory& factory, const Pipeline& pipeline,
									   GraphicsPipelineCache* cache = nullptr);
	/**
	 * @brief Creates the instanced morph pass (`lambert_instanced_morph.vert` + `lambert.frag`).
	 * @param factory Resource factory that owns the buffers and pipeline.
	 * @param pipeline `lambert_instanced_morph.vert` + the unchanged `lambert.frag`.
	 * @param cache Optional pipeline cache.
	 *
	 * The layout is the instanced one (uniform slot 4 `ObjectUniforms`, storage slot 1 of set 3
	 * for the `InstanceBuffer`) plus the morph pair (uniform slot 5 `MorphUniforms`, storage slot
	 * 6 of set 3 for the morph texels): @ref setInstanceBuffer and @ref setMorphTargets are
	 * both required per draw, and `SV_VertexID` addresses the morph vertices exactly as in the
	 * non-instanced morph pass.
	 */
	static ForwardPass createInstancedMorphed(ResourceFactory& factory, const Pipeline& pipeline,
										GraphicsPipelineCache* cache = nullptr);
	/**
	 * @brief Creates a pass with the morph-target bindings (`lambert_morph[_skinned].vert`).
	 * @param factory Resource factory that owns the buffers and pipeline.
	 * @param pipeline `lambert_morph.vert` or `lambert_morph_skinned.vert` + `lambert.frag`.
	 * @param skinned True for the hard-skinned morph vertex module.
	 * @param cache Optional pipeline cache.
	 *
	 * The layout adds uniform slot 5 (`MorphUniforms`) and storage slot 6 (`morphTexels`) to the
	 * base layout; a pass without `setMorphTargets` binds the pass-owned zero-target fallback,
	 * which is identical to the non-morph vertex path.
	 */
	static ForwardPass createMorphed(ResourceFactory& factory, const Pipeline& pipeline,
			bool skinned = false, GraphicsPipelineCache* cache = nullptr);

	/**
	 * @brief Creates a skinned pass for an explicit palette form and binding.
	 * @param factory Resource factory that owns the buffers and pipeline.
	 * @param pipeline `lambert_skinned[_dq][_tex].vert` + `lambert.frag`; the vertex module
	 *        must read the palette the (@p form, @p binding) pair selects.
	 * @param form Matrix or dual-quaternion payload.
	 * @param binding Storage buffer (slot 0 of set 3 - the default form) or the `RGBA32F`
	 *        texture at @ref SkinPaletteTextureSlot (vertex stage).
	 * @param cache Optional pipeline cache.
	 * @return The pass.
	 *
	 * `create(..., skinned = true)` is this call with (matrix, storage buffer), which is what
	 * a default rig wants; the other three pairs exist for the no-SSBO fallback and the
	 * dual-quaternion opt-in.
	 */
	static ForwardPass createSkinned(ResourceFactory& factory, const Pipeline& pipeline,
			SkinPaletteForm form, SkinPaletteBinding binding,
			GraphicsPipelineCache* cache = nullptr);

	/**
	 * @brief Creates a morphing skinned pass for an explicit palette form and binding.
	 * @param factory Resource factory that owns the buffers and pipeline.
	 * @param pipeline `lambert_morph_skinned[_dq][_tex].vert` + `lambert.frag`.
	 * @param form Matrix or dual-quaternion payload.
	 * @param binding Storage buffer or `RGBA32F` texture; see @ref createSkinned.
	 * @param cache Optional pipeline cache.
	 */
	static ForwardPass createMorphedSkinned(ResourceFactory& factory, const Pipeline& pipeline,
			SkinPaletteForm form, SkinPaletteBinding binding,
			GraphicsPipelineCache* cache = nullptr);

	/**
	 * @brief Creates an instanced hard-skinned pass (`lambert_instanced_skinned.vert` + `lambert.frag`).
	 * @param factory Resource factory.
	 * @param pipeline `lambert_instanced_skinned.vert` + `lambert.frag`.
	 * @param form Matrix or dual-quaternion payload.
	 * @param binding Storage buffer or `RGBA32F` texture.
	 * @param cache Optional pipeline cache.
	 * @return The pass.
	 */
	static ForwardPass createInstancedSkinned(ResourceFactory& factory, const Pipeline& pipeline,
			SkinPaletteForm form = SkinPaletteForm::Matrix,
			SkinPaletteBinding binding = SkinPaletteBinding::StorageBuffer,
			GraphicsPipelineCache* cache = nullptr);

	/**
	 * @brief Creates an instanced morphing hard-skinned pass (`lambert_instanced_morph_skinned.vert` + `lambert.frag`).
	 * @param factory Resource factory.
	 * @param pipeline `lambert_instanced_morph_skinned.vert` + `lambert.frag`.
	 * @param form Matrix or dual-quaternion payload.
	 * @param binding Storage buffer or `RGBA32F` texture.
	 * @param cache Optional pipeline cache.
	 * @return The pass.
	 */
	static ForwardPass createInstancedMorphedSkinned(ResourceFactory& factory,
			const Pipeline& pipeline, SkinPaletteForm form = SkinPaletteForm::Matrix,
			SkinPaletteBinding binding = SkinPaletteBinding::StorageBuffer,
			GraphicsPipelineCache* cache = nullptr);

	/** @brief True when the Kaldi pipeline exists. */
	[[nodiscard]] bool isValid() const noexcept
	{
		return (cachedPipeline_ != 0 ? cachedPipeline_ : pipelineHandle_.id()) != 0;
	}

	/**
	 * @brief Selects the cluster light map bound at sampled-texture slot 6.
	 * @param texture RGBA8 texture whose texels pack four light indices plus a count; `0` binds the
	 *        pass's black fallback and disables the lookup through `clusterGrid.w == 0`.
	 *
	 * The map is sampled with `Load`, because a cluster index is an integer payload and filtering
	 * it would average neighbouring lists. The pixel format is RGBA8 and the shader decodes the
	 * bytes, which avoids a second integer texture format on the GL path.
	 */
	void setClusterTexture(Kld::HandleId texture) noexcept { clusterTexture_ = texture; }

	/**
	 * @brief Selects the GPU cluster list buffers produced by `ClusterPass`.
	 * @param countsBuffer  `uint` count per cluster, or `0` for the pass's zero fallback.
	 * @param indicesBuffer packed indices, count-major, or `0` for the fallback.
	 *
	 * Both are storage buffers at set 3 (slots 2 and 4); the fragment shader reads them when
	 * `clusterGrid.w == 2`. The legacy RGBA8 map at slot 6 remains available for a CPU producer.
	 */
	void setClusterBuffers(Kld::HandleId countsBuffer, Kld::HandleId indicesBuffer) noexcept
	{
		clusterCounts_ = countsBuffer;
		clusterIndices_ = indicesBuffer;
	}

	/**
	 * @brief Selects the per-instance storage buffer bound at slot 1 of set 3.
	 * @param buffer `InstanceBuffer::handle()` of the `instanceTexels` upload, or `0` to clear.
	 * @param count Instances in @p buffer; the bound byte size is `count * InstanceTexels` `vec4`s.
	 *
	 * The instanced pipeline reads the record by `SV_InstanceID`, so the count is the upper bound
	 * of the `MeshDrawRange::instanceCount` a draw may request: `record` refuses a range that
	 * draws more instances than were uploaded rather than reading past the buffer. A non-instanced
	 * pass ignores the setting - its vertex shader never declares the binding.
	 */
	void setInstanceBuffer(Kld::HandleId buffer, std::uint32_t count) noexcept
	{
		instanceBuffer_ = buffer;
		instanceCount_ = buffer != 0 ? count : 0;
	}
	/** @brief True when the pass was created through @ref createInstanced. */
	[[nodiscard]] bool instanced() const noexcept { return instanced_; }
	/** @brief True when the pass was created through @ref createMorphed. */
	[[nodiscard]] bool morphing() const noexcept { return morphing_; }
	/** @brief True when the pass was created for a skinned draw (any palette pair). */
	[[nodiscard]] bool skinning() const noexcept { return skinning_; }
	/** @brief The palette payload form this pass declares. */
	[[nodiscard]] SkinPaletteForm paletteForm() const noexcept { return paletteForm_; }
	/** @brief The palette binding this pass declares. */
	[[nodiscard]] SkinPaletteBinding paletteBinding() const noexcept { return paletteBinding_; }
	/**
	 * @brief Selects the morph buffer bound by subsequent draws.
	 * @param targets Uploaded morph targets, or null to bind the zero-target fallback.
	 * @param vertexBase First vertex of the target range in the mesh's vertex buffer.
	 *
	 * Only a pass created through @ref createMorphed has the slot-5/slot-6 bindings.
	 */
	void setMorphTargets(const UploadedMorphTargets* targets, std::uint32_t vertexBase = 0u);
	/** @brief Clears the morph target selection (zero-target fallback). */
	void clearMorphTargets() noexcept { setMorphTargets(nullptr); }
	[[nodiscard]] Kld::HandleId morphBuffer() const noexcept { return morphBuffer_; }
	[[nodiscard]] const MorphUniforms& morphUniforms() const noexcept { return lastMorph_; }
	/** @brief The per-instance storage buffer set through @ref setInstanceBuffer, or `0`. */
	[[nodiscard]] Kld::HandleId instanceBuffer() const noexcept { return instanceBuffer_; }
	/** @brief Number of instances in @ref instanceBuffer(). */
	[[nodiscard]] std::uint32_t instanceCount() const noexcept { return instanceCount_; }

	/** @brief Selects the spot shadow depth image bound at sampled-texture slot 9. */
	void setSpotShadowTexture(Kld::HandleId texture) noexcept { spotShadowTexture_ = texture; }

	/**
	 * @brief Selects the environment cubemap bound at sampled-texture slot 10.
	 *
	 * `0` binds the pass's black 1x1 cube; the shader also checks `FrameUniforms::environmentParameters.x`
	 * so a frame without a sky falls back to the constant ambient term.
	 */
	void setEnvironmentTexture(Kld::HandleId texture) noexcept { environmentTexture_ = texture; }

	/**
	 * @brief Selects the precomputed IBL set at sampled-texture slots 12, 13 and 14.
	 *
	 * `irradianceCube` and `prefilteredCube` are six-layer `Texture2DArray` handles in the
	 * canonical face order `+X,-X,+Y,-Y,+Z,-Z` (the layout `IblPrefilterPass` writes and
	 * `Material::CubemapEnvironment` documents); the irradiance array is slot 12, the GGX-prefiltered
	 * radiance array with one roughness mip per level is slot 13, and `brdfLut` is the 2D
	 * split-sum table sampled at slot 14 as `(roughness, N dot V)`. The shader uses the set
	 * when `FrameUniforms::environmentParameters.x > 1.5`; a zero handle binds the pass's
	 * black 1x1x6 array / black 1x1 LUT and the sky-cube approximation stays active at `x == 1`.
	 */
	void setEnvironmentIbl(Kld::HandleId irradianceCube, Kld::HandleId prefilteredCube,
			Kld::HandleId brdfLut) noexcept
	{
		irradianceCube_ = irradianceCube;
		prefilteredCube_ = prefilteredCube;
		brdfLut_ = brdfLut;
	}

	/**
	 * @brief Selects the spherical-harmonic probe storage bound at storage-buffer slot 5.
	 *
	 * Pass `ProbeUpdatePass::probeBuffer()` and `ProbeUpdatePass::probeBufferBytes()`; `0` binds
	 * the pass's zeroed fallback of @ref ForwardPassProbeLimit probes. A probe is its L2
	 * spherical-harmonic irradiance (`Material::ShProbeFloat4s` `float4`s, one per coefficient -
	 * `Material/LteSphericalHarmonics.hpp`), which `lambert.frag` samples trilinearly and
	 * evaluates along the shading (bent) normal. The shader reads the buffer only when
	 * `FrameUniforms::probeBoundsMin.w > 0.5` and `probeCounts.x > 0.5`, so the binding is
	 * always valid and the constant ambient path stays the default.
	 */
	void setProbeBuffer(Kld::HandleId buffer, std::uint32_t bytes) noexcept
	{
		probeBuffer_ = buffer;
		probeBytes_ = bytes;
	}

	/**
	 * @brief Selects the radiance cascade the fragment shader's ambient term reads.
	 *
	 * @param ladder The ladder descriptor (`RadianceCascadeReadoutEntry` entries, 48 bytes each):
	 *        entry 0 is the header whose `layout.x` is the level count, entries `1..count` the
	 *        levels. Build it with `Gfx::radianceCascadeReadout(ladder)` and upload it to a
	 *        storage buffer.
	 * @param ladderBytes Its byte size.
	 * @param intervals The chain's interval buffer (`RadianceCascadePass::cascadeBuffer()`).
	 * @param intervalBytes Its byte size (`cascadeTexels() * sizeof(float4)`).
	 *
	 * `0` for either handle binds the pass's zeroed fallbacks, whose zeroed header reads as "no
	 * cascade" - the probe grid and the constant ambient path stay active. When a cascade is
	 * bound the shader answers the diffuse ambient term from it, ahead of the probe grid: the
	 * HLSL twin of `CascadeIrradianceField` (`radiance_cascade.hlsl`). The cascade buffers are
	 * fragment-stage read-only storage buffers at slots 6 and 7 of set 3.
	 */
	void setCascadeBuffer(Kld::HandleId ladder, std::uint32_t ladderBytes,
			Kld::HandleId intervals, std::uint32_t intervalBytes) noexcept
	{
		cascadeLadder_ = ladder;
		cascadeLadderBytes_ = ladderBytes;
		cascadeIntervals_ = intervals;
		cascadeIntervalBytes_ = intervalBytes;
	}

	/**
	 * @brief Selects the depth image of the first point light's cube shadow atlas.
	 *
	 * The six faces (+X, -X, +Y, -Y, +Z, -Z) live as tiles of one 2D depth target at sampled
	 * texture slot 11, `Gfx::PointShadowAtlasColumns` by `Gfx::PointShadowAtlasRows` tiles
	 * row-major from the target's top-left (`Gfx::pointShadowAtlasTile`). One binding instead
	 * of six is what keeps the fragment stage inside the 32-sampler limit. `0` binds the
	 * pass's fully-lit fallback.
	 */
	void setPointShadowAtlas(Kld::HandleId atlas) noexcept { pointShadowAtlas_ = atlas; }

	/**
	 * @brief Uploads the punctual-light block used by subsequent draws.
	 * @param lights Packed point/spot light array and count.
	 *
	 * The block is separate from the frame block because the vertex stage does not read it; that
	 * keeps the vertex and fragment `FrameConstants` layouts identical.
	 */
	void setLights(const PunctualLightBlock& lights);
	/**
	 * @brief Selects the extension factor block used by subsequent draws.
	 * @param materialSurface Factors and feature mask for the next material.
	 *
	 * The block is uploaded only when its values change, the same policy as the frame and surface
	 * blocks, and a default block leaves every surface feature inert.
	 */
	void setMaterialSurface(const MaterialSurfaceUniforms& materialSurface);
	/**
	 * @brief Selects the per-object transform/tint block used by subsequent draws.
	 * @param object Model matrix (local-to-world) and vertex tint.
	 *
	 * Defaults to identity; a caller that draws world-space geometry can leave it untouched.
	 * The block is uploaded before the next render pass opens, like the material block.
	 */
	/** @brief Selects the per-object transform/tint block used by subsequent draws. */
	void setObjectUniforms(const ObjectUniforms& object);
	/**
	 * @brief Enables or disables Screen-Space Displacement metadata generation in the forward shader.
	 * @param enabled When true, non-transmissive fragments emit SSD height/weight into `surfaceData.zw`.
	 */
	void setScreenSpaceDisplacementEnabled(bool enabled) noexcept { ssdEnabled_ = enabled; }
	/** @brief Returns whether Screen-Space Displacement metadata generation is enabled. */
	[[nodiscard]] bool screenSpaceDisplacementEnabled() const noexcept { return ssdEnabled_; }
	/** @brief The current per-object block (identity unless set). */
	[[nodiscard]] const ObjectUniforms& objectUniforms() const noexcept { return lastObject_; }
	/**
	 * @brief Bakes @p state into the pipeline the next draws bind.
	 * @param cache Material-to-pipeline cache the handle is acquired from (must outlive the pass).
	 * @param state Material fixed-function state (`Material::RenderState`).
	 * @param frontFace Winding the backend calls front-facing (`ClipSpaceConventions::frontFace`).
	 * @return The handle @ref pipeline reports; the same value for equal shader, layout and state.
	 *
	 * The pass's alternative to `RenderStateCache`: instead of recording three `OpSet*State`
	 * operations before the draw, it binds a pipeline the material-to-pipeline cache created with
	 * the state baked in (`OpCreatePipeline::state`), so one `OpBindPipeline` carries the whole
	 * material state and a backend that specialises a pipeline per state gets the specialised one.
	 * The two paths are alternatives for a draw - a stream that calls this must not also record
	 * the dynamic state for the same draw, because a recorded `OpSet*State` still overrides the
	 * baked value. @ref clearRenderState returns the pass to its own pipeline.
	 * @throws std::logic_error When the pass is invalid.
	 */
	[[nodiscard]] Kld::HandleId setRenderState(MaterialPipelineCache& cache,
						   const Material::RenderState& state,
						   Kld::FrontFace frontFace);
	/** @brief Drops a state-baked pipeline; the pass binds the pipeline it was built with again. */
	void clearRenderState() noexcept;
	/**
	 * @brief Temporarily binds a custom @ref Pipeline (with @p state baked via @p cache).
	 * @param customPipeline Custom graphics pipeline sharing this pass's binding layout, or null
	 *        to fall back to the pass's own pipeline.
	 * @param cache Material-to-pipeline cache owning the resulting handle.
	 * @param state Material render state to bake in.
	 * @param frontFace Front-face winding paired with @p state.
	 * @return The active pipeline handle.
	 */
	[[nodiscard]] Kld::HandleId setCustomPipeline(const Pipeline* customPipeline,
												  MaterialPipelineCache& cache,
												  const Material::RenderState& state,
												  Kld::FrontFace frontFace);
	/** @brief The graphics pipeline handle the pass binds. */
	[[nodiscard]] Kld::HandleId pipeline() const noexcept
	{
		return cachedPipeline_ != 0 ? cachedPipeline_ : pipelineHandle_.id();
	}
	/** @brief The per-frame uniform buffer bound at slot 0. */
	[[nodiscard]] Kld::HandleId frameUniformBuffer() const noexcept { return frameBuffer_.id(); }
	/** @brief The per-draw surface uniform buffer bound at slot 1. */
	[[nodiscard]] Kld::HandleId surfaceUniformBuffer() const noexcept
	{
		return surfaceBuffer_.id();
	}

	/**
	 * @brief Records one pass and one draw into a target.
	 * @param target Target whose pass brackets the draw; its extents become the viewport.
	 * @param frame Camera and lights for this frame.
	 * @param surface The drawn surface's constants.
	 * @param mesh Uploaded mesh to bind; a view with no geometry records nothing at all.
	 * @param range Submesh range to draw.
	 * @param shadowDepthMap The shadow target's **depth image**, or `0` for an unshadowed frame.
	 * @param options Clear choices of the pass.
	 * @throws std::logic_error When the pass is invalid.
	 *
	 * The target's colour image is what the caller composites afterwards; this pass does not
	 * resolve, copy or present anything.
	 *
	 * @p shadowDepthMap is a *handle*, not a `DirectionalShadowMap`: the map's CPU half owns the
	 * light camera and the biases (and fills @p frame through `applyTo`), while the depth image
	 * belongs to whichever `RenderTarget` `ShadowPass` rendered into. Both must describe the same
	 * frame, which is why they are passed together rather than each defaulting separately.
	 */
	void record(const RenderTarget& target, const FrameUniforms& frame,
				const Material::SurfaceConstants& surface, const MeshView& mesh,
				const MeshDrawRange& range, Kld::HandleId shadowDepthMap,
				const RenderPassOptions& options = {});

	/**
	 * @brief Records one pass and one *textured* draw into a target.
	 * @param target Target whose pass brackets the draw.
	 * @param frame Camera and lights for this frame.
	 * @param surface The drawn surface's constants.
	 * @param mesh Uploaded mesh to bind; its layout should carry `TexCoord0`.
	 * @param range Submesh range to draw.
	 * @param shadowDepthMap The shadow target's depth image, or `0`.
	 * @param baseColourTexture The material's base-colour texture, or `0` for the white fallback.
	 * @param options Clear choices of the pass.
	 *
	 * The albedo product is `baseColourFactor * baseColourTexture * vertexColour`, which is what the
	 * fragment module documents; the fallback makes the texture optional, so this is an overload
	 * rather than a required argument everywhere.
	 */
	void record(const RenderTarget& target, const FrameUniforms& frame,
				const Material::SurfaceConstants& surface, const MeshView& mesh,
				const MeshDrawRange& range, Kld::HandleId shadowDepthMap,
				Kld::HandleId baseColourTexture, const RenderPassOptions& options = {});

	/**
	 * @brief Records one pass and one draw with the full glTF material texture set.
	 * @param target Target whose pass brackets the draw.
	 * @param frame Camera and lights for this frame.
	 * @param surface The drawn surface's constants.
	 * @param mesh Uploaded mesh to bind.
	 * @param range Submesh range to draw.
	 * @param shadowDepthMap The shadow target's depth image, or `0`.
	 * @param textures Base colour, metallic-roughness, normal, occlusion and emissive handles.
	 * @param options Clear choices of the pass.
	 *
	 * Missing handles bind neutral fallbacks, so one shader path serves textured and untextured
	 * materials without a material-specific shader permutation.
	 */
	void record(const RenderTarget& target, const FrameUniforms& frame,
				const Material::SurfaceConstants& surface, const MeshView& mesh,
				const MeshDrawRange& range, Kld::HandleId shadowDepthMap,
				const MaterialTextureHandles& textures, const RenderPassOptions& options = {});

	/**
	 * @brief Records one draw with three cascade depth images.
	 * @param target Target whose pass brackets the draw.
	 * @param frame Camera and lights for this frame.
	 * @param surface The drawn surface's constants.
	 * @param mesh Uploaded mesh to bind.
	 * @param range Submesh range to draw.
	 * @param shadowDepthMaps Cascade 0/1/2 depth images; a zero entry binds the fully-lit fallback.
	 * @param textures Base colour, metallic-roughness, normal, occlusion and emissive handles.
	 * @param options Clear choices of the pass.
	 *
	 * The shader selects a cascade by view distance and reads `lightViewProjection`,
	 * `lightViewProjection1` or `lightViewProjection2` from the frame block. A caller with one map
	 * passes it as entry 0 and zeros the other two.
	 */
	void record(const RenderTarget& target, const FrameUniforms& frame,
				const Material::SurfaceConstants& surface, const MeshView& mesh,
				const MeshDrawRange& range, const std::array<Kld::HandleId, 3>& shadowDepthMaps,
				const MaterialTextureHandles& textures, const RenderPassOptions& options = {});

	/**
	 * @brief Records one draw with the material's resolved per-binding sampler descriptions.
	 * @param target Target whose pass brackets the draw.
	 * @param frame Camera and lights for this frame.
	 * @param surface The drawn surface's constants.
	 * @param mesh Uploaded mesh to bind.
	 * @param range Submesh range to draw.
	 * @param shadowDepthMaps Cascade 0/1/2 depth images; a zero entry binds the fully-lit fallback.
	 * @param textures Material texture handles.
	 * @param samplers Resolved sampler descriptions for the 16 sampler binding slots; see
	 *        @ref materialSamplerDescriptions and @ref forwardSamplerSlotFor.
	 * @param options Clear choices of the pass.
	 *
	 * The pass creates and caches one @ref Kld::Sampler per distinct
	 * `Material::SamplerDescription` before opening the pass, reusing
	 * @ref ResourceFactory::createSampler.
	 */
	void record(const RenderTarget& target, const FrameUniforms& frame,
				const Material::SurfaceConstants& surface, const MeshView& mesh,
				const MeshDrawRange& range, const std::array<Kld::HandleId, 3>& shadowDepthMaps,
				const MaterialTextureHandles& textures,
				const MaterialSamplerDescriptions& samplers,
				const RenderPassOptions& options = {});

	/**
	 * @brief Records one pass and one draw into a target, without a shadow map.
	 * @param target Target whose pass brackets the draw.
	 * @param frame Camera and lights for this frame.
	 * @param surface The drawn surface's constants.
	 * @param mesh Uploaded mesh to bind; a view with no geometry records nothing at all.
	 * @param range Submesh range to draw.
	 * @param options Clear choices of the pass.
	 * @throws std::logic_error When the pass is invalid.
	 */
	void record(const RenderTarget& target, const FrameUniforms& frame,
				const Material::SurfaceConstants& surface, const MeshView& mesh,
				const MeshDrawRange& range, const RenderPassOptions& options = {})
	{
		record(target, frame, surface, mesh, range, 0, options);
	}

	/**
	 * @brief Records one pass and one hard-skinned draw.
	 * @param target Target whose pass brackets the draw.
	 * @param frame Camera and lights for this frame.
	 * @param surface The drawn surface's constants.
	 * @param mesh Skinned mesh to bind; its layout must include `Joints0` and `Weights0`.
	 * @param range Submesh range to draw.
	 * @param palette Palette uploaded into the storage buffer; this call records its per-frame
	 *        `recordUpdate()` before opening the pass, then binds the buffer at slot 0 of set 3.
	 * @param options Clear choices of the pass.
	 * @throws std::logic_error When the pass is invalid or was not created with `skinned = true`.
	 *
	 * The palette update is deliberately part of this call: the CPU matrices and the vertex shader
	 * must describe the same frame, and a caller that uploaded a stale palette would otherwise get
	 * a draw that looks like a pose one frame behind. `UploadedSkinPalette::recordCreate()` remains
	 * the one-time setup call; only ownership of the per-frame update moves here.
	 */
	void record(const RenderTarget& target, const FrameUniforms& frame,
				const Material::SurfaceConstants& surface, const MeshView& mesh,
				const MeshDrawRange& range, UploadedSkinPalette& palette,
				const RenderPassOptions& options = {});

	/**
	 * @brief Records one pass and one hard-skinned draw whose palette is an `RGBA32F` texture.
	 * @param target Target whose pass brackets the draw.
	 * @param frame Camera and lights for this frame.
	 * @param surface The drawn surface's constants.
	 * @param mesh Skinned mesh to bind; its layout must include `Joints0` and `Weights0`.
	 * @param range Submesh range to draw.
	 * @param palette Palette uploaded as a texture; this call records its per-frame image
	 *        update before opening the pass, then binds the texture at
	 *        @ref SkinPaletteTextureSlot.
	 * @param options Clear choices of the pass.
	 * @throws std::logic_error When the pass is invalid, was not created with
	 *         @ref SkinPaletteBinding::Texture, or its form differs from the palette's.
	 *
	 * The texture form is the fallback for a device without storage buffers; otherwise the
	 * contract is the storage overload's - the palette is uploaded by the draw.
	 */
	void record(const RenderTarget& target, const FrameUniforms& frame,
				const Material::SurfaceConstants& surface, const MeshView& mesh,
				const MeshDrawRange& range, UploadedSkinPaletteTexture& palette,
				const RenderPassOptions& options = {});

	/**
	 * @brief Records one textured, shadowed hard-skinned draw (storage-buffer palette).
	 * @param target Target whose pass brackets the draw.
	 * @param frame Camera and lights for this frame.
	 * @param surface Surface material constants.
	 * @param mesh Skinned mesh (canonical 8-channel PBR layout).
	 * @param range Submesh range (or instanced range when created with `createInstancedSkinned`).
	 * @param palette Uploaded joint palette.
	 * @param shadowDepthMaps Cascade 0/1/2 depth images.
	 * @param textures Material texture handles.
	 * @param samplers Resolved per-binding samplers.
	 * @param options Clear choices.
	 */
	void record(const RenderTarget& target, const FrameUniforms& frame,
				const Material::SurfaceConstants& surface, const MeshView& mesh,
				const MeshDrawRange& range, UploadedSkinPalette& palette,
				const std::array<Kld::HandleId, 3>& shadowDepthMaps,
				const MaterialTextureHandles& textures,
				const MaterialSamplerDescriptions& samplers = {},
				const RenderPassOptions& options = {});

	/**
	 * @brief Records one textured, shadowed hard-skinned draw (texture palette).
	 * @param target Target whose pass brackets the draw.
	 * @param frame Camera and lights for this frame.
	 * @param surface Surface material constants.
	 * @param mesh Skinned mesh (canonical 8-channel PBR layout).
	 * @param range Submesh range.
	 * @param palette Uploaded palette texture.
	 * @param shadowDepthMaps Cascade 0/1/2 depth images.
	 * @param textures Material texture handles.
	 * @param samplers Resolved per-binding samplers.
	 * @param options Clear choices.
	 */
	void record(const RenderTarget& target, const FrameUniforms& frame,
				const Material::SurfaceConstants& surface, const MeshView& mesh,
				const MeshDrawRange& range, UploadedSkinPaletteTexture& palette,
				const std::array<Kld::HandleId, 3>& shadowDepthMaps,
				const MaterialTextureHandles& textures,
				const MaterialSamplerDescriptions& samplers = {},
				const RenderPassOptions& options = {});

	/**
	 * @brief Records one pass and one draw, building the frame block from a camera and lights.
	 * @param target Target whose pass brackets the draw.
	 * @param camera Camera for this frame.
	 * @param lights Directional light and ambient term.
	 * @param surface The drawn surface's constants.
	 * @param mesh Uploaded mesh to bind.
	 * @param range Submesh range to draw.
	 * @param options Clear choices of the pass.
	 */
	void record(const RenderTarget& target, const Camera& camera,
				const Material::LightSet& lights, const Material::SurfaceConstants& surface,
				const MeshView& mesh, const MeshDrawRange& range,
				const RenderPassOptions& options = {})
	{
		record(target, frameUniformsOf(camera, lights), surface, mesh, range, options);
	}

	/** @brief One draw item submitted inside a batched @ref ForwardPass::recordBatch pass. */
	struct BatchDraw {
		/** @brief Uploaded mesh view to bind and draw. */
		MeshView mesh {};
		/** @brief Index/instance range within @ref mesh. */
		MeshDrawRange range {};
		/** @brief Base 64-byte surface constants (`b1`). */
		Material::SurfaceConstants surface {};
		/** @brief Extension material surface factors (`b3`). */
		MaterialSurfaceUniforms materialSurface {};
		/** @brief True when @ref materialSurface carries authored values; false uses defaults. */
		bool hasMaterialSurface = false;
		/** @brief Per-slot material texture handles (`0` uses neutral fallbacks). */
		MaterialTextureHandles textures {};
		/** @brief Per-channel material sampler descriptions. */
		MaterialSamplerDescriptions samplers {};
		/** @brief Material fixed-function render state used to acquire a pipeline variant. */
		Material::RenderState state {};
		/** @brief Front-face winding paired with @ref state. */
		Kld::FrontFace frontFace = Kld::FrontFace::CounterClockwise;
		/** @brief Optional cache supplying state-baked pipelines; null uses the pass pipeline. */
		MaterialPipelineCache* pipelineCache = nullptr;
		/** @brief Optional per-draw custom graphics pipeline overriding the pass pipeline. */
		const Pipeline* customPipeline = nullptr;
		/** @brief Per-instance storage buffer handle (instanced passes only). */
		Kld::HandleId instanceBuffer = 0u;
		/** @brief Number of instances in @ref instanceBuffer (instanced passes only). */
		std::uint32_t instanceCount = 0u;
		/** @brief Optional uploaded morph target set (morphed passes only). */
		UploadedMorphTargets* morph = nullptr;
		/** @brief Optional CPU morph weight set used to update @ref morph before the pass opens. */
		const MorphTargetSet* morphSet = nullptr;
		/** @brief First vertex of the morph range in @ref mesh. */
		std::uint32_t morphVertexBase = 0u;
	};

	/**
	 * @brief Records a batch of draws inside a single `BeginRenderPass` / `EndRenderPass` bracket.
	 *
	 * Frame-constant textures, samplers, uniform blocks, and storage buffers are bound once,
	 * material uniform blocks are packed into persistent slab buffers updated via
	 * `UpdateBufferObject`, and per-draw bindings are emitted differentially.
	 * @param target Destination render target.
	 * @param frame Frame constants uploaded once for the batch (`b0`).
	 * @param draws Ordered draws to record into @p target.
	 * @param shadowDepthMaps Up to three directional cascade shadow depth maps.
	 * @param options Clear choices applied once when the pass opens.
	 */
	void recordBatch(const RenderTarget& target, const FrameUniforms& frame,
					 std::span<const BatchDraw> draws,
					 const std::array<Kld::HandleId, 3>& shadowDepthMaps,
					 const RenderPassOptions& options = {});

	/** @brief One node-graph material draw submitted inside @ref recordGraphBatch. */
	struct GraphBatchDraw {
		MeshView mesh {};
		MeshDrawRange range {};
		Material::RenderState state {};
		Kld::FrontFace frontFace = Kld::FrontFace::CounterClockwise;
		MaterialPipelineCache* pipelineCache = nullptr;
		const GraphMaterialInstance* graphMaterial = nullptr;
		Kld::HandleId instanceBuffer = 0u;
		std::uint32_t instanceCount = 0u;
	};

	/**
	 * @brief Records a batch of 5-MRT `ForwardOutput` node-graph material draws inside one pass.
	 *
	 * Binds strictly the textures, samplers, SSBOs and `GraphMaterialUniforms` surviving dead-node
	 * pruning in each draw's reflected `GeneratedLayout`.
	 */
	void recordGraphBatch(const RenderTarget& target, const FrameUniforms& frame,
						  std::span<const GraphBatchDraw> draws,
						  const std::array<Kld::HandleId, 3>& shadowDepthMaps,
						  const RenderPassOptions& options = {});

	/** @brief Returns the cached backend sampler handle matching @p description. */
	[[nodiscard]] Kld::HandleId resolveSampler(const Material::SamplerDescription& description)
	{
		return samplerHandle(description);
	}

	/**
	 * @brief Pre-resolved batch ready to record inside an already-open `RenderPassScope`.
	 *
	 * Move-only. Owns the uploaded uniform buffers for one batch so multiple batches (with
	 * different cameras, lights, object uniforms, or stencil states) can all be prepared before a
	 * single render pass opens.
	 * @note Destroy a `PreparedBatch` outside any active render pass (ideally after frame
	 *       submission), because its buffer handles emit destroy commands when destroyed.
	 */
	class MH_LOTTE_API PreparedBatch {
	public:
		/// @brief Constructs an empty prepared batch.
		PreparedBatch();
		/// @brief Releases the prepared batch's owned GPU buffers.
		~PreparedBatch();
		PreparedBatch(const PreparedBatch&) = delete;
		PreparedBatch& operator=(const PreparedBatch&) = delete;
		/// @brief Moves a prepared batch.
		PreparedBatch(PreparedBatch&&) noexcept;
		/// @brief Move-assigns a prepared batch.
		PreparedBatch& operator=(PreparedBatch&&) noexcept;

		/// @brief True when the batch contains no drawable items.
		[[nodiscard]] bool empty() const noexcept;
		/// @brief Number of drawable items in the batch.
		[[nodiscard]] std::size_t drawCount() const noexcept;

	private:
		friend class ForwardPass;
		struct Data;
		std::unique_ptr<Data> data_;
	};

	/**
	 * @brief Resolves pipelines, samplers, fallbacks, and uploads uniform slabs outside a pass.
	 * @param target Destination render target used for portal reciprocal extents.
	 * @param frame Frame constants snapshotted into the returned batch (`b0`).
	 * @param draws Ordered draws to prepare; the caller need not keep this span alive afterwards.
	 * @param shadowDepthMaps Up to three directional cascade shadow depth maps.
	 * @return A move-only @ref PreparedBatch for @ref recordPreparedBatch.
	 * @throws std::logic_error When the pass is invalid, or a draw uses `customPipeline` without `pipelineCache`.
	 *
	 * Call this before opening a `RenderPassScope` so no resource creation or buffer upload
	 * commands occur inside the active pass (required on Vulkan and Direct3D 12).
	 */
	[[nodiscard]] PreparedBatch prepareBatch(const RenderTarget& target, const FrameUniforms& frame,
											 std::span<const BatchDraw> draws,
											 const std::array<Kld::HandleId, 3>& shadowDepthMaps);

	/**
	 * @brief Records a @ref PreparedBatch into the caller's already-open `RenderPassScope`.
	 * @param target Active render target whose extents define the viewport when @p setViewport is true.
	 * @param batch Batch returned by @ref prepareBatch.
	 * @param setViewport When true, emits `SetViewport` covering @p target; when false, preserves
	 *        the caller's active viewport and scissor.
	 * @throws std::logic_error When the pass is invalid.
	 *
	 * Emits no `BeginRenderPass`/`EndRenderPass` and no resource creation or buffer upload
	 * commands, making it safe to compose multiple batches with custom stencil masks, depth
	 * clears, or split viewports inside one render pass.
	 */
	void recordPreparedBatch(const RenderTarget& target, const PreparedBatch& batch,
							 bool setViewport = true);

private:
	/// @brief The heap block `CreatePipeline` keeps pointers into until submission.
	struct Layout;
	/// @brief Shared creation path; the palette pair, @p instanced and @p morphing select
	///        the layouts.
	static ForwardPass build(ResourceFactory& factory, const Pipeline& pipeline, bool skinned,
							 SkinPaletteForm paletteForm, SkinPaletteBinding paletteBinding,
							 bool instanced, bool morphing, GraphicsPipelineCache* cache);
	/// @brief Rebuilds the frame buffer when @p frame differs from the last upload.
	void uploadFrame(const FrameUniforms& frame);
	/// @brief Rebuilds the surface buffer when @p surface differs from the last upload.
	void uploadSurface(const Material::SurfaceConstants& surface);
	/// @brief Rebuilds the punctual-light buffer when @p lights differs from the last upload.
	void uploadLights(const PunctualLightBlock& lights);
	/// @brief Rebuilds the material-surface factor buffer when it changed.
	void uploadMaterialSurface(const MaterialSurfaceUniforms& materialSurface);
	/// @brief Rebuilds the per-object transform/tint buffer when it changed.
	void uploadObject(const ObjectUniforms& object);
	/// @brief Rebuilds the morph descriptor buffer when it changed.
	void uploadMorphUniforms(const MorphUniforms& morph);
	/// @brief Binds @p shadowDepthMap, or the pass's fully-lit fallback when it is `0`.
	Kld::HandleId shadowTexture(Kld::HandleId shadowDepthMap);
	/// @brief @p baseColourTexture, or a 1x1 white texel when the material has none.
	Kld::HandleId baseTexture(Kld::HandleId baseColourTexture);
	/// @brief A neutral fallback for the metallic-roughness and occlusion slots.
	Kld::HandleId whiteTexture(Kld::HandleId texture);
	/// @brief A flat `(0, 0, 1)` fallback for the normal slot.
	Kld::HandleId flatNormalTexture(Kld::HandleId texture);
	/// @brief A black fallback for the emissive slot.
	Kld::HandleId blackTexture(Kld::HandleId texture);
	/// @brief Returns the cached or newly created sampler for @p description.
	Kld::HandleId samplerHandle(const Material::SamplerDescription& description);
	/// @brief Shared recording path; at most one palette argument is non-null.
	void recordDraw(const RenderTarget& target, const FrameUniforms& frame,
					const Material::SurfaceConstants& surface, const MeshView& mesh,
					const MeshDrawRange& range, UploadedSkinPalette* palette,
					UploadedSkinPaletteTexture* paletteTexture,
					const std::array<Kld::HandleId, 3>& shadowDepthMaps,
					const MaterialTextureHandles& textures,
					const MaterialSamplerDescriptions& samplers,
					const RenderPassOptions& options);

	ResourceFactory* factory_ = nullptr;
	/// @brief Owns the SPIR-V words and the vertex attributes the created pipeline points at.
	Pipeline pipeline_;
	Lotte::Pipeline pipelineHandle_;
	Kld::HandleId cachedPipeline_ = 0;
	/// @brief The handle the build gave the pass (`cachedPipeline_` when shared, else 0) so
	///        @ref clearRenderState can drop a state-baked pipeline again.
	Kld::HandleId borrowedPipeline_ = 0;
	/// @brief The binding layout the pipeline was created with; @ref setRenderState reuses it.
	std::shared_ptr<Layout> layout_;
	Buffer frameBuffer_;
	Buffer surfaceBuffer_;
	/// @brief Payload of @ref frameBuffer_; `createBuffer` retains it until submission.
	std::shared_ptr<FrameUniforms> frameData_;
	/// @brief Payload of @ref surfaceBuffer_.
	std::shared_ptr<Material::SurfaceConstants> surfaceData_;
	/// @brief The separate `b2` light block.
	Buffer lightsBuffer_;
	/// @brief Payload of @ref lightsBuffer_.
	std::shared_ptr<PunctualLightBlock> lightsData_;
	bool hasLights_ = false;
	PunctualLightBlock lastLights_ {};
	std::uint64_t lightsVersion_ = 0u;
	/// @brief Enables SSD height/curvature metadata writes in `lambert.frag` (flag bit 512).
	bool ssdEnabled_ = false;
	/// @brief The separate material-surface factor block at binding 3.
	Buffer materialSurfaceBuffer_;
	std::shared_ptr<MaterialSurfaceUniforms> materialSurfaceData_;
	bool hasMaterialSurface_ = false;
	MaterialSurfaceUniforms lastMaterialSurface_ {};
	/// @brief The per-object model/tint block at uniform binding 4.
	Buffer objectBuffer_;
	std::shared_ptr<ObjectUniforms> objectData_;
	bool hasObject_ = false;
	ObjectUniforms lastObject_ {};
	/// @brief Morph bindings (slot 5 uniform / slot 6 storage), created only for createMorphed.
	bool morphing_ = false;
	Buffer morphUniformBuffer_;
	std::shared_ptr<MorphUniforms> morphUniformData_;
	MorphUniforms lastMorph_ {};
	bool hasMorph_ = false;
	Kld::HandleId morphBuffer_ = 0;
	std::uint32_t morphBytes_ = 0;
	Buffer morphFallback_;
	/// @brief Neutral fallbacks for the iridescence-thickness and anisotropy slots.
	std::optional<Texture> halfGrayFallback_;
	std::optional<Texture> anisotropyFallback_;
	bool hasFrame_ = false;
	bool hasSurface_ = false;
	FrameUniforms lastFrame_ {};
	Material::SurfaceConstants lastSurface_ {};
	/// @brief True when the pipeline was created for a skinned draw.
	bool skinning_ = false;
	/// @brief The palette payload form the vertex module reads.
	SkinPaletteForm paletteForm_ = SkinPaletteForm::Matrix;
	/// @brief The palette binding the pipeline layout declares.
	SkinPaletteBinding paletteBinding_ = SkinPaletteBinding::StorageBuffer;
	/// @brief True when the pipeline was created with the instance storage layout.
	bool instanced_ = false;
	/// @brief Per-instance storage buffer set by the caller, or `0`.
	Kld::HandleId instanceBuffer_ = 0;
	/// @brief Number of instances in @ref instanceBuffer_.
	std::uint32_t instanceCount_ = 0;
	/// @brief One identity `InstanceRecord` bound when an instanced pass has no buffer set.
	Buffer instanceFallback_;
	std::shared_ptr<std::vector<glm::fvec4>> instanceFallbackData_;
	/// @brief The sampler every shadow lookup uses.
	Sampler shadowSampler_;
	/// @brief 1x1 `R32F` texture holding `1.0`, bound when the caller passes no map.
	std::optional<Texture> shadowFallback_;
	/// @brief What @ref shadowFallback_'s texel points at; the upload reads it at submission.
	std::shared_ptr<float> shadowFallbackData_;
	/// @brief The default material sampler (repeat, trilinear), reused for every channel whose
	///        description is `Material::defaultSampler`.
	Sampler baseSampler_;
	/// @brief Created material samplers keyed by their `SamplerDescription`, kept alive by the pass.
	std::vector<std::pair<Material::SamplerDescription, Sampler>> materialSamplers_;
	/// @brief 1x1 white texture bound when the material names no base-colour texture.
	std::optional<Texture> baseFallback_;
	/// @brief What @ref baseFallback_'s texel points at.
	std::shared_ptr<glm::fvec4> baseFallbackData_;
	/// @brief 1x1 white texture for metallic-roughness and occlusion fallbacks.
	std::optional<Texture> whiteFallback_;
	/// @brief 1x1 flat normal `(0, 0, 1)` for normal-map fallback.
	std::optional<Texture> flatNormalFallback_;
	/// @brief 1x1 black texture for emissive fallback.
	std::optional<Texture> blackFallback_;
	/// @brief Cluster light map supplied by the scene, or 0 for the black fallback.
	Kld::HandleId clusterTexture_ = 0;
	/// @brief GPU cluster list buffers; 0 selects the pass-owned zero fallbacks.
	Kld::HandleId clusterCounts_ = 0;
	Kld::HandleId clusterIndices_ = 0;
	/// @brief Spot shadow depth image, or 0 for the fully-lit fallback.
	Kld::HandleId spotShadowTexture_ = 0;
	/// @brief Environment cubemap for sky IBL, or 0 for the black fallback cube.
	Kld::HandleId environmentTexture_ = 0;
	/// @brief Precomputed IBL set (irradiance array, prefiltered array, BRDF LUT); 0 = fallbacks.
	Kld::HandleId irradianceCube_ = 0;
	Kld::HandleId prefilteredCube_ = 0;
	Kld::HandleId brdfLut_ = 0;
	/// @brief Point-shadow face atlas depth image, or 0 for the fully-lit fallback.
	Kld::HandleId pointShadowAtlas_ = 0;
	/// @brief Probe grid storage buffer and its byte size; 0 selects the zeroed fallback.
	Kld::HandleId probeBuffer_ = 0;
	std::uint32_t probeBytes_ = 0;
	/// @brief Cascade ladder descriptor and interval buffers; 0 selects the zeroed fallbacks.
	Kld::HandleId cascadeLadder_ = 0;
	std::uint32_t cascadeLadderBytes_ = 0;
	Kld::HandleId cascadeIntervals_ = 0;
	std::uint32_t cascadeIntervalBytes_ = 0;
	/// @brief The default 64 x 64 LTC table bound at storage slot 3 of set 3.
	Buffer ltcTableBuffer_;
	std::shared_ptr<std::vector<glm::fvec4>> ltcTableData_;
	Sampler environmentSampler_;
	Texture environmentFallback_;
	Texture environmentArrayFallback_;
	/// @brief Storage-buffer descriptors for the cluster lists and an empty palette.
	Buffer clusterCountsFallback_;
	Buffer clusterIndicesFallback_;
	Buffer paletteFallback_;
	/// @brief Zeroed probe grid bound when the caller sets no probe buffer.
	Buffer probeFallback_;
	std::shared_ptr<std::vector<glm::fvec4>> probeFallbackData_;
	/// @brief Zeroed cascade ladder header (reads as "no cascade") bound when none is set.
	Buffer cascadeLadderFallback_;
	std::shared_ptr<std::vector<glm::fvec4>> cascadeLadderFallbackData_;
	/// @brief One zeroed interval bound when no cascade interval buffer is set.
	Buffer cascadeIntervalFallback_;
	std::shared_ptr<std::vector<glm::fvec4>> cascadeIntervalFallbackData_;
	/// @brief Persistent reusable buffers for @ref recordBatch (`UpdateBufferObject` slabs).
	Buffer batchFrameBuffer_;
	bool hasBatchFrame_ = false;
	FrameUniforms lastBatchFrame_ {};
	Buffer batchLightsBuffer_;
	bool hasBatchLights_ = false;
	std::uint64_t lastBatchLightsVersion_ = 0u;
	static constexpr std::size_t kBatchRingSize = 6u;
	std::array<Buffer, kBatchRingSize> batchSurfaceBuffers_ {};
	std::array<std::uint32_t, kBatchRingSize> batchSurfaceCapacities_ {};
	std::array<std::shared_ptr<std::vector<std::byte>>, kBatchRingSize> batchSurfaceStaging_ {};
	std::array<Buffer, kBatchRingSize> batchMaterialSurfaceBuffers_ {};
	std::array<std::uint32_t, kBatchRingSize> batchMaterialSurfaceCapacities_ {};
	std::array<std::shared_ptr<std::vector<std::byte>>, kBatchRingSize> batchMaterialSurfaceStaging_ {};
	std::array<Buffer, kBatchRingSize> batchMorphUniformBuffers_ {};
	std::array<std::uint32_t, kBatchRingSize> batchMorphUniformCapacities_ {};
	std::array<std::shared_ptr<std::vector<std::byte>>, kBatchRingSize> batchMorphStaging_ {};
	Buffer graphLightsBuffer_;
	std::uint64_t lastGraphLightsVersion_ = 0u;
	std::array<Buffer, kBatchRingSize> batchGraphMatBuffers_ {};
	std::array<std::uint32_t, kBatchRingSize> batchGraphMatCapacities_ {};
	std::array<std::shared_ptr<std::vector<std::byte>>, kBatchRingSize> batchGraphMatStaging_ {};
	std::size_t batchRingSlot_ = 0u;
	struct BatchScratch;
	std::unique_ptr<BatchScratch> batchScratch_;
	PipelineKey batchPipelineKey_ {};
	bool hasBatchPipelineKey_ = false;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTEFORWARDPASS_HPP
