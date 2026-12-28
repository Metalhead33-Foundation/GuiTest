#ifndef LTEWATERPASS_HPP
#define LTEWATERPASS_HPP
/**
 * @file LteWaterPass.hpp
 * @brief The water surface draw: `water.vert`/`water.frag` over the FFT ocean's cascade arrays.
 *
 * One `record` call opens a load-preserving pass on the caller's target, binds the frame block and
 * `WaterConstants`, the two `Texture2DArray`s `OceanFftPass` writes (displacement at slot 14,
 * slopes at slot 15), the environment cube (slot 10) and the shadow maps at the forward pass's
 * slots (0, 7, 8, 9, 11 - `shadow_visibility.hlsl` reads them), and records one indexed draw of
 * the water grid. Vertex displacement and distance fade are the vertex stage's; the meso normal,
 * Fresnel/GGX, environment, subsurface scatter and foam are the fragment stage's, transcribing
 * `Material/LteWater.hpp`.
 *
 * `recordSurface` is the matching surface prepass: the same vertex stage and mesh drawn with
 * `water_surface.frag` into a small colour + depth target, writing the encoded meso world normal
 * and the surface depth. `ScreenSpaceReflectionPass` marches from those two images when the
 * caller passes them (the water itself cannot be in the opaque depth/colour the reflection pass
 * reads), so the water's trace hits the scene geometry instead of stopping at the far plane.
 *
 * The cascade arrays carry a mip chain (`OceanFftPass` generates it): the vertex stage samples
 * `cascade + displacement.w` levels down (the level whose texels match the vertex lattice) and
 * the fragment stage filters per pixel through `Sample`, so the fine cascades neither alias into
 * vertex moire nor turn the foam pixelated.
 *
 * @section lte_water_pass_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the frame block | `Gfx::FrameUniforms` (`LteForwardPass.hpp`), `frame_constants.hlsl` (`shadow_visibility.hlsl`) | a second frame block |
 * | the shadow lookup | `shadow_visibility.hlsl` (shared with `lambert.frag.hlsl`) | a second shadow path |
 * | the water formulas | `Material/LteWater.hpp` (CPU), `water_common.hlsl` (GPU) | a second surface arithmetic |
 * | the Fresnel/GGX pieces | `pbr_shading.hlsl` | a second BRDF |
 * | the cascade tiling | `oceanCascadePatchSize` (`GFX/LteOcean.hpp`) | a second patch rule |
 * | the draw and the state | `recordBind`/`recordDraw`, `RenderStateCache`, `RenderTarget::beginPass`, `ClipSpaceConventions` | a second draw recorder |
 * | the grid | `MeshData`, `VertexLayoutBuilder` | a second mesh type |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteEmbeddedShader.hpp>
#include <Lotte/GFX/LteForwardPass.hpp>
#include <Lotte/GFX/LteMesh.hpp>
#include <Lotte/GFX/LteMeshData.hpp>
#include <Lotte/GFX/LtePipeline.hpp>
#include <Lotte/GFX/LtePipelineCache.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/GFX/LteVertexFormat.hpp>
#include <Lotte/Material/LteWater.hpp>
#include <glm/glm.hpp>
#include <array>
#include <cstdint>
#include <memory>
#include <optional>

namespace Lotte {
namespace Gfx {

/** @brief The water pass's uniform block, member for member with `water_common.hlsl` (160 bytes). */
struct WaterConstants {
	glm::fvec4 cascadeTiles { 0.01f, 0.02f, 0.04f, 0.08f }; ///< `1 / patch_c` per cascade.
	/// x scale, y fade distance, z fade attenuation, w vertex LOD bias (`WaterDrawOptions::vertexLodBias`).
	glm::fvec4 displacement { 1.0f, 500.0f, 1.0f, 0.0f };
	glm::fvec4 normal { 1.0f, 1.0f, 1.0f, 1.0f };          ///< x strength, y depth att., z foam depth att., w foam strength
	glm::fvec4 scatter { 0.5f, 0.5f, 0.5f, 0.0f };         ///< x strength, y wave-peak, z shadow, w bubble density
	glm::fvec4 surface { 1.0f, 0.05f, 0.25f, 0.0f };       ///< x environment strength, y roughness, z foam roughness, w reflection strength
	glm::fvec4 scatterColour { 0.05f, 0.25f, 0.30f, 0.0f }; ///< rgb scatter colour
	glm::fvec4 bubbleColour { 0.10f, 0.20f, 0.22f, 0.0f };  ///< rgb bubble colour
	glm::fvec4 foamColour { 0.85f, 0.90f, 0.92f, 16.0f };    ///< rgb foam colour, w max tessellation factor
	glm::uvec4 counts { 4u, 0u, 0u, 0u };                  ///< x cascades, y foam texture bound, z/w reserved
	glm::fvec4 texelSize { 0.0f, 0.0f, 0.75f, 0.06f };     ///< x/y inverse target extents, z tessMinEdgeLength, w tessDistanceScale
};
static_assert(sizeof(WaterConstants) == 160, "the water block must match water_common.hlsl");

