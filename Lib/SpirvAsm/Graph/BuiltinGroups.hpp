#ifndef SPIRV_GRAPH_BUILTINGROUPS_HPP
#define SPIRV_GRAPH_BUILTINGROUPS_HPP
/**
 * @file BuiltinGroups.hpp
 * @brief Reusable builtin composite node groups matching Lotte's shared HLSL libraries.
 *
 * Every group returned here is a plain @ref Spirv::Graph::CompositeNodeDef composed
 * strictly of existing graph nodes (no special opcodes, no compiler, no `spv::` types).
 * Installing them into a @ref Spirv::Graph::Graph makes them inspectable, serializable
 * via `Sandbox/SpirvGraphJson.cpp`, nestable inside user graphs, and flattened inline
 * by `flattenGraph()` with zero runtime overhead.
 *
 * Source-of-truth HLSL twins:
 *
 *  - `Lib/Lotte/Shaders/pbr_shading.hlsl` (`GgxAlpha`, `DistributionGgx`,
 *    `VisibilitySmithGgx`, `FresnelSchlickRgb`, `IntegrateBrdf`, `SpecularMultiscatter`,
 *    `MultiBounceAO`, `HorizonFade`, `SpecularOcclusion`, `BlendDetailNormalRnm`,
 *    `ShadeDirectional`).
 *  - `Lib/Lotte/Shaders/procedural_noise.hlsl` (`InterleavedGradient`).
 *  - `Lib/Lotte/Shaders/shadow_visibility.hlsl` (`DirectionalPcf2x2`).
 *  - `Lib/Lotte/Shaders/lambert_core.frag.hlsl` (`DistanceFog`, `buildLambertCoreGraph`).
 */
#include "Graph.hpp"
#include <vector>

