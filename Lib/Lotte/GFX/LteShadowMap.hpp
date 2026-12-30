#ifndef LTESHADOWMAP_HPP
#define LTESHADOWMAP_HPP
/**
 * @file LteShadowMap.hpp
 * @brief One directional shadow map: its CPU projection/PCF reference and the depth-only pass.
 *
 * The map is a light-space orthographic camera plus a depth image. `DirectionalShadowMap` is the
 * CPU half - world-to-shadow projection, the bilinear-weighted PCF tap and the bias - and `ShadowPass` records the
 * depth-only draw that fills the same image. Keeping the two halves named apart is deliberate: a
 * renderer can test the projection and tap without a device, the way `[shading]` tests `shade()`.
 *
 * @section lte_shadow_map_bias Bias, stated once
 *
 * A shadow lookup compares a receiver depth against a caster depth. The receiver is offset along
 * its normal (`normalBias`) and the comparison gets a slope-scaled depth bias (`slopeBias`); both
 * are in light-space depth units after the orthographic projection. The map uses the `[0, 1]`
 * depth convention because that is what the depth attachment stores on every backend Kaldi
 * exposes; a reverse-Z target would flip the comparison and is a separate policy.
 *
 * @section lte_shadow_map_scope What is not in this file
 *
 * Cascades and spot/point maps live below this header's directional reference; shadow volumes are
 * later work. The bilinear-weighted 2x2 filter here is the tier-1 PCF contract; `ShadowQualityTier`
 * selects 2x2/3x3/5x5 grids and `ShadowFilterMode` also selects the PCSS/VSM shader branches. The
 * forward fragment shader's transcription of it lives in
 * `Lotte/Shaders/lambert.frag.hlsl` and reads the block
 * `Lotte::Gfx::DirectionalShadowMap::applyTo` fills,
 * so the two halves are pinned against each other by `UnitTests '[shadow]'` rather than by a
 * comment. `ShadowPass` accepts a `skinned` flag and a palette overload for a hard-skinned
 * caster; the shader module is `shadow_skinned.vert.hlsl`, which mirrors the forward skinned
 * vertex path's palette binding at slot 0 of set 3.
 *
 * @section lte_shadow_map_instanced Instanced casters
 *
 * `ShadowPass::createInstanced` builds the depth-only pass around `shadow_instanced.vert.hlsl`,
 * which reads one `Gfx::InstanceRecord` per `SV_InstanceID` from storage slot 1 of set 3 - the
 * same slot `ForwardPass::createInstanced` uses, decoded by the shared `instance_common.hlsl` -
 * and transforms each instance into the light camera. The instanced `record` overloads take the
 * caller's `InstanceBuffer`; the draw count is `MeshDrawRange::instanceCount` and a range asking
 * for more instances than were uploaded is refused, exactly like the forward instanced pass. The
 * Sandbox routes an `EXT_mesh_gpu_instancing` node through it in the cascades, the spot map and
 * the point atlas, so every instance casts a shadow instead of only the node's own transform.
 *
 * @section lte_shadow_map_reuse What this is built from
 *
 * | Need | Existing type used | Not invented here |
 * |---|---|---|
 * | the pass bracket and target depth image | `RenderTarget` / `RenderPassScope` | a second begin/end pair |
 * | the mesh binding and indexed draw | `Gfx::recordBind` / `Gfx::recordDraw` / `Gfx::recordDrawInstanced` (`GFX/LteMesh.hpp`) | another stride/byte-offset or instanced-draw recorder |
 * | the per-instance record and its upload | `InstanceRecord`, `instanceTexels`, `InstanceBuffer` (`GFX/LteInstancing.hpp`) | a second matrix packing or instance buffer |
 * | the HLSL instance-record decode | `instance_common.hlsl` (`InstanceTexel`, `instanceRecord`), shared with `lambert_instanced.vert.hlsl` | a second `StructuredBuffer` layout |
 * | pipelines and payload lifetime | `ResourceFactory` / `Pipeline` | a second resource cache |
 * | light-space camera math | `glm` | a private matrix type |
 * | multi-light map arrays and atlases | `SpotShadowMap`/`PointShadowMap`, `pointShadowAtlasTile` (`GFX/LteShadowMap.hpp`), `RenderTarget` tiles | a second per-light map type |
 * | shadow quality tiers and filter variants | `DirectionalShadowMapDescription` biases/resolution, `PcssSettings`/`VsmSettings` CPU references | a second shadow-filter vocabulary |
 * | per-light face culling | `Elv::Util::Aabb`, `Elv::Util::Frustum::fromViewProjection`, `Visibility` (`Elvavena/Util/Math`) | a second culling or light-volume test |
 */