/** @brief Per-call choices for @ref WaterPass::record. */
struct WaterDrawOptions {
	std::uint32_t cascades = 4u;     ///< Cascade layers to sum, `1..4`.
	float patchSize = 100.0f;        ///< World size of cascade 0's patch (cascade `c` covers `patchSize / 2^c`).
	/**
	 * @brief Vertex-stage LOD bias added to the cascade index: `log2(vertexSpacing / texelWorld_0)`.
	 *
	 * The vertex stage displaces the mesh from a fixed vertex lattice, so it reads cascade `c` at
	 * mip `c + bias` where the filtered texel matches the lattice. `0` matches a mesh whose
	 * vertex spacing equals cascade 0's texel; leave it `0` when the cascade arrays have no mips.
	 */
	float vertexLodBias = 0.0f;
	Material::WaterSettings settings {}; ///< Appearance parameters.
	Kld::HandleId environmentCube = 0;   ///< `TextureCube`; `0` uses the ambient colour instead.
	Kld::HandleId foamTexture = 0;       ///< `R32F` foam array (`OceanFftPass::foamTexture`); `0` sums the displacement alpha.
	Kld::HandleId reflectionTexture = 0; ///< Screen-space reflection target; `0` binds a 1x1 black fallback.
	float reflectionStrength = 0.0f;     ///< Multiplier of `reflectionTexture` added to the environment.
	Kld::HandleId shadowMap = 0;         ///< Cascade 0 shadow map; `0` binds a 1x1 fallback.
	Kld::HandleId shadowMap1 = 0;        ///< Cascade 1 shadow map.
	Kld::HandleId shadowMap2 = 0;        ///< Cascade 2 shadow map.
	Kld::HandleId spotShadowMap = 0;     ///< Spot shadow map.
	Kld::HandleId pointShadowAtlas = 0;  ///< Point shadow face atlas.
	bool dynamicTessellation = false;    ///< Enables GPU distance-based triangle tessellation when supported.
	bool doubleSided = false;            ///< Disables face culling (useful for two-sided classic map water).
	float tessMinEdgeLength = 0.75f;     ///< Target world-space edge length near the camera.
	float tessDistanceScale = 0.06f;     ///< Target edge-length growth per world unit from the camera.
	float tessMaxFactor = 16.0f;         ///< Maximum edge tessellation factor (`1..64`).
	RenderPassOptions pass { false, false }; ///< Load/clear policy; the defaults load colour and depth.
};

/**
 * @brief Builds the flat water grid: `divisions x divisions` quads centred on the origin.
 * @param divisions Cells per side; clamped to at least one.
 * @param extent Side length in world units; clamped to at least one.
 * @return A `Position`-only `MeshData` whose triangles face `+y`.
 */
[[nodiscard]] MH_LOTTE_API MeshData waterGridMesh(std::uint32_t divisions = 64u,
		float extent = 200.0f);

/**
 * @brief The water surface draw recorder.
 *
 * Owns the pipeline, the frame and water constant buffers, three samplers (nearest/clamp for the
 * shadows, linear/repeat for the cascade arrays, linear-mipmap/clamp for the environment) and
 * the 1x1 fallbacks (a black cube and a "fully lit" depth texel).
 */
class MH_LOTTE_API WaterPass {
public:
	WaterPass();
	~WaterPass();
	WaterPass(const WaterPass&) = delete;
	WaterPass& operator=(const WaterPass&) = delete;
	WaterPass(WaterPass&&) noexcept;
	WaterPass& operator=(WaterPass&&) noexcept;