namespace Spirv::Graph::Builtins {

/** @brief `"Lotte.Pbr.GgxAlpha"`: `(roughness)` -> `(alpha)`. */
[[nodiscard]] CompositeNodeDef ggxAlphaGroup();
/** @brief `"Lotte.Pbr.DistributionGgx"`: `(nDotH, alpha)` -> `(d)`. */
[[nodiscard]] CompositeNodeDef distributionGgxGroup();
/** @brief `"Lotte.Pbr.VisibilitySmithGgx"`: `(nDotV, nDotL, alpha)` -> `(vis)`. */
[[nodiscard]] CompositeNodeDef visibilitySmithGgxGroup();
/** @brief `"Lotte.Pbr.FresnelSchlickRgb"`: `(vDotH, f0)` -> `(fresnel)`. */
[[nodiscard]] CompositeNodeDef fresnelSchlickRgbGroup();
/** @brief `"Lotte.Pbr.IntegrateBrdf"`: `(nDotV, roughness)` -> `(brdf)` (Karis/UE4 fit). */
[[nodiscard]] CompositeNodeDef integrateBrdfGroup();
/** @brief `"Lotte.Pbr.SpecularMultiscatter"`: `(f0, brdf)` -> `(scale)`. */
[[nodiscard]] CompositeNodeDef specularMultiscatterGroup();
/** @brief `"Lotte.Pbr.MultiBounceAO"`: `(occlusion, albedo)` -> `(aoRgb)`. */
[[nodiscard]] CompositeNodeDef multiBounceAoGroup();
/** @brief `"Lotte.Pbr.HorizonFade"`: `(reflection, geometricNormal)` -> `(fade)`. */
[[nodiscard]] CompositeNodeDef horizonFadeGroup();
/** @brief `"Lotte.Pbr.SpecularOcclusion"`: `(nDotV, ao, roughness)` -> `(specAo)`. */
[[nodiscard]] CompositeNodeDef specularOcclusionGroup();
/** @brief `"Lotte.Pbr.BlendDetailNormalRnm"`: `(base, detail, strength)` -> `(normal)`. */
[[nodiscard]] CompositeNodeDef blendDetailNormalRnmGroup();
/** @brief `"Lotte.Noise.InterleavedGradient"`: `(screenPos, frameSeed)` -> `(noise)`. */
[[nodiscard]] CompositeNodeDef interleavedGradientNoiseGroup();
/** @brief `"Lotte.Forward.DistanceFog"`: `(radiance, fogColour, fogDensity, distance)` -> `(litRadiance, fogAmount)`. */
[[nodiscard]] CompositeNodeDef distanceFogGroup();
/** @brief `"Lotte.Shadow.DirectionalPcf2x2"`: `(shadowMap, lightViewProjection, shadowParameters, worldPos, nDotL)` -> `(visibility)`. */
[[nodiscard]] CompositeNodeDef shadowVisibility2x2PcfGroup();
/** @brief `"Lotte.Shadow.CascadedPcf2x2"`: 3-cascade atlas 2x2 bilinear PCF visibility. */
[[nodiscard]] CompositeNodeDef shadowVisibilityCascaded2x2PcfGroup();
/** @brief `"Lotte.Pbr.ShadeDirectional"`: nested directional GGX + multi-bounce AO composite. */
[[nodiscard]] CompositeNodeDef shadeDirectionalPbrGroup();
/** @brief `"Lotte.Ibl.CubeFaceUv"`: `(direction)` -> `(uv, face)` matching `ibl_common.hlsl`. */
[[nodiscard]] CompositeNodeDef iblCubeFaceUvGroup();
/** @brief `"Lotte.Ibl.EvaluatePrefiltered"`: evaluates raw cube or prefiltered IBL arrays + BRDF LUT. */
[[nodiscard]] CompositeNodeDef iblEvaluatePrefilteredGroup();
/** @brief `"Lotte.Lighting.PunctualLightStep"`: `RepeatLoop` body evaluating one clustered punctual light. */
[[nodiscard]] CompositeNodeDef punctualLightStepGroup();
/** @brief `"Lotte.Lighting.ClusteredPunctual"`: computes logarithmic cluster cell and invokes `RepeatLoop`. */
[[nodiscard]] CompositeNodeDef clusteredPunctualGroup();
/** @brief `"Lotte.Lighting.RectAreaLight"`: rectangular area light diffuse + GGX specular. */
[[nodiscard]] CompositeNodeDef rectAreaLightGroup();
/** @brief `"Lotte.Pbr.RefractionDirection"`: Snell refraction with TIR reflection fallback. */
[[nodiscard]] CompositeNodeDef refractionDirectionGroup();

// --- Standard math, colour, procedural and vector shader node groups ---
/** @brief `"Shader.Math.MapRange"`: remaps `value` from `[fromMin, fromMax]` to `[toMin, toMax]`. */
[[nodiscard]] CompositeNodeDef mapRangeGroup();
/** @brief `"Shader.Color.Invert"`: blends `colour` towards `1 - colour` by `factor`. */
[[nodiscard]] CompositeNodeDef invertColorGroup();
/** @brief `"Shader.Color.BrightContrast"`: adjusts RGB brightness and linear contrast around 0.5. */
[[nodiscard]] CompositeNodeDef brightContrastGroup();
/** @brief `"Shader.Color.Gamma"`: raises RGB channels to `gamma`. */
[[nodiscard]] CompositeNodeDef gammaGroup();
/** @brief `"Shader.Color.RgbToHsv"`: converts RGB `[0, 1]` to HSV `(h, s, v)`. */
[[nodiscard]] CompositeNodeDef rgbToHsvGroup();
/** @brief `"Shader.Color.HsvToRgb"`: converts HSV `(h, s, v)` to RGB `[0, 1]`. */
[[nodiscard]] CompositeNodeDef hsvToRgbGroup();
/** @brief `"Shader.Color.HueSaturationValue"`: shifts hue, scales saturation and value with blend factor. */
[[nodiscard]] CompositeNodeDef hueSaturationValueGroup();
/** @brief `"Shader.Color.Ramp3"`: three-stop linear RGB gradient ramp. */
[[nodiscard]] CompositeNodeDef colorRamp3Group();
/** @brief `"Shader.Input.LayerWeight"`: outputs `(fresnel, facing)` view-angle weights. */
[[nodiscard]] CompositeNodeDef layerWeightGroup();
/** @brief `"Shader.Texture.Gradient"`: linear gradient factor along `uv.x`. */
[[nodiscard]] CompositeNodeDef gradientTextureGroup();
/** @brief `"Shader.Texture.Wave"`: sinusoidal wave bands with distortion. */
[[nodiscard]] CompositeNodeDef waveTextureGroup();
/** @brief `"Shader.Texture.Brick"`: staggered procedural brick mask and colour. */
[[nodiscard]] CompositeNodeDef brickTextureGroup();
/** @brief `"Shader.Vector.Bump"`: derives perturbed world normal from scalar height via `dFdx`/`dFdy`. */
[[nodiscard]] CompositeNodeDef bumpGroup();
/** @brief `"Shader.Vector.RotateZ"`: rotates a `vec3` around the Z axis by `angle` radians. */
[[nodiscard]] CompositeNodeDef vectorRotateZGroup();
/** @brief `"Shader.Texture.WhiteNoise2D"`: deterministic 2D scalar + RGB hash noise. */
[[nodiscard]] CompositeNodeDef whiteNoise2dGroup();
/** @brief `"Shader.Texture.WhiteNoise3D"`: deterministic 3D scalar + RGB hash noise. */
[[nodiscard]] CompositeNodeDef whiteNoise3dGroup();
/** @brief `"Shader.Texture.FbmNoise2D"`: 4-octave normalized fractal Brownian motion over `ValueNoise2D`. */
[[nodiscard]] CompositeNodeDef fbmNoise2dGroup();
/** @brief `"Shader.Texture.Voronoi2D"`: 3x3 cellular distance, cell colour and feature position. */
[[nodiscard]] CompositeNodeDef voronoi2dGroup();
/** @brief `"Shader.Texture.MagicTexture"`: trigonometric interference RGB colour and factor. */
[[nodiscard]] CompositeNodeDef magicTextureGroup();
/** @brief `"Shader.Texture.RadialGradient"`: radial, spherical and quadratic-sphere factors from `(0.5, 0.5)`. */
[[nodiscard]] CompositeNodeDef radialGradientGroup();
/** @brief `"Shader.Color.BlendMultiply"`: blends `colourA` towards `colourA * colourB` by `factor`. */
[[nodiscard]] CompositeNodeDef colorBlendMultiplyGroup();
/** @brief `"Shader.Color.BlendScreen"`: blends `colourA` towards `1 - (1-a)(1-b)` by `factor`. */
[[nodiscard]] CompositeNodeDef colorBlendScreenGroup();
/** @brief `"Shader.Color.BlendOverlay"`: piecewise overlay blend of two colours by `factor`. */
[[nodiscard]] CompositeNodeDef colorBlendOverlayGroup();
/** @brief `"Shader.Color.Blackbody"`: analytic Planckian colour temperature (`1000..15000 K`). */
[[nodiscard]] CompositeNodeDef blackbodyGroup();
/** @brief `"Shader.Color.Wavelength"`: piecewise visible-spectrum RGB (`380..780 nm`). */
[[nodiscard]] CompositeNodeDef wavelengthGroup();
/** @brief `"Shader.Math.Squeeze"`: logistic sigmoid `1 / (1 + exp(-(value - center) * width))`. */
[[nodiscard]] CompositeNodeDef squeezeValueGroup();
/** @brief `"Shader.Math.SmoothMapRange"`: cubic Hermite smoothstepped remap between ranges. */
[[nodiscard]] CompositeNodeDef smoothMapRangeGroup();
/** @brief `"Shader.Vector.Mapping3D"`: scale -> XYZ Euler rotation -> translation transform. */
[[nodiscard]] CompositeNodeDef mapping3dGroup();
/** @brief `"Shader.Vector.RotateAxisAngle"`: Rodrigues axis-angle rotation of a `vec3`. */
[[nodiscard]] CompositeNodeDef vectorRotateAxisAngleGroup();
/** @brief `"Shader.Shading.ToonDiffuse"`: smoothstepped diffuse termination factor. */
[[nodiscard]] CompositeNodeDef toonDiffuseGroup();

/** @brief Returns all builtin `CompositeNodeDef` groups in dependency order. */
[[nodiscard]] std::vector<CompositeNodeDef> allBuiltinGroups();

/**
 * @brief Installs any missing builtin composite groups into @p graph.
 *
 * Existing groups with the same name are left untouched so user overrides or repeated
 * calls remain idempotent.
 */
void installBuiltinGroups(Graph& graph);

/** @brief IBL specialization mode for @ref buildLambertCoreGraph(). */
enum class IblMode : std::uint8_t {
	None,        ///< No IBL (constant hemisphere ambient fallback).
	RawCube,     ///< Samples only `TextureCubeInput(10)` + analytic `IntegrateBrdf`.
	Prefiltered, ///< Samples only irradiance/prefiltered `Texture2DArray`s (`11, 12`) + BRDF LUT (`13`).
	Auto,        ///< Emits both paths and switches at runtime on `environmentParameters.x`.
};

/** @brief Feature toggles for @ref buildLambertCoreGraph(). */
struct LambertCoreOptions {
	bool alphaMasked = false;         ///< Wires `alphaCutoff` into `ForwardOutput` (omits `EarlyFragmentTests`).
	bool useBaseColourMap = true;     ///< Samples base colour map (`TextureInput(1)`); else factor * vertex colour.
	bool useMetallicRoughnessMap = true; ///< Samples metallic-roughness map (`TextureInput(2)`); else scalar params.
	bool useShadows = true;           ///< Samples directional shadow map (`TextureInput(0)`).
	bool useCascadedShadows = false;  ///< Uses `CascadedPcf2x2` (3-cascade atlas) when `useShadows` is true.
	bool useNormalMap = true;         ///< Samples tangent-space normal map (`TextureInput(3)`).
	bool useOcclusion = true;         ///< Samples occlusion map (`TextureInput(4)`).
	bool useEmissive = true;          ///< Samples emissive map (`TextureInput(5)`).
	bool useFog = true;               ///< Applies `DistanceFog` from `FrameLighting`.
	bool useIbl = false;              ///< Legacy alias for `iblMode = IblMode::Auto` when `iblMode == None`.
	IblMode iblMode = IblMode::None;  ///< Specialized IBL mode emitting only active bindings.
	bool useClusteredLights = false;  ///< Evaluates clustered punctual lights via SSBOs (`0..2`) + `RepeatLoop`.
	bool useAreaLight = false;        ///< Evaluates 1 rectangular area light from `UniformParam` `5..8`.
	bool unlit = false;               ///< Outputs `albedo + emissive` directly without lighting or shadows.
};

/**
 * @brief Builds a branch-free `lambert_core.frag`-equivalent fragment graph.
 *
 * Emits only the textures and shading stages enabled by @p options, using the
 * builtin composite groups and terminating in `NodeKind::ForwardOutput` (5 MRTs).
 *
 * @param options Feature selection switches.
 * @return A self-contained, validated `Graph` with required builtin groups installed.
 */
[[nodiscard]] Graph buildLambertCoreGraph(const LambertCoreOptions& options = {});

/** @brief Feature toggles for @ref buildGbufferSurfaceGraph(). */
struct GbufferGraphOptions {
	bool alphaMasked = false;            ///< Wires `alphaCutoff` into `SurfaceOutput`.
	bool useBaseColourMap = true;        ///< Samples base colour map (`TextureInput(1)`).
	bool useMetallicRoughnessMap = true; ///< Samples metallic-roughness map (`TextureInput(2)`).
	bool useNormalMap = true;            ///< Samples tangent-space normal map (`TextureInput(3)`).
	bool useOcclusion = true;            ///< Samples occlusion map (`TextureInput(4)`).
	bool useEmissive = true;             ///< Samples emissive map (`TextureInput(5)`).
	bool unlit = false;                  ///< Sets `unlit` flag in `SurfaceOutput`.
};

/**
 * @brief Builds a minimal 4-MRT `SurfaceOutput` G-buffer fragment graph for `DeferredPass`.
 *
 * @param options Feature selection switches; inactive maps are omitted from descriptor layout.
 * @return A self-contained, validated `Graph` terminating in `NodeKind::SurfaceOutput`.
 */
[[nodiscard]] Graph buildGbufferSurfaceGraph(const GbufferGraphOptions& options = {});

} // namespace Spirv::Graph::Builtins

#endif // SPIRV_GRAPH_BUILTINGROUPS_HPP
