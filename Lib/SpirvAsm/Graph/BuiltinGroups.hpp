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

/** @brief Returns all builtin `CompositeNodeDef` groups in dependency order. */
[[nodiscard]] std::vector<CompositeNodeDef> allBuiltinGroups();

/**
 * @brief Installs any missing builtin composite groups into @p graph.
 *
 * Existing groups with the same name are left untouched so user overrides or repeated
 * calls remain idempotent.
 */
void installBuiltinGroups(Graph& graph);

/** @brief Feature toggles for @ref buildLambertCoreGraph(). */
struct LambertCoreOptions {
	bool alphaMasked = false;       ///< Wires `alphaCutoff` into `ForwardOutput` (omits `EarlyFragmentTests`).
	bool useShadows = true;         ///< Samples directional shadow map (`TextureInput(0)`) via `DirectionalPcf2x2`.
	bool useNormalMap = true;       ///< Samples tangent-space normal map (`TextureInput(3)`).
	bool useOcclusion = true;       ///< Samples occlusion map (`TextureInput(4)`).
	bool useEmissive = true;        ///< Samples emissive map (`TextureInput(5)`).
	bool useFog = true;             ///< Applies `DistanceFog` from `FrameLighting`.
	bool useIbl = false;            ///< Samples raw cube or prefiltered IBL arrays + BRDF LUT (`t10..t13`).
	bool useClusteredLights = false; ///< Evaluates clustered punctual lights via SSBOs (`0..2`) + `RepeatLoop`.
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

} // namespace Spirv::Graph::Builtins

#endif // SPIRV_GRAPH_BUILTINGROUPS_HPP