	/** @brief Creates the pipeline and the pass's resources. */
	[[nodiscard]] static WaterPass create(ResourceFactory& factory);

	/** @brief True when the pipeline and the buffers exist. */
	[[nodiscard]] bool isValid() const noexcept;

	/** @brief True when the GPU dynamic tessellation pipelines are available. */
	[[nodiscard]] bool supportsTessellation() const noexcept
	{
		return tessPipeline_.id() != 0 && tessSurfacePipeline_.id() != 0;
	}

	/**
	 * @brief Records one water draw.
	 * @param target Target the opaque scene was drawn into; the pass loads it (`options.pass`).
	 * @param frame The frame block, as `frameUniformsOf(camera, lights)` builds it.
	 * @param displacementTexture `RGBA32F` `Texture2DArray` of `OceanFftPass` (one layer per cascade).
	 * @param slopeTexture `RG32F` `Texture2DArray` of `OceanFftPass`.
	 * @param mesh Water grid, as @ref waterGridMesh builds it.
	 * @param range Index range to draw; `instanceCount` is forced to one.
	 * @param options Cascades, patch size, appearance parameters, maps and pass options.
	 * @throws std::logic_error When the pass, the target, the arrays or the mesh are invalid.
	 */
	void record(const RenderTarget& target, const FrameUniforms& frame,
			Kld::HandleId displacementTexture, Kld::HandleId slopeTexture, const MeshView& mesh,
			const MeshDrawRange& range, const WaterDrawOptions& options = {});

	/**
	 * @brief Records the surface prepass: the same displaced grid drawn with `water_surface.frag`.
	 *
	 * Writes the encoded meso world normal (`normal * 0.5 + 0.5`) into @p target's colour
	 * attachment and the surface depth into its depth attachment, with the same vertex stage
	 * and constants as @ref record so the two passes agree pixel for pixel. The caller opens the
	 * pass with `options.pass` (clear colour and depth for a fresh surface target).
	 *
	 * Both calls upload the pass's shared frame/constant buffers, and a recorded upload is read
	 * at submit time: when one frame records the surface prepass and the shading pass together,
	 * both must pass the same block values (the surface pass only differs in `options.pass`, which
	 * is not part of the block).
	 * @param target Colour + depth target that receives the encoded normal and the depth.
	 * @param frame,displacementTexture,slopeTexture,mesh,range,options As @ref record.
	 * @throws std::logic_error When the pass, the target, the arrays or the mesh are invalid.
	 */
	void recordSurface(const RenderTarget& target, const FrameUniforms& frame,
			Kld::HandleId displacementTexture, Kld::HandleId slopeTexture, const MeshView& mesh,
			const MeshDrawRange& range, const WaterDrawOptions& options = {});

private:
	void recordWater(const RenderTarget& target, const FrameUniforms& frame,
			Kld::HandleId displacementTexture, Kld::HandleId slopeTexture, const MeshView& mesh,
			const MeshDrawRange& range, const WaterDrawOptions& options, bool surface);

	ResourceFactory* factory_ = nullptr;
	Lotte::Pipeline pipeline_;
	Lotte::Pipeline surfacePipeline_;
	Lotte::Pipeline tessPipeline_;
	Lotte::Pipeline tessSurfacePipeline_;
	Buffer frameBuffer_;
	Buffer constantsBuffer_;
	Sampler waterSampler_;
	Sampler environmentSampler_;
	Sampler shadowSampler_;
	std::optional<Texture> environmentFallback_;
	std::optional<Texture> shadowFallback_;
	std::optional<Texture> foamFallback_;
	std::optional<Texture> reflectionFallback_;
	std::array<float, 1> zeroFoam_ { 0.0f };
	std::array<std::uint8_t, 4> blackPixels_ { 0u, 0u, 0u, 255u };
	std::array<std::uint8_t, 4> blackPixel_ { 0u, 0u, 0u, 255u };
	std::array<float, 1> whiteDepth_ { 1.0f };
	std::shared_ptr<FrameUniforms> frameData_;
	std::shared_ptr<WaterConstants> constantsData_;
	RenderStateCache stateCache_;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTEWATERPASS_HPP