#include <Lotte/LotteLib.hpp>
#include <Lotte/LteKld.hpp>
#include <Lotte/GFX/LteClipSpaceConventions.hpp>
#include <Lotte/GFX/LteMesh.hpp>
#include <Lotte/GFX/LtePipeline.hpp>
#include <Lotte/GFX/LteRenderTarget.hpp>
#include <Lotte/GFX/LteResourceFactory.hpp>
#include <Lotte/GFX/LteForwardPass.hpp>
#include <Elvavena/Util/Math/ElvBounds.hpp>
#include <Elvavena/Util/Math/ElvFrustum.hpp>
#include <glm/glm.hpp>
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace Lotte {
namespace Gfx {

class GraphicsPipelineCache;
class InstanceBuffer;
struct FrameUniforms;
class UploadedSkinPalette;

/** @brief Preset shadow quality tiers: resolution, bias and PCF grid size. */
enum class ShadowQualityTier : std::uint8_t {
	Low,    ///< 512 map, 2x2 weighted PCF.
	Medium, ///< 1024 map, 3x3 PCF.
	High    ///< 2048 map, 5x5 PCF.
};

/** @brief Shadow filtering mode selected in `FrameUniforms::shadowQuality.w`. */
enum class ShadowFilterMode : std::uint8_t {
	Pcf,  ///< Weighted 2x2 or tier-grid PCF (default).
	Pcss, ///< Blocker search plus variable-penumbra PCF.
	Vsm   ///< 3x3 depth-moment variance shadow map.
};

/** @brief Values one @ref ShadowQualityTier contributes to a shadow-map description. */
struct ShadowTierSettings {
	std::uint16_t resolution = 1024; ///< Map edge in texels.
	float normalBias = 0.0015f;      ///< Constant normal offset in light-space depth units.
	float slopeBias = 0.003f;        ///< Slope-scaled offset at grazing light angles.
	std::uint8_t pcfGridSize = 2;    ///< PCF tap grid edge (`2`, `3` or `5`).
	ShadowFilterMode filterMode = ShadowFilterMode::Pcf; ///< Filter variant for the tier.
};

/** @brief The light camera and depth map's shape. */
struct DirectionalShadowMapDescription {
	/// @brief Depth image edge length in texels; must be non-zero for a stored map.
	std::uint16_t resolution = 1024;
	/// @brief Direction **towards** the light, world space; normalized by the map.
	glm::fvec3 lightDirection { 0.0f, 1.0f, 0.0f };
	/// @brief World-space centre of the light's orthographic box.
	glm::fvec3 centre { 0.0f };
	/// @brief Half-extent of the light's orthographic box.
	float radius = 50.0f;
	/// @brief Distance from the light to the centre.
	float distance = 100.0f;
	/// @brief Near plane of the light camera.
	float nearPlane = 0.1f;
	/// @brief Far plane of the light camera.
	float farPlane = 200.0f;
	/// @brief Constant normal offset in light-space depth units.
	float normalBias = 0.0015f;
	/// @brief Slope-scaled depth bias applied when the light is grazing.
	float slopeBias = 0.003f;
	/// @brief PCF tier applied by @ref DirectionalShadowMap::configure.
	ShadowQualityTier qualityTier = ShadowQualityTier::Low;
	/// @brief Shader filter variant written to `shadowQuality.w`.
	ShadowFilterMode filterMode = ShadowFilterMode::Pcf;
};

/**
 * @brief Returns the resolution, bias and PCF-grid preset for @p tier.
 * @param tier Quality tier selected by the caller or a capture config.
 * @return The preset; `Low` keeps the historical 2x2 path.
 */
[[nodiscard]] MH_LOTTE_API ShadowTierSettings shadowTierSettings(ShadowQualityTier tier) noexcept;

/** @brief Applies a quality tier's resolution and biases to a directional description. */
MH_LOTTE_API void applyShadowTier(DirectionalShadowMapDescription& description,
		ShadowQualityTier tier) noexcept;

/** @brief Settings for soft shadow filtering quality tiers. */
struct PcssSettings {
	/** @brief Light size in normalized shadow-map units; broadens the penumbra. */
	float lightSize = 0.02f;
	/** @brief Blocker-search disc radius in normalized shadow-map units. */
	float blockerSearchRadius = 0.02f;
	/** @brief Number of blocker/PFC taps along the spiral; bounded to `[1, 64]`. */
	std::uint32_t samples = 12;
	/** @brief Upper bound on the penumbra radius in shadow-map units. */
	float maxPenumbra = 0.1f;
};

/** @brief Settings for variance shadow map filtering. */
struct VsmSettings {
	/** @brief Minimum variance; prevents light bleeding from a zero-variance map. */
	float minVariance = 1e-4f;
	/** @brief Removes a fraction of the light bleeding near depth discontinuities. */
	float lightBleedReduction = 0.2f;
};

/**
 * @brief The CPU side of a directional shadow map.
 *
 * The depth buffer is row-major with row 0 at the top of the light image, matching the CPU
 * occlusion buffer's convention. It is mutable through @ref setDepth so a software rasteriser or
 * a test can fill it; a GPU renderer fills it with @ref ShadowPass instead.
 */
class MH_LOTTE_API DirectionalShadowMap {
public:
	/** @brief Creates an empty map; call @ref configure first. */
	DirectionalShadowMap() = default;
	/** @brief Creates a configured map. */
	explicit DirectionalShadowMap(const DirectionalShadowMapDescription& description);

	/** @brief Rebuilds the light camera without allocating or clearing the CPU depth buffer. */
	void configureCamera(const DirectionalShadowMapDescription& description) noexcept;
	/** @brief Rebuilds the light camera and clears the depth buffer to 1. */
	void configure(const DirectionalShadowMapDescription& description);
	/** @brief The current description. */
	[[nodiscard]] const DirectionalShadowMapDescription& description() const noexcept
	{
		return desc;
	}
	/** @brief The light's world-to-clip-space matrix. */
	[[nodiscard]] const glm::mat4& lightViewProjection() const noexcept { return viewProjection; }
	/** @brief Number of texels along one edge. */
	[[nodiscard]] std::uint16_t resolution() const noexcept { return desc.resolution; }
	/** @brief The row-major depth image, or empty before @ref configure. */
	[[nodiscard]] std::span<const float> depths() const noexcept { return depth; }

	/** @brief Clears every stored depth to 1. */
	void clear();
	/** @brief Stores one caster depth; out-of-range coordinates and values are ignored. */
	void setDepth(std::uint32_t x, std::uint32_t y, float normalizedDepth);
	/** @brief Nearest depth at a normalized coordinate; 1 outside the map. */
	[[nodiscard]] float depthAt(float u, float v) const noexcept;

	/**
	 * @brief World position to normalized shadow coordinates.
	 * @return `xy` in `[0, 1]`, `z` in `[0, 1]`; `w` is the clip-space w (zero behind the light).
	 */
	[[nodiscard]] glm::fvec4 shadowCoordinate(const glm::fvec3& world) const noexcept;

	/**
	 * @brief One receiver's visibility from a bilinear-weighted 2x2 PCF tap.
	 * @param world Receiver position.
	 * @param nDotL Clamped cosine between the receiver normal and the light direction.
	 * @return `1` fully lit, `0` fully shadowed; outside the map is lit.
	 */
	[[nodiscard]] float visibility(const glm::fvec3& world, float nDotL = 1.0f) const noexcept;
	/**
	 * @brief Visibility using an explicit PCF quality tier.
	 * @param world Receiver position.
	 * @param nDotL Clamped normal/light cosine for slope bias.
	 * @param tier PCF grid preset; `Low` keeps the bilinear 2x2 path.
	 */
	[[nodiscard]] float visibility(const glm::fvec3& world, float nDotL,
			ShadowQualityTier tier) const noexcept;
	/** @brief Selects the PCF tier written by @ref applyTo. */
	void setQualityTier(ShadowQualityTier tier) noexcept { tier_ = tier; }
	/// @brief Current PCF tier.
	[[nodiscard]] ShadowQualityTier qualityTier() const noexcept { return tier_; }
	/** @brief Selects the shader filter mode (PCF, PCSS or VSM). */
	void setFilterMode(ShadowFilterMode mode) noexcept { filterMode_ = mode; }
	/// @brief Current shader filter mode.
	[[nodiscard]] ShadowFilterMode filterMode() const noexcept { return filterMode_; }
	/** @brief Settings the PCSS shader variant reads when @ref filterMode is `Pcss`. */
	void setPcssSettings(const PcssSettings& settings) noexcept { pcss_ = settings; }
	/// @brief Current PCSS shader settings.
	[[nodiscard]] const PcssSettings& pcssSettings() const noexcept { return pcss_; }
	/** @brief Settings the VSM shader variant reads when @ref filterMode is `Vsm`. */
	void setVsmSettings(const VsmSettings& settings) noexcept { vsm_ = settings; }
	/// @brief Current VSM shader settings.
	[[nodiscard]] const VsmSettings& vsmSettings() const noexcept { return vsm_; }

	/**
	 * @brief Percentage-closer soft shadow visibility from a blocker search and variable PCF.
	 * @param world Receiver position.
	 * @param nDotL Clamped normal/light cosine for slope bias.
	 * @param settings Light size, blocker radius and tap bound.
	 * @return `1` lit, `0` fully shadowed; outside the map is lit.
	 */
	[[nodiscard]] float visibilityPcss(const glm::fvec3& world, float nDotL,
					   const PcssSettings& settings = {}) const noexcept;

	/**
	 * @brief Variance shadow map visibility using first/second depth moments.
	 * @param world Receiver position.
	 * @param nDotL Clamped normal/light cosine for slope bias.
	 * @param settings Minimum variance and light-bleed reduction.
	 * @return `1` lit, `0` fully shadowed; outside the map is lit.
	 */
	[[nodiscard]] float visibilityVsm(const glm::fvec3& world, float nDotL,
					  const VsmSettings& settings = {}) const noexcept;

	/**
	 * @brief Writes this map's light matrix and lookup parameters into a forward frame block.
	 * @param frame The block `Gfx::ForwardPass` uploads at slot 0; every other member is untouched.
	 *
	 * This is the CPU/GPU seam of step 4: the reference lookup is @ref visibility, and the fragment
	 * shader's transcription of it reads exactly these four numbers
	 * (`FrameUniforms::shadowParameters`) plus @ref lightViewProjection. Because the map writes them
	 * itself, a frame cannot end up with half a lookup - a light matrix from here and a bias from
	 * somewhere else. The caller then hands the shadow target's depth image to
	 * `Gfx::ForwardPass::record`.
	 */
	void applyTo(FrameUniforms& frame) const noexcept;
	/** @brief Writes this map's matrix into cascade 0, 1 or 2 of @p frame. */
	void applyTo(FrameUniforms& frame, std::uint32_t cascade) const noexcept;

private:
	DirectionalShadowMapDescription desc;
	glm::mat4 viewProjection { 1.0f };
	std::vector<float> depth;
	bool configured_ = false;
	ShadowQualityTier tier_ = ShadowQualityTier::Low;
	ShadowFilterMode filterMode_ = ShadowFilterMode::Pcf;
	PcssSettings pcss_ {};
	VsmSettings vsm_ {};
};

/**
 * @brief One spot light's perspective shadow camera.
 *
 * The pass is the same `ShadowPass`; only the projection differs (a perspective cone instead of
 * an orthographic box). `SpotShadowArray` packs up to four of these into a 2x2 atlas and the
 * forward shader selects a slot by the light index stored in its parameters.
 */
struct SpotShadowMapDescription {
	std::uint16_t resolution = 1024;
	glm::fvec3 position { 0.0f };
	/// @brief Direction from the light towards its target.
	glm::fvec3 direction { 0.0f, -1.0f, 0.0f };
	/// @brief Cosine of the outer cone half-angle.
	float outerConeCosine = 0.7071068f;
	float nearPlane = 0.1f;
	float farPlane = 40.0f;
	float normalBias = 0.0015f;
	float slopeBias = 0.003f;
	/// @brief PCF tier used by the host when this spot map is configured.
	ShadowQualityTier qualityTier = ShadowQualityTier::Low;
	/// @brief Shader filter variant (the cascade map owns the global filter selector).
	ShadowFilterMode filterMode = ShadowFilterMode::Pcf;
};

class MH_LOTTE_API SpotShadowMap {
public:
	SpotShadowMap() = default;
	void configure(const SpotShadowMapDescription& description);
	[[nodiscard]] bool isValid() const noexcept { return valid_; }
	[[nodiscard]] const glm::mat4& lightViewProjection() const noexcept { return viewProjection; }
	/**
	 * @brief Writes this map's matrix and lookup constants into @p frame for @p lightIndex.
	 * @param frame Frame block to update.
	 * @param lightIndex Index into the punctual-light block.
	 * @param slot Spot-shadow array slot; `0` also fills the legacy single-spot fields.
	 */
	void applyTo(FrameUniforms& frame, std::uint32_t lightIndex,
			std::uint32_t slot = 0u) const noexcept;

private:
	SpotShadowMapDescription desc;
	glm::mat4 viewProjection { 1.0f };
	bool valid_ = false;
};

/// @brief Columns of the multi-spot shadow atlas (`SpotShadowAtlasRows * Columns == 4`).
inline constexpr std::uint32_t SpotShadowAtlasColumns = 2;
/// @brief Rows of the multi-spot shadow atlas.
inline constexpr std::uint32_t SpotShadowAtlasRows = 2;

/**
 * @brief The tile of one spot shadow slot in the shared spot atlas.
 * @param slot Spot shadow slot in `[0, MaxSpotShadowLights)`.
 * @param tileSize Edge length of one square spot tile in pixels.
 * @return The tile rectangle in top-left pixels; empty for an invalid slot.
 */
[[nodiscard]] MH_LOTTE_API PixelRect spotShadowAtlasTile(std::uint32_t slot,
		std::uint16_t tileSize) noexcept;

/** @brief Fixed-capacity spot shadow array sharing one 2x2 atlas and one sampler slot. */
class MH_LOTTE_API SpotShadowArray {
public:
	SpotShadowArray() = default;
	/**
	 * @brief Configures one array slot.
	 * @param slot Shadow slot in `[0, MaxSpotShadowLights)`.
	 * @param lightIndex Index of the spot light in the punctual-light block.
	 * @param description Spot camera description.
	 * @return True when @p slot is in range; out-of-range slots are ignored.
	 */
	bool configure(std::uint32_t slot, std::uint32_t lightIndex,
			const SpotShadowMapDescription& description);
	/// @brief The map in @p slot, or null when out of range.
	[[nodiscard]] const SpotShadowMap* map(std::uint32_t slot) const noexcept;
	/// @brief Punctual-light index for @p slot, or 0 when out of range.
	[[nodiscard]] std::uint32_t lightIndex(std::uint32_t slot) const noexcept;
	/// @brief True when at least one slot is valid.
	[[nodiscard]] bool isValid() const noexcept;
	/// @brief Number of valid slots.
	[[nodiscard]] std::uint32_t count() const noexcept;
	/// @brief Writes every configured slot into @p frame's spot shadow arrays.
	void applyTo(FrameUniforms& frame) const noexcept;

private:
	std::array<SpotShadowMap, MaxSpotShadowLights> maps_ {};
	std::array<std::uint32_t, MaxSpotShadowLights> lightIndices_ {};
	std::array<bool, MaxSpotShadowLights> valid_ {};
};

/** @brief Applies a quality tier's resolution and biases to a spot description. */
MH_LOTTE_API void applyShadowTier(SpotShadowMapDescription& description,
		ShadowQualityTier tier) noexcept;

/**
 * @brief One point light's six-face cube shadow.
 *
 * Each face is a 90-degree perspective camera looking along +X/-X/+Y/-Y/+Z/-Z. The forward shader
 * picks the face by the largest component of `world - lightPosition` and samples the matching
 * depth image; `applyTo` writes all six matrices and the light index into the frame block.
 */
struct PointShadowMapDescription {
	std::uint16_t resolution = 512;
	glm::fvec3 position { 0.0f };
	float range = 12.0f;
	float nearPlane = 0.1f;
	float normalBias = 0.0015f;
	float slopeBias = 0.003f;
	/// @brief PCF tier used by the host when this point map is configured.
	ShadowQualityTier qualityTier = ShadowQualityTier::Low;
	/// @brief Shader filter variant (the cascade map owns the global filter selector).
	ShadowFilterMode filterMode = ShadowFilterMode::Pcf;
};

/// @brief Number of faces of one point light's cube shadow (+X, -X, +Y, -Y, +Z, -Z).
inline constexpr std::size_t PointShadowFaceCount = 6;

/**
 * @brief Columns of the point-shadow face atlas the forward shader samples as one texture.
 *
 * The six faces are rendered as tiles of one 2D depth target instead of six separate maps,
 * because the fragment stage of a GL program has at most 32 sampler units and `lambert.frag`
 * sits at that ceiling: six face bindings pushed it to 34. `lambert.frag.hlsl` remaps the face
 * uv into the cell `(face % Columns, face / Columns)` with `v` growing upward, which is the
 * same tiling @ref pointShadowAtlasTile hands the depth pass.
 */
inline constexpr std::uint32_t PointShadowAtlasColumns = 3;
/// @brief Rows of the same atlas: `Columns * Rows == PointShadowFaceCount`.
inline constexpr std::uint32_t PointShadowAtlasRows = 2;

static_assert(PointShadowAtlasColumns * PointShadowAtlasRows == PointShadowFaceCount,
	      "the point-shadow atlas must hold every face of the cube, and no more");

/**
 * @brief The tile of one face inside the point-shadow atlas, in top-left pixels.
 * @param face Face index in +X, -X, +Y, -Y, +Z, -Z order; faces are laid out row-major from
 *        the atlas's top-left cell.
 * @param tileSize Edge length of one square face tile in pixels; zero when @p face is out of
 *        range.
 * @return The tile rectangle; an empty rectangle for an invalid face.
 */
[[nodiscard]] MH_LOTTE_API PixelRect pointShadowAtlasTile(std::size_t face,
							  std::uint16_t tileSize) noexcept;

class MH_LOTTE_API PointShadowMap {
public:
	PointShadowMap() = default;
	/** @brief Builds the six 90-degree face cameras and the lookup constants. */
	void configure(const PointShadowMapDescription& description);
	[[nodiscard]] bool isValid() const noexcept { return valid_; }
	/// @brief World-to-clip matrix for face @p face (+X,-X,+Y,-Y,+Z,-Z order).
	[[nodiscard]] const glm::mat4& viewProjection(std::size_t face) const noexcept
	{
		return viewProjections[face];
	}
	[[nodiscard]] const std::array<glm::mat4, 6>& allViewProjections() const noexcept
	{
		return viewProjections;
	}
	/**
	 * @brief Writes the six matrices and lookup constants into @p frame for @p lightIndex.
	 * @param frame Frame block to update.
	 * @param lightIndex Index into the punctual-light block.
	 * @param slot Point-atlas array slot; `0` also fills the legacy single-atlas fields.
	 */
	void applyTo(FrameUniforms& frame, std::uint32_t lightIndex,
			std::uint32_t slot = 0u) const noexcept;

private:
	PointShadowMapDescription desc;
	std::array<glm::mat4, 6> viewProjections {
		glm::mat4(1.0f), glm::mat4(1.0f), glm::mat4(1.0f),
		glm::mat4(1.0f), glm::mat4(1.0f), glm::mat4(1.0f)
	};
	bool valid_ = false;
};

/// @brief Point-light blocks in one multi-light face atlas (`2 x 2` blocks of six faces).
inline constexpr std::uint32_t PointShadowArrayLightColumns = 2;
/// @brief Rows of point-light blocks in the multi-light face atlas.
inline constexpr std::uint32_t PointShadowArrayLightRows = 2;
/// @brief Total atlas columns: `PointShadowAtlasColumns * PointShadowArrayLightColumns`.
inline constexpr std::uint32_t PointShadowArrayColumns =
	PointShadowAtlasColumns * PointShadowArrayLightColumns;
/// @brief Total atlas rows: `PointShadowAtlasRows * PointShadowArrayLightRows`.
inline constexpr std::uint32_t PointShadowArrayRows =
	PointShadowAtlasRows * PointShadowArrayLightRows;
static_assert(PointShadowArrayLightColumns * PointShadowArrayLightRows == MaxPointShadowLights,
	      "the multi-point atlas must hold one 3x2 block per point shadow slot");

/**
 * @brief The tile of one point-shadow face in the multi-light atlas.
 * @param lightSlot Point shadow slot in `[0, MaxPointShadowLights)`.
 * @param face Face index in +X,-X,+Y,-Y,+Z,-Z order.
 * @param tileSize Edge length of one square face tile in pixels.
 * @return The tile rectangle in top-left pixels; empty for an invalid slot/face.
 */
[[nodiscard]] MH_LOTTE_API PixelRect pointShadowArrayAtlasTile(std::uint32_t lightSlot,
		std::size_t face, std::uint16_t tileSize) noexcept;

/** @brief Fixed-capacity point shadow array sharing one multi-light 6x4 face atlas. */
class MH_LOTTE_API PointShadowArray {
public:
	PointShadowArray() = default;
	/**
	 * @brief Configures one array slot.
	 * @param slot Shadow slot in `[0, MaxPointShadowLights)`.
	 * @param lightIndex Index of the point light in the punctual-light block.
	 * @param description Point camera description.
	 * @return True when @p slot is in range; out-of-range slots are ignored.
	 */
	bool configure(std::uint32_t slot, std::uint32_t lightIndex,
			const PointShadowMapDescription& description);
	/// @brief The map in @p slot, or null when out of range.
	[[nodiscard]] const PointShadowMap* map(std::uint32_t slot) const noexcept;
	/// @brief Punctual-light index for @p slot, or 0 when out of range.
	[[nodiscard]] std::uint32_t lightIndex(std::uint32_t slot) const noexcept;
	/// @brief True when at least one slot is valid.
	[[nodiscard]] bool isValid() const noexcept;
	/// @brief Number of valid slots.
	[[nodiscard]] std::uint32_t count() const noexcept;
	/// @brief Writes every configured slot into @p frame's point shadow arrays.
	void applyTo(FrameUniforms& frame) const noexcept;

private:
	std::array<PointShadowMap, MaxPointShadowLights> maps_ {};
	std::array<std::uint32_t, MaxPointShadowLights> lightIndices_ {};
	std::array<bool, MaxPointShadowLights> valid_ {};
};

/** @brief Applies a quality tier's resolution and biases to a point description. */
MH_LOTTE_API void applyShadowTier(PointShadowMapDescription& description,
		ShadowQualityTier tier) noexcept;

/**
 * @brief Tests whether any scene bound intersects a shadow camera's frustum.
 * @param lightViewProjection Light camera matrix.
 * @param bounds Caster bounds in world space.
 * @param depthRange Clip depth range of @p lightViewProjection.
 * @return False when every bound is empty or outside the light frustum.
 *
 * The per-light face culling seam: a light slot/face whose frustum contains no caster can skip
 * its depth tile record, because the atlas was cleared to depth 1 once before the slot loop.
 */
[[nodiscard]] MH_LOTTE_API bool shadowFrustumIntersectsBounds(
		const glm::mat4& lightViewProjection, std::span<const Elv::Util::Aabb> bounds,
		Elv::Util::ClipDepthRange depthRange = Elv::Util::ClipDepthRange::ZeroToOne) noexcept;

/// @brief True when @p map's spot cone contains at least one caster bound.
[[nodiscard]] MH_LOTTE_API bool spotShadowIntersectsBounds(const SpotShadowMap& map,
		std::span<const Elv::Util::Aabb> bounds) noexcept;

/**
 * @brief Returns the point-shadow cube faces whose frustums contain at least one caster bound.
 * @param map Point light map; invalid maps yield no faces.
 * @param bounds Caster bounds in world space.
 * @return Bitmask indexed by face (`+X,-X,+Y,-Y,+Z,-Z`), bit `f` = face `f` has a caster.
 */
[[nodiscard]] MH_LOTTE_API std::uint32_t cullPointShadowFaces(const PointShadowMap& map,
		std::span<const Elv::Util::Aabb> bounds) noexcept;

/**
 *
 * The target must have a depth attachment. The colour attachment is still required by Kaldi's
 * render-target contract, so it is cleared and receives the shadow fragment's opaque black; only
 * the depth image is the map. The pass binds one uniform block (`lightViewProjection`) and one mesh.
 */
class MH_LOTTE_API ShadowPass {
public:
	/** @brief Creates an empty, invalid pass. */
	ShadowPass();
	~ShadowPass();

	ShadowPass(const ShadowPass&) = delete;
	ShadowPass& operator=(const ShadowPass&) = delete;
	ShadowPass(ShadowPass&&) noexcept;
	ShadowPass& operator=(ShadowPass&&) noexcept;

	/**
	 * @brief Records the pipeline and its uniform block.
	 * @param factory Factory that records every create/destroy command.
	 * @param pipeline Shader modules plus the caster's vertex layout.
	 * @param skinned Declare the joint-palette storage buffer at slot 0 of set 3.
	 * @param cache Optional pipeline cache; when given the pass borrows its handle instead of
	 *        creating a private pipeline.
	 * @return The pass.
	 */
	static ShadowPass create(ResourceFactory& factory, const Pipeline& pipeline,
			bool skinned = false, GraphicsPipelineCache* cache = nullptr);

	/**
	 * @brief Records the instanced pipeline (`shadow_instanced.vert.hlsl`) and its uniform block.
	 * @param factory Factory that records every create/destroy command.
	 * @param pipeline `shadow_instanced.vert` + `shadow.frag` and the caster's vertex layout.
	 * @param cache Optional pipeline cache; when given the pass borrows its handle instead of
	 *        creating a private pipeline.
	 * @return The pass; its draws require an @ref InstanceBuffer through the instanced @ref record
	 *         overloads.
	 *
	 * Declares the per-instance storage buffer at slot 1 of set 3, the same slot the instanced
	 * forward pipeline uses (`instance_common.hlsl` decodes the record for both).
	 */
	static ShadowPass createInstanced(ResourceFactory& factory, const Pipeline& pipeline,
			GraphicsPipelineCache* cache = nullptr);
	/**
	 * @brief Creates a depth pass with morph-target bindings (`shadow_morph[_skinned].vert`).
	 * @param factory Resource factory.
	 * @param pipeline `shadow_morph.vert` or `shadow_morph_skinned.vert` + `shadow.frag`.
	 * @param skinned True for the hard-skinned morph caster.
	 * @param cache Optional pipeline cache.
	 */
	static ShadowPass createMorphed(ResourceFactory& factory, const Pipeline& pipeline,
			bool skinned = false, GraphicsPipelineCache* cache = nullptr);
	/**
	 * @brief Creates a skinned caster pass for an explicit palette form and binding.
	 * @param factory Resource factory.
	 * @param pipeline `shadow_skinned[_dq][_tex].vert` + `shadow.frag`; the vertex module must
	 *        read the palette the (@p form, @p binding) pair selects.
	 * @param form Matrix or dual-quaternion payload.
	 * @param binding Storage buffer (slot 0 of set 3, the default form) or the `RGBA32F`
	 *        texture at @ref SkinPaletteTextureSlot (vertex stage).
	 * @param cache Optional pipeline cache.
	 *
	 * `create(..., skinned = true)` is this call with (matrix, storage buffer). A texture
	 * binding declares one sampled-texture row (vertex stage) instead of the palette storage
	 * buffer, so the depth-only layout stays free of a palette SSBO on a no-SSBO device.
	 */
	static ShadowPass createSkinned(ResourceFactory& factory, const Pipeline& pipeline,
			SkinPaletteForm form, SkinPaletteBinding binding,
			GraphicsPipelineCache* cache = nullptr);
	/**
	 * @brief Creates a morphing skinned caster pass for an explicit palette form and binding.
	 * @param factory Resource factory.
	 * @param pipeline `shadow_morph_skinned[_dq][_tex].vert` + `shadow.frag`.
	 * @param form Matrix or dual-quaternion payload.
	 * @param binding Storage buffer or `RGBA32F` texture; see @ref createSkinned.
	 * @param cache Optional pipeline cache.
	 */
	static ShadowPass createMorphedSkinned(ResourceFactory& factory, const Pipeline& pipeline,
			SkinPaletteForm form, SkinPaletteBinding binding,
			GraphicsPipelineCache* cache = nullptr);
	/**
	 * @brief Creates an instanced hard-skinned caster pass (`shadow_instanced_skinned.vert`).
	 * @param factory Resource factory.
	 * @param pipeline `shadow_instanced_skinned.vert` + `shadow.frag`.
	 * @param form Matrix or dual-quaternion payload.
	 * @param binding Storage buffer or `RGBA32F` texture.
	 * @param cache Optional pipeline cache.
	 * @return The pass.
	 */
	static ShadowPass createInstancedSkinned(ResourceFactory& factory, const Pipeline& pipeline,
			SkinPaletteForm form = SkinPaletteForm::Matrix,
			SkinPaletteBinding binding = SkinPaletteBinding::StorageBuffer,
			GraphicsPipelineCache* cache = nullptr);

	/** @brief True when the pipeline exists. */
	[[nodiscard]] bool isValid() const noexcept
	{
		return (cachedPipeline_ != 0 ? cachedPipeline_ : pipelineHandle_.id()) != 0;
	}
	/** @brief True when the pass was created through @ref createInstanced. */
	[[nodiscard]] bool instanced() const noexcept { return instanced_; }
	/** @brief True when the pass was created through @ref createMorphed. */
	[[nodiscard]] bool morphing() const noexcept { return morphing_; }
	/** @brief True when the pass was created for a skinned caster (any palette pair). */
	[[nodiscard]] bool skinning() const noexcept { return skinning_; }
	/** @brief The palette payload form the vertex module reads. */
	[[nodiscard]] SkinPaletteForm paletteForm() const noexcept { return paletteForm_; }
	/** @brief The palette binding the pipeline layout declares. */
	[[nodiscard]] SkinPaletteBinding paletteBinding() const noexcept { return paletteBinding_; }
	/**
	 * @brief Selects the morph buffer for subsequent shadow draws, or null to clear.
	 * @param targets Uploaded morph targets, or null to bind the zero-target fallback.
	 * @param vertexBase First vertex of the target range in the mesh's vertex buffer.
	 */
	void setMorphTargets(const UploadedMorphTargets* targets, std::uint32_t vertexBase = 0u);
	/** @brief Clears the morph selection. */
	void clearMorphTargets() noexcept { setMorphTargets(nullptr); }
	[[nodiscard]] Kld::HandleId morphBuffer() const noexcept { return morphBuffer_; }
	/** @brief The graphics pipeline handle the pass binds. */
	[[nodiscard]] Kld::HandleId pipeline() const noexcept
	{
		return cachedPipeline_ != 0 ? cachedPipeline_ : pipelineHandle_.id();
	}
	/** @brief Sets the floating-origin translation added back to local caster positions. */
	void setWorldOrigin(const glm::vec3& origin) noexcept { worldOrigin_ = origin; }
	/**
	 * @brief Selects the per-caster model/tint block used by subsequent shadow draws.
	 * @param object Model matrix (local-to-world) and unused tint.
	 *
	 * Defaults to identity, preserving the existing world-space caster path. The block is
	 * uploaded before the next render pass opens.
	 */
	void setObjectUniforms(const ObjectUniforms& object);
	/** @brief The current per-object block (identity unless set). */
	[[nodiscard]] const ObjectUniforms& objectUniforms() const noexcept { return lastObject_; }

	/**
	 * @brief Records one depth-only pass.
	 * @param target Target whose depth attachment becomes the map.
	 * @param lightViewProjection Light camera matrix from @ref DirectionalShadowMap.
	 * @param mesh Static caster mesh.
	 * @param range Submesh range to draw.
	 * @param options Clear choices; the default clears depth to 1.
	 */
	void record(const RenderTarget& target, const glm::mat4& lightViewProjection,
				const MeshView& mesh, const MeshDrawRange& range,
				const RenderPassOptions& options = {});

	/**
	 * @brief Records one depth-only pass with a hard-skinned palette.
	 * @param target Target whose depth attachment becomes the map.
	 * @param lightViewProjection Light camera matrix.
	 * @param mesh Skinned caster mesh (position, joints and weights).
	 * @param range Submesh range to draw.
	 * @param palette Uploaded joint palette; updated before the draw.
	 * @param options Clear choices.
	 * @throws std::logic_error When the pass is invalid or not created as skinned.
	 */
	void record(const RenderTarget& target, const glm::mat4& lightViewProjection,
				const MeshView& mesh, const MeshDrawRange& range,
				UploadedSkinPalette& palette, const RenderPassOptions& options = {});

	/**
	 * @brief Records one depth-only pass with a hard-skinned palette uploaded as a texture.
	 * @param target Target whose depth attachment becomes the map.
	 * @param lightViewProjection Light camera matrix; the cascade matrix from
	 *        @ref DirectionalShadowMap.
	 * @param mesh Skinned caster mesh (position, joints and weights).
	 * @param range Submesh range to draw.
	 * @param palette Palette uploaded as an `RGBA32F` texture; this call records its image
	 *        update and binds it at @ref SkinPaletteTextureSlot.
	 * @param options Clear choices; the default clears depth to 1.
	 * @throws std::logic_error When the pass is invalid, was not created with
	 *         @ref SkinPaletteBinding::Texture, or its form differs from the palette's.
	 */
	void record(const RenderTarget& target, const glm::mat4& lightViewProjection,
				const MeshView& mesh, const MeshDrawRange& range,
				UploadedSkinPaletteTexture& palette, const RenderPassOptions& options = {});

	/**
	 * @brief Records one depth-only pass for an instanced caster.
	 * @param target Target whose depth attachment becomes the map.
	 * @param lightViewProjection Light camera matrix from @ref DirectionalShadowMap.
	 * @param mesh Static caster mesh (one vertex buffer, drawn once per instance).
	 * @param range Submesh range to draw; `range.instanceCount` is the number of instances.
	 * @param instances Uploaded per-instance records (`InstanceBuffer::create`).
	 * @param options Clear choices; the default clears depth to 1.
	 * @throws std::logic_error When the pass is invalid or was not created through
	 *         @ref createInstanced, when @p instances is invalid, or when the range asks for more
	 *         instances than were uploaded.
	 */
	void record(const RenderTarget& target, const glm::mat4& lightViewProjection,
				const MeshView& mesh, const MeshDrawRange& range,
				const InstanceBuffer& instances, const RenderPassOptions& options = {});

	/**
	 * @brief Records one instanced hard-skinned depth-only pass.
	 * @param target Target whose depth attachment becomes the map.
	 * @param lightViewProjection Light camera matrix.
	 * @param mesh Skinned caster mesh.
	 * @param range Submesh range; `range.instanceCount` is the instance count.
	 * @param palette Uploaded joint palette.
	 * @param instances Uploaded per-instance records.
	 * @param options Clear choices.
	 */
	void record(const RenderTarget& target, const glm::mat4& lightViewProjection,
				const MeshView& mesh, const MeshDrawRange& range,
				UploadedSkinPalette& palette, const InstanceBuffer& instances,
				const RenderPassOptions& options = {});

	/**
	 * @brief Records one instanced depth-only pass into a rectangular tile of @p target.
	 * @param target Target whose depth attachment becomes the atlas.
	 * @param tile Tile rectangle in top-left pixels.
	 * @param lightViewProjection Light camera matrix of this face.
	 * @param mesh Static caster mesh.
	 * @param range Submesh range to draw; `range.instanceCount` is the number of instances.
	 * @param instances Uploaded per-instance records.
	 * @param options Clear choices.
	 * @throws std::logic_error Under the same conditions as the whole-target instanced overload.
	 */
	void record(const RenderTarget& target, const PixelRect& tile,
				const glm::mat4& lightViewProjection, const MeshView& mesh,
				const MeshDrawRange& range, const InstanceBuffer& instances,
				const RenderPassOptions& options = {});

	/**
	 * @brief Records one depth-only pass into a rectangular tile of @p target.
	 *
	 * The viewport and the scissor are both restricted to @p tile, in the target's top-left
	 * pixels - that is how the six faces of one point light share a single atlas target
	 * (`pointShadowAtlasTile`), so the forward shader samples all six through one binding
	 * instead of six, inside the 32-sampler ceiling of a GL fragment stage.
	 *
	 * Kaldi's attachment clear covers the whole image, not the viewport, so a caller that
	 * records the tiles one after the other passes `clearDepth = false` (and `clearColor =
	 * false`) for every tile after the first: the first tile's pass clears the atlas, the
	 * rest load it. Everything else - one uniform block, one mesh, one indexed draw - is
	 * identical to the whole-target overload.
	 * @param target Target whose depth attachment becomes the atlas.
	 * @param tile Tile rectangle in top-left pixels.
	 * @param lightViewProjection Light camera matrix of this face.
	 * @param mesh Static caster mesh.
	 * @param range Submesh range to draw.
	 * @param options Clear choices.
	 */
	void record(const RenderTarget& target, const PixelRect& tile,
				const glm::mat4& lightViewProjection, const MeshView& mesh,
				const MeshDrawRange& range, const RenderPassOptions& options = {});

	/** @brief One caster draw submitted inside a batched @ref ShadowPass::recordBatch pass. */
	struct BatchDraw {
		/** @brief Uploaded mesh view to bind and draw. */
		MeshView mesh {};
		/** @brief Index/instance range within @ref mesh. */
		MeshDrawRange range {};
		/** @brief Uploaded per-instance records (required for instanced shadow passes). */
		const InstanceBuffer* instances = nullptr;
		/** @brief Optional uploaded morph target set for morphed shadow passes. */
		UploadedMorphTargets* morph = nullptr;
		/** @brief Optional CPU morph weight set used to update @ref morph before the pass opens. */
		const MorphTargetSet* morphSet = nullptr;
		/** @brief First vertex of the morph range in @ref mesh. */
		std::uint32_t morphVertexBase = 0u;
		/** @brief Optional per-draw rasterizer cull override (used by depth prepasses). */
		std::optional<Kld::CullMode> cullMode;
		/** @brief Winding paired with @ref cullMode when overridden. */
		Kld::FrontFace frontFace = Kld::FrontFace::CounterClockwise;
		/** @brief Optional per-draw depth compare override (used for per-tile depth clears). */
		std::optional<Kld::CompareOp> depthCompare;
	};

	/** @brief One viewport/scissor tile and its light matrix within a batched shadow pass. */
	struct BatchTile {
		/** @brief Tile rectangle in top-left pixels. */
		PixelRect tile {};
		/** @brief Camera/light view-projection matrix for every draw in this tile. */
		glm::mat4 lightViewProjection { 1.0f };
		/** @brief Caster draws recorded into @ref tile. */
		std::span<const BatchDraw> draws {};
	};

	/**
	 * @brief Records multiple shadow tiles and draws inside a single `BeginRenderPass` /
	 *        `EndRenderPass` bracket using persistent uniform slab buffers.
	 * @param target Target whose depth attachment receives every tile.
	 * @param tiles Tiles to record sequentially within the single render pass.
	 * @param options Clear choices applied once when the pass opens.
	 */
	void recordBatch(const RenderTarget& target, std::span<const BatchTile> tiles,
					 const RenderPassOptions& options = {});

private:
	static ShadowPass build(ResourceFactory& factory, const Pipeline& pipeline, bool skinned,
			SkinPaletteForm paletteForm, SkinPaletteBinding paletteBinding,
			bool instanced, bool morphing, GraphicsPipelineCache* cache);
	void recordInternal(const RenderTarget& target, const glm::mat4& lightViewProjection,
			const MeshView& mesh, const MeshDrawRange& range,
			UploadedSkinPalette* palette, UploadedSkinPaletteTexture* paletteTexture,
			const RenderPassOptions& options, const PixelRect* tile = nullptr,
			const InstanceBuffer* instances = nullptr);

	struct ShadowUniforms {
		glm::mat4 lightViewProjection { 1.0f };
		glm::fvec4 worldOrigin { 0.0f, 0.0f, 0.0f, 0.0f };
	};
	static_assert(sizeof(ShadowUniforms) == 80,
			"the shadow block must stay one 80-byte uniform block");
	struct Layout;
	ResourceFactory* factory_ = nullptr;
	Pipeline pipeline_;
	Lotte::Pipeline pipelineHandle_;
	Kld::HandleId cachedPipeline_ = 0;
	Buffer uniformBuffer_;
	std::shared_ptr<ShadowUniforms> uniformData_;
	Buffer objectBuffer_;
	std::shared_ptr<ObjectUniforms> objectData_;
	bool hasObject_ = false;
	ObjectUniforms lastObject_ {};
	void uploadObject(const ObjectUniforms& object);
	void uploadMorphUniforms(const MorphUniforms& morph);
	bool morphing_ = false;
	Buffer morphUniformBuffer_;
	std::shared_ptr<MorphUniforms> morphUniformData_;
	MorphUniforms lastMorph_ {};
	bool hasMorph_ = false;
	Kld::HandleId morphBuffer_ = 0;
	std::uint32_t morphBytes_ = 0;
	Buffer morphFallback_;
	glm::mat4 lastViewProjection_ { 1.0f };
	glm::vec3 worldOrigin_ { 0.0f };
	glm::vec3 lastWorldOrigin_ { 0.0f };
	bool hasUniform_ = false;
	bool skinning_ = false;
	/// @brief The palette payload form the vertex module reads.
	SkinPaletteForm paletteForm_ = SkinPaletteForm::Matrix;
	/// @brief The palette binding the pipeline layout declares.
	SkinPaletteBinding paletteBinding_ = SkinPaletteBinding::StorageBuffer;
	bool instanced_ = false;
	Buffer paletteFallback_;
	static constexpr std::size_t kBatchRingSize = 6u;
	std::array<Buffer, kBatchRingSize> batchUniformBuffers_ {};
	std::array<std::uint32_t, kBatchRingSize> batchUniformCapacities_ {};
	std::array<std::shared_ptr<std::vector<std::byte>>, kBatchRingSize> batchUniformStaging_ {};
	std::array<Buffer, kBatchRingSize> batchMorphUniformBuffers_ {};
	std::array<std::uint32_t, kBatchRingSize> batchMorphUniformCapacities_ {};
	std::array<std::shared_ptr<std::vector<std::byte>>, kBatchRingSize> batchMorphStaging_ {};
	std::vector<std::uint32_t> scratchMorphOffsets_;
	std::vector<MorphUniforms> scratchUniqueMorphs_;
	std::size_t batchRingSlot_ = 0u;
};

} // namespace Gfx
} // namespace Lotte

#endif // LTESHADOWMAP_HPP
