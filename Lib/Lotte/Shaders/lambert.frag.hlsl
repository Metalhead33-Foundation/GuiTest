// Cook-Torrance GGX, the shipping rung of the BRDF ladder (`docs/graphics/RENDERING_ROADMAP.md`
// §5.2). The module keeps the `lambert.*` name it shipped under, because the pass that binds it and
// the tests that name it are named after the pass, not the BRDF; this header states that rather
// than letting the name lie silently.
//
// This is the transcription of `Lotte::Material::shadePbr` (`Lotte/Material/LteShading.hpp`), and
// the two are compared by `UnitTests '[shading]'`: the reference's frozen rows pin the arithmetic,
// and the test parses this module's cross-compiled GLSL for the constants it exposes
// (`kPiInverse`, `kLambertExponent`, `kDielectricF0`, `kMinRoughness`), so editing one side without
// the other fails.
//
// Linearity: the inputs are linear radiance, the output is linear radiance. Gamma, tonemap and
// dithering happen once, in the composite pass (`Gfx::ColorGradingPass`), never here.

#include "pbr_shading.hlsl"
#include "luminance.hlsl"
#include "ibl_common.hlsl"
#include "radiance_cascade.hlsl"
#include "procedural_noise.hlsl"
#include "ltc_quad.hlsl"
// `FrameConstants` and the shadow lookups live in the shared includes.
#include "shadow_visibility.hlsl"


// Punctual lights live in their own block because only the fragment stage reads them.
// The four arrays match `Gfx::PunctualLightBlock`, member for member.
[[vk::binding(2, 2)]] cbuffer LightConstants : register(b2) {
    float4 punctualPositionRange[32];   // xyz position, w intensity
    float4 punctualColourIntensity[32]; // rgb colour, w range
    float4 punctualDirectionKind[32];   // xyz spot direction, w 1 for spot
    float4 punctualCone[32];            // x inner cosine, y outer cosine
    float4 areaPositionWidth[8];        // xyz centre, w width
    float4 areaRightHeight[8];          // xyz right axis, w height
    float4 areaUp[8];                   // xyz up axis
    float4 areaColour[8];               // rgb colour
    uint4 punctualCount;                // x number of valid entries
    uint4 areaCount;                    // x number of area lights
    // Cluster selection: mode in w (0 = bounded array, 1 = CPU map, 2 = GPU list).
    uint4 clusterGrid;                  // x/y/z grid, w mode
    float4 clusterViewport;             // x/y target pixel extent, z capacity, w y-down flip
    float4 clusterSliceDepth;           // x near plane, y far plane, z logarithmic flag
};

// Depth-slice coordinate of a unit clip depth, mirroring `Gfx::clusterSliceCoordinate`: linear in
// unit depth, or `z * ln(viewDepth / near) / ln(far / near)` when `sliceDepth.z > 0.5` - the
// logarithmic distribution that concentrates slices where the light ranges are.
float clusterSliceCoordinate(uint4 grid, float4 sliceDepth, float unitDepth) {
    if (sliceDepth.z > 0.5 && sliceDepth.x > 0.0 && sliceDepth.y > sliceDepth.x) {
        const float near = sliceDepth.x;
        const float far = sliceDepth.y;
        const float logRatio = log(far / near);
        if (logRatio > 1e-6) {
            // Inverts the perspective depth term: u = f (1 - n/z) / (f - n).
            const float denominator = max(far - unitDepth * (far - near), 1e-6);
            const float viewDepth = near * far / denominator;
            return float(grid.z) * log(max(viewDepth / near, 1e-6)) / logRatio;
        }
    }
    return unitDepth * float(grid.z);
}

// The directional shadow map (`Gfx::DirectionalShadowMap`): one depth texture and its sampler.
// `shadowParameters.x == 0` means no map is bound, and the lookup below returns full visibility
// without fetching - which is why the pass can bind a 1x1 fallback and still draw a complete
// pipeline. `Texture2D<float>` reads the depth attachment as a single channel; a comparison sampler
// would be a filterable-depth format, which is a later tier (`GFX/LteShadowMap.hpp`).
[[vk::binding(10, 0)]] TextureCube<float4> environmentCube : register(t12);
// The precomputed IBL set (`IblPrefilterPass` / `Material::CubemapEnvironment`): six-layer
// `Texture2DArray`s whose layers are the `+X,-X,+Y,-Y,+Z,-Z` faces (slots 12/13), plus the
// split-sum BRDF LUT (slot 14), all sampled with `environmentSampler`. `environmentParameters.x`
// selects the set: `0` no environment, `1` the sky-cube approximation above, `2` or more the
// prefiltered set.
[[vk::binding(12, 0)]] Texture2DArray<float4> irradianceCube : register(t10);
[[vk::binding(13, 0)]] Texture2DArray<float4> prefilteredCube : register(t11);
[[vk::binding(14, 0)]] Texture2D<float4> brdfLutTexture : register(t13);
// The point-light cube faces packed into one multi-light 6x4 atlas (slot 11): up to four point
// slots each own a 3x2 face block, one sampled texture instead of twenty-four. Every OpenGL
// profile caps the fragment stage at 32 samplers, and this module's slot table sits at that
// ceiling - the faces used to be six bindings (11..16). The tiles are laid out row-major from the
// target's top-left, which is the order `Gfx::pointShadowArrayAtlasTile` renders them in;
// `pointVisibility` remaps the face uv into its cell.
[[vk::binding(6, 1)]] SamplerState environmentSampler : register(s6);

// The material's base-colour texture, and its own sampler: a level's textures want linear filtering
// and wrapping, the shadow lookup wants nearest and clamping, so one sampler cannot serve both.
// `ForwardPass` binds a 1x1 white texel when the material has no texture, which is the neutral
// element of the albedo product below - that is what makes the binding optional without a second
// shader variant.
[[vk::binding(1, 0)]] Texture2D<float4> baseColourTexture : register(t1);
[[vk::binding(2, 0)]] Texture2D<float4> metallicRoughnessTexture : register(t2);
[[vk::binding(3, 0)]] Texture2D<float4> normalTexture : register(t3);
[[vk::binding(4, 0)]] Texture2D<float4> occlusionTexture : register(t4);
[[vk::binding(5, 0)]] Texture2D<float4> emissiveTexture : register(t5);
// Height field for parallax mapping (slot 33); a 1x1 black fallback yields zero offset.
[[vk::binding(33, 0)]] Texture2D<float4> heightTexture : register(t33);
// Named material surface texture slots; every one is sampled directly with its channel contract.
[[vk::binding(17, 0)]] Texture2D<float4> clearcoatTexture : register(t17);
[[vk::binding(18, 0)]] Texture2D<float4> clearcoatRoughnessTexture : register(t18);
[[vk::binding(19, 0)]] Texture2D<float4> clearcoatNormalTexture : register(t19);
[[vk::binding(20, 0)]] Texture2D<float4> sheenColourTexture : register(t20);
[[vk::binding(21, 0)]] Texture2D<float4> sheenRoughnessTexture : register(t21);
[[vk::binding(22, 0)]] Texture2D<float4> transmissionTexture : register(t22);
[[vk::binding(23, 0)]] Texture2D<float4> thicknessTexture : register(t23);
[[vk::binding(24, 0)]] Texture2D<float4> iridescenceTexture : register(t24);
[[vk::binding(25, 0)]] Texture2D<float4> iridescenceThicknessTexture : register(t25);
[[vk::binding(26, 0)]] Texture2D<float4> anisotropyTexture : register(t26);
[[vk::binding(27, 0)]] Texture2D<float4> specularTexture : register(t27);
[[vk::binding(28, 0)]] Texture2D<float4> specularColourTexture : register(t28);
[[vk::binding(29, 0)]] Texture2D<float4> multiscatterColourTexture : register(t29);
// The detail layer: a tiling linear multiplier over the base albedo (slot 19 in the uv rows).
// The pass binds a 1x1 white fallback when the material has none, so sampling it is always safe.
[[vk::binding(30, 0)]] Texture2D<float4> detailTexture : register(t30);
// The macro-variation layer: a low-frequency linear multiplier over the base albedo.
[[vk::binding(31, 0)]] Texture2D<float4> macroTexture : register(t31);
// Portal/mirror view target: sampled in screen space when the surface carries a portal flag.
[[vk::binding(32, 0)]] Texture2D<float4> portalTexture : register(t32);
[[vk::binding(6, 0)]] Texture2D<float4> clusterLights : register(t6);
[[vk::binding(2, 3)]] StructuredBuffer<uint> clusterCountBuffer : register(t7);
[[vk::binding(4, 3)]] StructuredBuffer<uint> clusterIndexBuffer : register(t8);
// The irradiance probe grid (`Material::IrradianceProbeGrid` through `Gfx::ProbeUpdatePass`):
// one probe is its L2 spherical-harmonic irradiance, one `float4` per coefficient, nine per probe,
// x-major. Read when `probeBoundsMin.w > 0.5` and `probeCounts.x > 0.5`; the constant `ambient`
// term (or the sky cube) is the fallback.
[[vk::binding(5, 3)]] StructuredBuffer<float4> probeIrradiance : register(t9);
// The radiance cascade (`Gfx::RadianceCascadePass` / `RadianceCascadeProducerPass`): the ladder
// descriptor at slot 7 (entry 0 is the header, `layout.x` = level count; a zeroed fallback reads
// as "no cascade") and the packed intervals at slot 8. Read through `radiance_cascade.hlsl`, the
// twin of `Gfx::sampleRadianceCascade` / `mergeRadianceCascades` / `CascadeIrradianceField`.
// When a cascade is bound it answers the diffuse ambient term, ahead of the probe grid.
[[vk::binding(7, 3)]] StructuredBuffer<CascadeLevelInfo> cascadeLadder : register(t10);
[[vk::binding(8, 3)]] StructuredBuffer<float4> cascadeIntervals : register(t11);
// Material samplers: the forward pass declares 16 sampler bindings (the D3D11/12 per-stage
// cap): 0 shadow, 6 environment/IBL/portal, and 14 material channels. The five core textures
// own channels 1..5; extension companion textures share their feature family's channel (the
// first bound slot in a family chooses the sampler); detail, macro and height have their own.
// `Gfx::ForwardPass::forwardSamplerSlotFor` is the same mapping on the C++ side.
[[vk::binding(1, 1)]] SamplerState baseColourSampler : register(s1);
[[vk::binding(2, 1)]] SamplerState metallicRoughnessSampler : register(s2);
[[vk::binding(3, 1)]] SamplerState normalSampler : register(s3);
[[vk::binding(4, 1)]] SamplerState occlusionSampler : register(s4);
[[vk::binding(5, 1)]] SamplerState emissiveSampler : register(s5);
[[vk::binding(7, 1)]] SamplerState clearcoatSampler : register(s7);
[[vk::binding(8, 1)]] SamplerState sheenSampler : register(s8);
[[vk::binding(9, 1)]] SamplerState transmissionSampler : register(s9);
[[vk::binding(10, 1)]] SamplerState iridescenceSampler : register(s10);
[[vk::binding(11, 1)]] SamplerState anisotropySampler : register(s11);
[[vk::binding(12, 1)]] SamplerState specularSampler : register(s12);
[[vk::binding(13, 1)]] SamplerState detailSampler : register(s13);
[[vk::binding(14, 1)]] SamplerState macroSampler : register(s14);
[[vk::binding(15, 1)]] SamplerState heightSampler : register(s15);

struct MaterialSurfaceConstants {
    float4 clearcoat;     // x factor, y roughness, z normal scale
    float4 sheen;         // rgb colour, a roughness
    float4 transmission;  // x transmission, y thickness, z attenuation distance, w iridescence
    float4 attenuation;   // rgb attenuation colour
    float4 iridescence;   // x thin-film ior, y min thickness, z max thickness
    float4 anisotropy;    // x strength, y rotation
    float4 specular;      // x factor, yzw colour
    float4 surface;       // x ior, y dispersion, z shader flags (1 thin, 2 cubemap, 4 detail normal RNM, 8 has normal map, 16 has height map, 32 has specular map, 64 has specular colour map, 128 has metallic-roughness map, 256 has uv transform/uv1, 512 SSD active, 1024 flags populated), w height scale (parallax)
    float4 scatter;       // rgb multiscatter colour factor, a scatter strength
    uint4 features;       // MaterialFeature mask
    float4 detail;        // x strength, y tiling scale, z quality (0 off, 1 cheap, 2 full), w detail normal strength
    float4 macro;         // x strength, y tiling scale, z/w reserved
    float4 portal;        // x enabled, y/z reciprocal target size, w reserved
    float4 parallax;      // x silhouette clip, y curved horizon, z self-shadow, w steps
    float4 curvature;     // xy per-axis curvature, zw reserved
    float4 uvRow0[20];    // per slot: a, b, offset x, texCoord set
    float4 uvRow1[20];    // per slot: c, d, offset y, unused
};
[[vk::binding(3, 2)]] cbuffer MaterialSurface : register(b3) { MaterialSurfaceConstants materialSurface; };

// `Gfx::Material::SurfaceConstants`, member for member: the base-colour factor (rgb) and opacity
// (a), a flag word whose `x` is "unlit", then the surface parameters - `x` metallic, `y` perceptual
// roughness, `z` normal scale, `w` alpha cutoff - and finally emissive rgb and strength.
struct SurfaceConstants {
    float4 baseColour;
    uint4 flags;
    float4 surfaceParameters;
    float4 emissive;
};
[[vk::binding(1, 2)]] cbuffer Surface : register(b1) { SurfaceConstants surface; };

struct VsOutput {
    float4 position : SV_Position;
    float3 normal : TEXCOORD0;
    float4 colour : TEXCOORD1;
    float3 worldPosition : TEXCOORD2;
    float2 uv : TEXCOORD3;
    float4 tangent : TEXCOORD4;
    float2 uv1 : TEXCOORD5;
    // Object-space position: the hashed-alpha object-space stipple hashes it (no history needed).
    float3 objectPosition : TEXCOORD6;
};

// Applies the per-slot TEXCOORD set and KHR_texture_transform affine map. Row0 carries
// (a, b, offsetX, texCoordSet), row1 (c, d, offsetY, 0), with an identity default.
float2 uvFor(uint slot, float2 uv0, float2 uv1) {
    const float4 row0 = materialSurface.uvRow0[slot];
    const float4 row1 = materialSurface.uvRow1[slot];
    const float2 uv = row0.w > 0.5 ? uv1 : uv0;
    return float2(row0.x * uv.x + row0.y * uv.y + row0.z,
                  row1.x * uv.x + row1.y * uv.y + row1.z);
}

float2 uvForFast(uint slot, float2 uv0, float2 uv1, bool hasUvTransform) {
    if (!hasUvTransform) {
        return uv0;
    }
    return uvFor(slot, uv0, uv1);
}

// Height-field sample for the SPOM march (slot 5, with the material's UV transform).
float sampleParallaxHeight(float2 baseUv, float2 uv1) {
    return saturate(heightTexture.Sample(heightSampler, uvFor(5u, baseUv, uv1)).r);
}

// A tangent frame derived from the normal, for meshes without a tangent stream. Picking the axis
// least aligned with the normal avoids the degenerate cross product; the reference lets a caller
// supply the tangent instead, and `shadingNormal`'s projection makes the two agree.
void tangentFrame(float3 n, out float3 tangent, out float3 bitangent) {
    const float3 helper = abs(n.y) < 0.999 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
    tangent = normalize(cross(helper, n));
    bitangent = cross(n, tangent);
}

// Builds the tangent frame once, before parallax, so the SPOM view/light directions share the
// same basis as normal mapping and anisotropy. Uses the mesh tangent when supplied, otherwise
// the UV derivative fallback (MikkTSpace-like).
void buildTangentFrame(float3 n, float4 tangentInput, float3 worldPosition, float2 uv,
                       out float3 tangent, out float3 bitangent) {
    float tangentSign = tangentInput.w >= 0.0 ? 1.0 : -1.0;
    tangent = tangentInput.xyz;
    tangent = tangent - n * dot(n, tangent);
    if (dot(tangent, tangent) < 1e-8) {
        const float3 dp1 = ddx(worldPosition);
        const float3 dp2 = ddy(worldPosition);
        const float2 duv1 = ddx(uv);
        const float2 duv2 = ddy(uv);
        const float3 dp2perp = cross(dp2, n);
        const float3 dp1perp = cross(n, dp1);
        const float3 uvT = dp2perp * duv1.x + dp1perp * duv2.x;
        const float3 uvB = dp2perp * duv1.y + dp1perp * duv2.y;
        const float uvMax = max(dot(uvT, uvT), dot(uvB, uvB));
        if (uvMax > 1e-12) {
            const float invMax = 1.0 / sqrt(uvMax);
            tangent = uvT * invMax;
            tangentSign = dot(cross(n, tangent), uvB) >= 0.0 ? 1.0 : -1.0;
        } else {
            float3 fallback;
            float3 unused;
            tangentFrame(n, fallback, unused);
            tangent = fallback;
            tangentSign = 1.0;
        }
    }
    tangent = normalize(tangent);
    bitangent = cross(n, tangent) * tangentSign;
}

// `integrateBrdf` and `specularMultiscatterScale` live in `pbr_shading.hlsl`: the directional
// helper there and the IBL/direct/punctual terms below share the one fit.

// Two-wave thin-film tint, matching `Material::thinFilmTint`.
float3 thinFilmTint(float thicknessNanometres, float ior) {
    const float thickness = max(thicknessNanometres, 0.0);
    const float index = max(ior, 1.0);
    if (thickness <= 0.0) {
        return float3(1.0, 1.0, 1.0);
    }
    return float3(
        0.5 + 0.5 * cos(4.0 * 3.141592653589793 * index * thickness / 650.0),
        0.5 + 0.5 * cos(4.0 * 3.141592653589793 * index * thickness / 550.0),
        0.5 + 0.5 * cos(4.0 * 3.141592653589793 * index * thickness / 450.0));
}

// Anisotropic GGX visibility, matching the KHR_materials_anisotropy sample implementation and
// `Material::visibilitySmithGgxAnisotropic`.
float visibilitySmithGgxAnisotropic(float nDotV, float nDotL, float tDotV, float bDotV,
                                    float tDotL, float bDotL, float alphaT, float alphaB) {
    const float ggxV = nDotL * length(float3(alphaT * tDotV, alphaB * bDotV, nDotV));
    const float ggxL = nDotV * length(float3(alphaT * tDotL, alphaB * bDotL, nDotL));
    return clamp(0.5 / max(ggxV + ggxL, 1e-8), 0.0, 1.0);
}

// Anisotropic GGX distribution, matching `Material::distributionGgxAnisotropic`.
float distributionGgxAnisotropic(float nDotH, float hDotT, float hDotB, float alphaT, float alphaB) {
    const float at = max(alphaT, 1e-4);
    const float ab = max(alphaB, 1e-4);
    const float denominator = (hDotT * hDotT) / (at * at) + (hDotB * hDotB) / (ab * ab) +
        nDotH * nDotH;
    return 1.0 / (3.141592653589793 * at * ab * denominator * denominator);
}

float3 linearToSrgb(float3 value) {
    // The target is RGBA8 and has no post/tonemap pass yet; encode the linear radiance once at the
    // end so the displayed image has the gamma the textures were authored in.
    return pow(saturate(value), 1.0 / 2.2);
}

float3 outputColour(float3 linearRadiance, uint hdr) {
    // The HDR chain tonemaps linear radiance exactly once. The legacy RGBA8 surface has no such
    // pass, so it asks for the sRGB encode here instead.
    if (hdr != 0u) {
        return linearRadiance;
    }
    return linearToSrgb(linearRadiance);
}

// The forward pass is an MRT producer: attachment 0 is the composite HDR colour, attachment 1 is
// the geometric world normal (encoded into [0, 1]) for SSAO, attachment 2 is the ambient /
// indirect contribution alone so the AO post pass can darken indirect light without touching
// sunlit direct radiance, attachment 3 is the transmission record and attachment 4 is the volume
// attenuation record. The geometric normal is used rather than the normal-mapped shading normal so
// brick/ornament maps cannot self-occlude the SSAO pass.
struct FragmentOutput {
    float4 colour : SV_Target0;
    float4 normal : SV_Target1;
    float4 ambient : SV_Target2;
    float4 surfaceData : SV_Target3;
    float4 volumeData : SV_Target4;
#if !defined(LOTTE_LAMBERT_OPAQUE_EARLYZ)
    float depth : SV_Depth;
#endif
};

FragmentOutput makeOutput(float3 linearRadiance, float3 ambientRadiance, float3 normal,
                          uint hdr, float opacity, float4 transmissionInfo, float4 volumeInfo,
                          float depth, float roughness, float ambientShare) {
    FragmentOutput output;
    output.colour = float4(outputColour(linearRadiance, hdr), opacity);
    const float3 encoded = normalize(normal) * 0.5 + 0.5;
    // `normal.a` carries the roughness and `ambient.a` the specular share of the ambient term:
    // the SSAO composite (`ssao.comp`) reads both to apply specular occlusion to the
    // reflections only (`Material::specularOcclusion`). Neither alpha was used before.
    output.normal = float4(encoded, roughness);
    output.ambient = float4(ambientRadiance, ambientShare);
    output.surfaceData = transmissionInfo;
    output.volumeData = volumeInfo;
#if !defined(LOTTE_LAMBERT_OPAQUE_EARLYZ)
    output.depth = depth;
#endif
    return output;
}

float charlieSheen(float roughness, float nDotH) {
    const float alpha = max(roughness * roughness, 1e-6);
    const float inverse = 1.0 / alpha;
    const float cos2 = saturate(nDotH * nDotH);
    const float sin2 = max(1.0 - cos2, 0.0078125);
    return (2.0 + inverse) * pow(sin2, inverse * 0.5) / (2.0 * 3.141592653589793);
}

float sheenVisibility(float nDotL, float nDotV) {
    return 1.0 / max(4.0 * (nDotL + nDotV - nDotL * nDotV), 0.001);
}

// Prefiltered specular radiance from the bound environment: the GGX-prefiltered array when the
// prefiltered set is bound (`environmentParameters.x > 1.5`), the sky cube at @p mip otherwise.
float3 environmentSample(float3 direction, float mip) {
    if (environmentParameters.x > 1.5) {
        uint face = 0u;
        const float2 uv = iblCubeFaceUv(direction, face);
        return prefilteredCube.SampleLevel(environmentSampler,
            float3(uv, float(face)), mip).rgb;
    }
    return environmentCube.SampleLevel(environmentSampler, direction, mip).rgb;
}

// One probe of the grid, x-major: `(z * cy + y) * cx + x` - the index `probe_update.comp.hlsl`
// writes. Each probe holds its L2 spherical-harmonic irradiance, one `float4` per coefficient
// (`Material::ShProbeFloat4s`, `Material/LteSphericalHarmonics.hpp`).
uint probeIndex(uint x, uint y, uint z, uint cx, uint cy) {
    return (z * cy + y) * cx + x;
}

// `Material::ShIrradiance::evaluate` for one probe: the nine coefficients weighted by @p basis.
float3 probeShIrradiance(uint probe, ShIrradianceBasis basis) {
    const uint base = probe * kShProbeFloat4s;
    float3 irradiance = probeIrradiance[base + 0u].rgb * basis.c0;
    irradiance += probeIrradiance[base + 1u].rgb * basis.c1;
    irradiance += probeIrradiance[base + 2u].rgb * basis.c2;
    irradiance += probeIrradiance[base + 3u].rgb * basis.c3;
    irradiance += probeIrradiance[base + 4u].rgb * basis.c4;
    irradiance += probeIrradiance[base + 5u].rgb * basis.c5;
    irradiance += probeIrradiance[base + 6u].rgb * basis.c6;
    irradiance += probeIrradiance[base + 7u].rgb * basis.c7;
    irradiance += probeIrradiance[base + 8u].rgb * basis.c8;
    return irradiance;
}

// Trilinear L2 spherical-harmonic probe sample, mirroring `Lotte::Material::trilinearCell` +
// `Material::ShIrradiance::evaluate` (`Material/LteProbeGrid.hpp`, `Material/LteSphericalHarmonics.hpp`):
// clamp to the grid bounds, floor the fractional coordinate, blend the eight corners' irradiance
// and clamp to non-negative (the bands ring below zero behind a light). @p normal is the shading
// normal - the bent normal of a normal-mapped surface - which is what makes the probes answer a
// direction rather than one number per position.
float3 sampleProbeIrradiance(float3 worldPosition, float3 normal) {
    const uint3 counts = uint3(max(probeCounts.xyz, 1.0) + 0.5);
    const float3 extent = probeBoundsMax.xyz - probeBoundsMin.xyz;
    const float3 normalized = float3(
        extent.x > 0.0 ? (worldPosition.x - probeBoundsMin.x) / extent.x : 0.0,
        extent.y > 0.0 ? (worldPosition.y - probeBoundsMin.y) / extent.y : 0.0,
        extent.z > 0.0 ? (worldPosition.z - probeBoundsMin.z) / extent.z : 0.0);
    const float3 coordinate = saturate(normalized) * float3(
        counts.x > 1u ? float(counts.x - 1u) : 0.0,
        counts.y > 1u ? float(counts.y - 1u) : 0.0,
        counts.z > 1u ? float(counts.z - 1u) : 0.0);
    const uint3 low = uint3(floor(coordinate));
    const uint3 high = min(low + uint3(1u, 1u, 1u), counts - uint3(1u, 1u, 1u));
    const float3 fraction = coordinate - float3(low);
    const ShIrradianceBasis basis = shIrradianceBasis(
        dot(normal, normal) > 1e-8 ? normalize(normal) : float3(0.0, 1.0, 0.0));
    const float3 c00 = lerp(probeShIrradiance(probeIndex(low.x, low.y, low.z, counts.x, counts.y), basis),
        probeShIrradiance(probeIndex(high.x, low.y, low.z, counts.x, counts.y), basis), fraction.x);
    const float3 c10 = lerp(probeShIrradiance(probeIndex(low.x, high.y, low.z, counts.x, counts.y), basis),
        probeShIrradiance(probeIndex(high.x, high.y, low.z, counts.x, counts.y), basis), fraction.x);
    const float3 c01 = lerp(probeShIrradiance(probeIndex(low.x, low.y, high.z, counts.x, counts.y), basis),
        probeShIrradiance(probeIndex(high.x, low.y, high.z, counts.x, counts.y), basis), fraction.x);
    const float3 c11 = lerp(probeShIrradiance(probeIndex(low.x, high.y, high.z, counts.x, counts.y), basis),
        probeShIrradiance(probeIndex(high.x, high.y, high.z, counts.x, counts.y), basis), fraction.x);
    const float3 y0 = lerp(c00, c10, fraction.y);
    const float3 y1 = lerp(c01, c11, fraction.y);
    return max(lerp(y0, y1, fraction.z), 0.0);
}

#if defined(LOTTE_LAMBERT_OPAQUE_EARLYZ)
[earlydepthstencil]
#endif
FragmentOutput main(VsOutput input) {
    // SPOM parallax-occlusion march: the CPU reference is
    // `Lotte::Material::parallaxOcclusion`; the height map is slot 5 and surface.w carries
    // the height scale. The four extras are material options in `materialSurface.parallax`:
    // silhouette clipping, curved-surface horizon clipping, light-side self-shadowing, and a
    // marched hit depth written through SV_Depth. A zero height leaves the base UV untouched.
    const uint shaderFlagBits = uint(max(materialSurface.surface.z, 0.0) + 0.5);
    const bool flagsPopulated = (shaderFlagBits & 1024u) != 0u;
    const bool hasUvTransform = !flagsPopulated || (shaderFlagBits & 256u) != 0u;
    const bool hasNormalMapFlag = !flagsPopulated || (shaderFlagBits & 8u) != 0u;
    float2 surfaceUv = input.uv;
    const float3 n = normalize(input.normal);
    float3 tangent = float3(1.0, 0.0, 0.0);
    float3 bitangent = float3(0.0, 1.0, 0.0);
    bool tangentBuilt = false;
    float parallaxOcclusionFactor = 1.0;
    float fragmentDepth = input.position.z;
#if !defined(LOTTE_LAMBERT_OPAQUE_EARLYZ)
    const float heightScale = materialSurface.surface.w;
    if (heightScale > 0.0) {
        buildTangentFrame(n, input.tangent, input.worldPosition, input.uv, tangent, bitangent);
        tangentBuilt = true;
        const bool silhouetteClip = materialSurface.parallax.x > 0.5;
        const bool curvedHorizon = materialSurface.parallax.y > 0.5;
        const float selfShadowStrength = saturate(materialSurface.parallax.z);
        const uint parallaxSteps = clamp(uint(materialSurface.parallax.w + 0.5), 1u, 64u);
        const float3 parallaxWorldView = normalize(cameraPosition.xyz - input.worldPosition);
        const float3 parallaxTangentView = float3(dot(parallaxWorldView, tangent),
            dot(parallaxWorldView, bitangent), dot(parallaxWorldView, n));
        const float3 parallaxWorldLight = normalize(lightDirection.xyz);
        const float3 parallaxTangentLight = float3(dot(parallaxWorldLight, tangent),
            dot(parallaxWorldLight, bitangent), dot(parallaxWorldLight, n));
        float height = sampleParallaxHeight(input.uv, input.uv1);
        if (height > 0.0) {
            const float viewDepth = max(parallaxTangentView.z, 0.1);
            const float2 slope = parallaxTangentView.xy / viewDepth;
            float2 shifted = input.uv + slope * (height * heightScale);
            bool parallaxClipped = false;
            [loop] for (uint step = 0u; step < parallaxSteps; ++step) {
                float sampled = sampleParallaxHeight(shifted, input.uv1);
                if (curvedHorizon) {
                    const float2 delta = shifted - input.uv;
                    sampled -= 0.5 * (materialSurface.curvature.x * delta.x * delta.x
                        + materialSurface.curvature.y * delta.y * delta.y);
                    if (sampled < 0.0) {
                        parallaxClipped = true;
                        break;
                    }
                }
                sampled = saturate(sampled);
                const float next = lerp(height, sampled, 0.5);
                const float2 nextUv = input.uv + slope * (next * heightScale);
                const bool converged = abs(next - height) <= 1e-4
                    && length(nextUv - shifted) <= 1e-4;
                height = next;
                shifted = nextUv;
                if (converged) {
                    break;
                }
            }
            const bool outside = shifted.x < 0.0 || shifted.x > 1.0
                || shifted.y < 0.0 || shifted.y > 1.0;
            if (outside && silhouetteClip) {
                parallaxClipped = true;
            }
            if (parallaxClipped) {
                discard;
            }
            surfaceUv = clamp(shifted, float2(0.0, 0.0), float2(1.0, 1.0));
            if (selfShadowStrength > 0.0) {
                float3 light = parallaxTangentLight;
                if (length(light) <= 1e-6) {
                    light = float3(0.0, 0.0, 1.0);
                }
                light = normalize(light);
                const float2 lightSlope = light.xy / max(light.z, 0.1);
                const uint shadowSteps = min(parallaxSteps, 8u);
                float occluded = 0.0;
                for (uint step = 1u; step <= shadowSteps; ++step) {
                    const float t = float(step) / float(shadowSteps);
                    const float2 sampleUv = clamp(
                        shifted + lightSlope * (t * heightScale),
                        float2(0.0, 0.0), float2(1.0, 1.0));
                    float sampleHeight = sampleParallaxHeight(sampleUv, input.uv1);
                    bool horizonClip = false;
                    if (curvedHorizon) {
                        const float2 delta = sampleUv - input.uv;
                        sampleHeight -= 0.5 * (materialSurface.curvature.x * delta.x * delta.x
                            + materialSurface.curvature.y * delta.y * delta.y);
                        horizonClip = sampleHeight < 0.0;
                    }
                    if (!horizonClip && saturate(sampleHeight) > height + t * 0.25) {
                        occluded = max(occluded, t);
                    }
                }
                parallaxOcclusionFactor = clamp(
                    1.0 - occluded * selfShadowStrength, 0.0, 1.0);
            }
            // The marched depth answer: offset the raster depth by the projected displacement
            // along the geometric normal; subtracting the base clip depth keeps the delta
            // independent of the backend's clip-Z convention.
            const float4 baseClip = mul(viewProjection, float4(input.worldPosition, 1.0));
            const float4 hitClip = mul(viewProjection,
                float4(input.worldPosition + n * (height * heightScale), 1.0));
            if (abs(baseClip.w) > 1e-6 && abs(hitClip.w) > 1e-6) {
                const float baseDepth = baseClip.z / baseClip.w;
                const float hitDepth = hitClip.z / hitClip.w;
                fragmentDepth = clamp(input.position.z + (hitDepth - baseDepth), 0.0, 1.0);
            }
        }
    }
#endif
    const float4 baseSample = baseColourTexture.Sample(baseColourSampler,
        uvForFast(0u, surfaceUv, input.uv1, hasUvTransform));
    const float3 baseAlbedo = srgbToLinear(baseSample.rgb);
    float3 albedo = saturate(surface.baseColour.rgb * baseAlbedo * input.colour.rgb);
    // Detail layer: `albedo * mix(1, max(sample, 0), strength)` - the CPU reference is
    // `Lotte::Material::blendDetail`, and the UVs are the slot-19 transform times the scale
    // (`detailUv`). The sample is a linear multiplier, never sRGB-decoded; strength 0 skips it
    // and the white fallback changes nothing, so a material without a detail map is untouched.
    // The detail layer has ONE sampled unit (slot 30, the fragment table is full): when the
    // detail NORMAL layer is active (`detail.w` > 0) that unit holds the normal map instead and
    // the multiplier is inert, which is what the `detailNormalStrength` gate below states.
    const float detailQuality = materialSurface.detail.z;
    const float detailStrength = detailQuality >= 0.5 ? saturate(materialSurface.detail.x) : 0.0;
    const float detailNormalStrength =
        detailQuality >= 0.5 ? saturate(materialSurface.detail.w) : 0.0;
    if (detailStrength > 0.0 && !(detailNormalStrength > 0.0)) {
        const float2 detailCoordinates = uvForFast(19u, input.uv, input.uv1, hasUvTransform)
            * materialSurface.detail.y;
        const float3 detailSample = max(detailTexture.Sample(detailSampler,
            detailCoordinates).rgb, 0.0);
        albedo *= lerp(float3(1.0, 1.0, 1.0), detailSample, detailStrength);
    }
    const float macroStrength = saturate(materialSurface.macro.x);
    if (macroStrength > 0.0) {
        const float2 macroCoordinates = input.uv * materialSurface.macro.y;
        const float3 macroSample = max(macroTexture.Sample(macroSampler,
            macroCoordinates).rgb, 0.0);
        albedo *= lerp(float3(1.0, 1.0, 1.0), macroSample, macroStrength);
    }
    const float opacity = saturate(surface.baseColour.a * baseSample.a * input.colour.a);
    // Alpha test: an `AlphaTest` material writes depth and needs no order, but a rejected fragment
    // must not shade or write. `w` of surfaceParameters is the cutoff; `flags.y` enables the test.
    // The optional hashed path turns the hard cutoff into stochastic coverage above it, and the
    // cut-out coverage itself is written to the colour target's alpha: that is the coverage the
    // hardware's alpha-to-coverage reads when the material's blend state enables it
    // (`BlendState::alphaToCoverage`), and nothing else reads an opaque frame's alpha.
    float outputAlpha = opacity;
#if !defined(LOTTE_LAMBERT_OPAQUE_EARLYZ)
    if (surface.flags.y != 0) {
        const float cutoff = saturate(surface.surfaceParameters.w);
        const float coverage = saturate((opacity - cutoff) / max(1.0 - cutoff, 1e-5));
        outputAlpha = coverage;
        if (alphaTestParameters.x > 0.5) {
            // `z > 0.5` picks the object-space, two-scale lattice hash - the stipple that needs
            // no temporal history, with `w` as its cell size; otherwise the screen-space,
            // per-frame interleaved-gradient noise the TAA resolve converges.
            const float noise = alphaTestParameters.z > 0.5
                ? procObjectSpaceNoise(input.objectPosition, alphaTestParameters.w)
                : procInterleavedGradientNoise(input.position.xy,
                    uint(alphaTestParameters.y + 0.5));
            if (coverage <= 0.0 || noise >= coverage) {
                discard;
            }
        } else if (opacity < surface.surfaceParameters.w) {
            discard;
        }
    }
#endif
    float metallic = saturate(surface.surfaceParameters.x);
    float roughness = saturate(surface.surfaceParameters.y);
    if (!flagsPopulated || (shaderFlagBits & 128u) != 0u) {
        const float4 metallicRoughness = metallicRoughnessTexture.Sample(metallicRoughnessSampler,
            uvForFast(1u, input.uv, input.uv1, hasUvTransform));
        metallic = saturate(surface.surfaceParameters.x * metallicRoughness.b);
        roughness = saturate(surface.surfaceParameters.y * metallicRoughness.g);
    }
    const float normalScale = surface.surfaceParameters.z;
    float occlusion = 1.0;
    if (surface.flags.z != 0u) {
        occlusion = occlusionTexture.Sample(occlusionSampler,
            uvForFast(3u, input.uv, input.uv1, hasUvTransform)).r;
    }
    // The emissive unit contract (`Material/LteMaterialModel.hpp`, `EmissiveReferenceNits`): the
    // authored `emissiveFactor * emissiveStrength` is in reference whites of 100 nits, so an
    // authored white 1.0 is a 100-nit emitter - 555x middle grey, above the bright-pass
    // threshold at exposure 1 - instead of a wash that only lightens a lit surface.
    float3 emissive = float3(0.0, 0.0, 0.0);
    if (surface.emissive.a > 0.0 && any(surface.emissive.rgb > 0.0)) {
        emissive = surface.emissive.rgb * (surface.emissive.a * 100.0) *
            srgbToLinear(emissiveTexture.Sample(emissiveSampler,
                uvForFast(4u, input.uv, input.uv1, hasUvTransform)).rgb);
    }

    if (surface.flags.x != 0) {
        // KHR_materials_unlit: bypass the lighting entirely, which keeps its own colour in a scene
        // that has no light at all.
        return makeOutput(albedo + emissive, float3(0.0, 0.0, 0.0), normalize(input.normal),
                          surface.flags.w, outputAlpha, float4(0.0, 1.5, 0.0, 0.0),
                          float4(1.0, 1.0, 1.0, 0.0), fragmentDepth,
                          saturate(surface.surfaceParameters.y), 0.0);
    }

    // Named material surface slots: each extension map is guarded by its uniform factor so
    // materials without that lobe skip the texture fetch and trig math completely (coherent
    // warp-wide branch over `materialSurface`).
    float clearcoatFactor = 0.0;
    float clearcoatRoughness = 0.0;
    float3 clearcoatNormalSample = float3(0.0, 0.0, 1.0);
    if (materialSurface.clearcoat.x > 0.0) {
        clearcoatFactor = saturate(materialSurface.clearcoat.x *
            clearcoatTexture.Sample(clearcoatSampler,
                uvForFast(6u, input.uv, input.uv1, hasUvTransform)).r);
        clearcoatRoughness = saturate(materialSurface.clearcoat.y *
            clearcoatRoughnessTexture.Sample(clearcoatSampler,
                uvForFast(7u, input.uv, input.uv1, hasUvTransform)).g);
        const float3 clearcoatNormalEncoded =
            clearcoatNormalTexture.Sample(clearcoatSampler,
                uvForFast(8u, input.uv, input.uv1, hasUvTransform)).xyz * 2.0 - 1.0;
        clearcoatNormalSample =
            dot(clearcoatNormalEncoded, clearcoatNormalEncoded) < 1e-8
            ? float3(0.0, 0.0, 1.0) : clearcoatNormalEncoded;
    }
    float3 sheenColour = float3(0.0, 0.0, 0.0);
    float sheenRoughness = 0.0;
    if (any(materialSurface.sheen.rgb > 0.0)) {
        sheenColour = srgbToLinear(
            sheenColourTexture.Sample(sheenSampler,
                uvForFast(9u, input.uv, input.uv1, hasUvTransform)).rgb)
            * materialSurface.sheen.rgb;
        sheenRoughness = saturate(materialSurface.sheen.a *
            sheenRoughnessTexture.Sample(sheenSampler,
                uvForFast(10u, input.uv, input.uv1, hasUvTransform)).a);
    }
    float transmissionFactor = 0.0;
    if (materialSurface.transmission.x > 0.0) {
        transmissionFactor = saturate(materialSurface.transmission.x *
            transmissionTexture.Sample(transmissionSampler,
                uvForFast(11u, input.uv, input.uv1, hasUvTransform)).r);
    }
    float volumeThickness = 0.0;
    if (materialSurface.transmission.y > 0.0) {
        volumeThickness = max(materialSurface.transmission.y *
            thicknessTexture.Sample(transmissionSampler,
                uvForFast(12u, input.uv, input.uv1, hasUvTransform)).g, 0.0);
    }
    float iridescenceFactor = 0.0;
    float iridescenceThickness = materialSurface.iridescence.y;
    if (materialSurface.transmission.w > 0.0) {
        iridescenceFactor = saturate(materialSurface.transmission.w *
            iridescenceTexture.Sample(iridescenceSampler,
                uvForFast(13u, input.uv, input.uv1, hasUvTransform)).r);
        iridescenceThickness = lerp(materialSurface.iridescence.y, materialSurface.iridescence.z,
            saturate(iridescenceThicknessTexture.Sample(iridescenceSampler,
                uvForFast(14u, input.uv, input.uv1, hasUvTransform)).g));
    }
    float anisotropyStrength = 0.0;
    float anisotropyRotation = materialSurface.anisotropy.y;
    if (materialSurface.anisotropy.x > 0.0) {
        const float3 anisoSample = anisotropyTexture.Sample(anisotropySampler,
            uvForFast(15u, input.uv, input.uv1, hasUvTransform)).rgb;
        anisotropyStrength = saturate(materialSurface.anisotropy.x * anisoSample.b);
        const float2 anisotropyDirection = anisoSample.rg * 2.0 - 1.0;
        anisotropyRotation +=
            (dot(anisotropyDirection, anisotropyDirection) > 1e-8
            ? atan2(anisotropyDirection.y, anisotropyDirection.x) : 0.0);
    }
    float specularFactor = saturate(materialSurface.specular.x);
    if (!flagsPopulated || (shaderFlagBits & 32u) != 0u) {
        specularFactor = saturate(materialSurface.specular.x *
            specularTexture.Sample(specularSampler,
                uvForFast(16u, input.uv, input.uv1, hasUvTransform)).a);
    }
    float3 specularColour = float3(materialSurface.specular.y, materialSurface.specular.z,
                                   materialSurface.specular.w);
    if (!flagsPopulated || (shaderFlagBits & 64u) != 0u) {
        specularColour = srgbToLinear(
            specularColourTexture.Sample(specularSampler,
                uvForFast(17u, input.uv, input.uv1, hasUvTransform)).rgb) * specularColour;
    }
    const float scatterStrength = saturate(materialSurface.scatter.a);
    float3 multiscatterColour = float3(0.0, 0.0, 0.0);
    if (scatterStrength > 0.0 && transmissionFactor > 0.0) {
        multiscatterColour = srgbToLinear(
            multiscatterColourTexture.Sample(anisotropySampler,
                uvForFast(18u, input.uv, input.uv1, hasUvTransform)).rgb) *
            materialSurface.scatter.rgb;
    }
    albedo *= (1.0 - transmissionFactor);

    const bool needsTangentFrame = hasNormalMapFlag || detailNormalStrength > 0.0
        || anisotropyStrength > 0.0 || clearcoatFactor > 0.0;
    if (!tangentBuilt && needsTangentFrame) {
        buildTangentFrame(n, input.tangent, input.worldPosition, input.uv, tangent, bitangent);
        tangentBuilt = true;
    }

    // The shading normal: the geometric normal tilted by a tangent-space sample. The tangent
    // frame was built lazily above (or before parallax) so materials without normal/anisotropy/
    // clearcoat skip `ddx`/`ddy` completely.
    float3 shadingN = n;
    if (hasNormalMapFlag || detailNormalStrength > 0.0) {
        float3 sampledNormal = float3(0.0, 0.0, 1.0);
        if (hasNormalMapFlag) {
            const float3 sampledNormalRaw = normalTexture.Sample(normalSampler,
                uvForFast(2u, input.uv, input.uv1, hasUvTransform)).xyz * 2.0 - 1.0;
            sampledNormal = dot(sampledNormalRaw, sampledNormalRaw) < 1e-8
                ? float3(0.0, 0.0, 1.0) : sampledNormalRaw;
        }
        // The detail normal layer (§5.1): the detail unit (30) holds the tiling normal map when
        // `detail.w` > 0, blended into the base sample by `blendDetailNormal` (`Material::
        // blendDetailNormal`) - RNM when `surface.z` bit 2 is set, the cheap UDN blend otherwise.
        if (detailNormalStrength > 0.0) {
            const float2 detailNormalCoordinates = uvForFast(19u, input.uv, input.uv1, hasUvTransform)
                * materialSurface.detail.y;
            const float3 rawDetailNormal = detailTexture.Sample(detailSampler,
                detailNormalCoordinates).xyz * 2.0 - 1.0;
            const float3 detailNormal = dot(rawDetailNormal, rawDetailNormal) > 1e-8
                ? rawDetailNormal : float3(0.0, 0.0, 1.0);
            const bool detailNormalReoriented = (shaderFlagBits & 4u) != 0u;
            sampledNormal = blendDetailNormal(sampledNormal, detailNormal, detailNormalReoriented,
                detailNormalStrength);
        }
        const float2 tilt = sampledNormal.xy * normalScale;
        shadingN = normalize(tangent * tilt.x + bitangent * tilt.y + n * sampledNormal.z);
    }

    const float3 l = normalize(lightDirection.xyz);
    const float3 v = normalize(cameraPosition.xyz - input.worldPosition);
    const float3 h = normalize(v + l);

    const float nDotL = saturate(dot(shadingN, l));
    const float nDotV = saturate(dot(shadingN, v));
    const float nDotH = saturate(dot(shadingN, h));
    const float vDotH = saturate(dot(v, h));
    const float alpha = ggxAlpha(roughness);
    const float safeIor = max(materialSurface.surface.x, 1.0);
    const float iorRatio = (safeIor - 1.0) / (safeIor + 1.0);
    const float baseDielectricF0 = iorRatio * iorRatio;
    const float3 specularDielectric = min(baseDielectricF0 * specularFactor, 1.0) * specularColour;
    const float3 baseF0 = lerp(specularDielectric, albedo, metallic);
    // Thin-film interference tints the final F0, including a conductor's. The dielectric floor
    // keeps a black metal from swallowing the film tint entirely.
    float3 f0 = baseF0;
    if (iridescenceFactor > 0.0) {
        const float3 thinFilm = lerp(float3(1.0, 1.0, 1.0),
            thinFilmTint(iridescenceThickness, materialSurface.iridescence.x), iridescenceFactor);
        const float3 filmFloor = lerp(float3(baseDielectricF0, baseDielectricF0, baseDielectricF0),
            float3(0.35, 0.35, 0.35), saturate(metallic));
        const float3 iridescentF0 = min(max(baseF0, filmFloor) * thinFilm,
            float3(1.0, 1.0, 1.0));
        f0 = lerp(baseF0, iridescentF0, iridescenceFactor);
    }

    // KHR_materials_anisotropy: the anisotropy direction is the direction of increased roughness.
    // at = mix(materialAlphaRoughness, 1, strength^2), ab = materialAlphaRoughness; the
    // bitangent is rebuilt as cross(N, T) after the tangent-space direction rotation.
    float3 anisoT = tangent;
    float3 anisoB = bitangent;
    float alphaT = max(alpha, 1e-4);
    const float alphaB = max(alpha, 1e-4);
    if (anisotropyStrength > 0.0) {
        const float anisoCosine = cos(anisotropyRotation);
        const float anisoSine = sin(anisotropyRotation);
        anisoT = normalize(tangent * anisoCosine + bitangent * anisoSine);
        anisoB = normalize(cross(n, anisoT));
        alphaT = max(lerp(alpha, 1.0, anisotropyStrength * anisotropyStrength), 1e-4);
    }
    // The direct term's visibility (step 4). The main-light shadow map can also attenuate the
    // ambient/IBL term by `ambient.a` (kept at zero by default so the CPU reference and the
    // `[shading]` parity rows are unchanged); a scene with a roof uses it to keep recessed walls
    // out of the sky term while their sunlit columns stay bright.
    const float visibility = ((nDotL > 0.0 || ambient.a > 0.0)
        ? shadowVisibility(input.worldPosition, nDotL, input.position.xy) : 1.0)
        * parallaxOcclusionFactor;
    const float lambert = pow(nDotL, kLambertExponent);

    // Skybox-driven IBL: the diffuse term samples a high mip of the sky cube along the normal
    // (an inexpensive irradiance approximation), and the specular term samples the reflection
    // vector at a roughness-selected mip with the split-sum BRDF fit. When no sky cube is bound
    // (`environmentParameters.x == 0`) the legacy constant-ambient fallback remains.
    float3 ambientRadiance;
    // The specular share of the ambient term, for `ambient.a` (`ssao.comp` reads it).
    float ambientSpecularShare = 0.0;
    float3 sheenAmbientLight;
    float3 scatterAmbientLight;
    // The probe grid, when bound (`probeBoundsMin.w` and `probeCounts.x`), replaces the diffuse
    // irradiance of both paths below; the sky cube's specular term is unaffected. A bound cascade
    // (`probeCounts.w > 0.5 && cascadeLadder[0].layout.x > 0`) answers that term ahead of the
    // probe grid; gating on `probeCounts.w` skips the SSBO read when no cascade is bound.
    const bool probesActive = probeBoundsMin.w > 0.5 && probeCounts.x > 0.5;
    const bool cascadeActive = probeCounts.w > 0.5 && cascadeLadder[0].layout.x > 0u;
    const bool prefilteredEnvironment = environmentParameters.x > 1.5;
    if (environmentParameters.x > 0.5) {
        uint irradianceFace = 0u;
        const float2 irradianceUv = iblCubeFaceUv(shadingN, irradianceFace);
        const float3 skyIrradiance = prefilteredEnvironment
            ? irradianceCube.SampleLevel(environmentSampler,
                float3(irradianceUv, float(irradianceFace)), 0).rgb
            : environmentCube.SampleLevel(environmentSampler, shadingN,
                environmentParameters.z).rgb;
        const float3 diffuseIrradiance = cascadeActive
            ? cascadeIrradiance(cascadeIntervals, cascadeLadder, input.worldPosition, shadingN)
            : (probesActive ? sampleProbeIrradiance(input.worldPosition, shadingN)
                : skyIrradiance);
        const float mip = roughness * environmentParameters.w;
        float3 prefiltered;
        if (anisotropyStrength > 0.001 && alphaT > alphaB + 1e-4) {
            // KHR_materials_anisotropy IBL: bend the reflection normal away from the anisotropic
            // tangent and spread samples along the high-roughness axis so the environment
            // reflection elongates instead of sampling a single isotropic PMREM direction.
            float3 bentNormal = cross(anisoB, v);
            const float bentLength = length(bentNormal);
            bentNormal = bentLength > 1e-6 ? normalize(cross(bentNormal / bentLength, anisoB))
                : shadingN;
            const float bend = pow(1.0 - anisotropyStrength * (1.0 - roughness), 4.0);
            bentNormal = normalize(lerp(bentNormal, shadingN, bend));
            float3 reflection = normalize(lerp(reflect(-v, bentNormal), bentNormal,
                roughness * roughness));
            float3 axis = anisoT - reflection * dot(anisoT, reflection);
            const float axisLength = length(axis);
            if (axisLength > 1e-4) {
                axis /= axisLength;
                // Seven Gaussian-weighted taps along the anisotropic tangent approximate the
                // elongated PMREM footprint; alpha_t sets the angular spread.
                const float spread = sqrt(max(alphaT, 0.0)) * 0.8;
                prefiltered = environmentSample( reflection, mip)
                    * 0.22;
                prefiltered += environmentSample(
                    normalize(reflection + axis * (spread * 0.5)), mip) * 0.16;
                prefiltered += environmentSample(
                    normalize(reflection - axis * (spread * 0.5)), mip) * 0.16;
                prefiltered += environmentSample(
                    normalize(reflection + axis * spread), mip) * 0.09;
                prefiltered += environmentSample(
                    normalize(reflection - axis * spread), mip) * 0.09;
                prefiltered += environmentSample(
                    normalize(reflection + axis * (spread * 1.5)), mip) * 0.04;
                prefiltered += environmentSample(
                    normalize(reflection - axis * (spread * 1.5)), mip) * 0.04;
            } else {
                prefiltered = environmentSample( reflection, mip);
            }
        } else {
            const float3 reflection = reflect(-v, shadingN);
            prefiltered = environmentSample( reflection, mip);
        }
        const float2 brdf = prefilteredEnvironment
            ? brdfLutTexture.SampleLevel(environmentSampler, float2(roughness, nDotV), 0).xy
            : integrateBrdf(nDotV, roughness);
        // Multiple-scattering compensation (§5.2): the split-sum pair is the single-scatter lobe,
        // and `brdf.x + brdf.y` is what the compensation divides by.
        const float3 specularIblScale = specularMultiscatterScale(f0, brdf);
        const float3 diffuseIbl = albedo * (1.0 - metallic) * diffuseIrradiance *
            environmentParameters.y;
        // Horizon fade (5.4): `saturate(1 + dot(R, N))^2` against the *geometric* normal, so a
        // normal map that bends the shading normal cannot make the reflection sample the
        // hemisphere the diffuse AO darkened (`Material::horizonFade`).
        const float3 specularIbl = prefiltered * (f0 * brdf.x + brdf.y) * specularIblScale *
            environmentParameters.y * horizonFade(reflect(-v, shadingN), input.normal);
        ambientRadiance = diffuseIbl + specularIbl;
        // The specular share of the indirect term: the SSAO composite needs the two parts
        // apart to apply specular occlusion to the reflection and the plain AO to the diffuse,
        // and `ambient.a` is the one channel free to say so (rgb stays their sum).
        const float diffuseLuminance = rec709Luminance(diffuseIbl);
        const float specularLuminance = rec709Luminance(specularIbl);
        ambientSpecularShare = specularLuminance /
            max(diffuseLuminance + specularLuminance, 1e-5);
        sheenAmbientLight = max(diffuseIrradiance * environmentParameters.y,
            float3(0.25, 0.25, 0.25)) * 0.35;
        scatterAmbientLight = diffuseIrradiance * environmentParameters.y;
    } else {
        const float3 constantAmbient = ambient.rgb * (0.75 + 0.35 * shadingN.y);
        const float3 diffuseIrradiance = cascadeActive
            ? cascadeIrradiance(cascadeIntervals, cascadeLadder, input.worldPosition, shadingN)
            : (probesActive ? sampleProbeIrradiance(input.worldPosition, shadingN)
                : constantAmbient);
        ambientRadiance = albedo * (1.0 - metallic) * diffuseIrradiance;
        sheenAmbientLight = max(diffuseIrradiance, float3(0.25, 0.25, 0.25)) * 0.35;
        scatterAmbientLight = diffuseIrradiance;
    }
    const float sheenRim = pow(1.0 - nDotV, 5.0) * (0.5 + 0.5 * sheenRoughness);
    ambientRadiance += sheenColour * sheenRim * sheenAmbientLight;
    const float ambientShadowStrength = saturate(ambient.a);
    if (ambientShadowStrength > 0.0) {
        ambientRadiance *= lerp(1.0, visibility, ambientShadowStrength);
    }
    // Multi-bounce AO (§5.4, `Material::multiBounceAO`): the occlusion map's scalar AO becomes a
    // coloured factor, so a cavity keeps what its own albedo bounces back into it - a red wall's
    // crevice picks up the red bounce instead of only darkening. At `occlusion == 1` (every
    // material without an occlusion map) the factor is exactly 1.
    float3 radiance = ambientRadiance * multiBounceAO(occlusion, albedo);
    const float3 ambientContribution = radiance;
    const float3 directMultiscatter = specularMultiscatterScale(f0, integrateBrdf(nDotV, roughness));
    if (nDotL > 0.0 && nDotV > 0.0) {
        float d;
        float vis;
        if (anisotropyStrength > 0.0) {
            d = distributionGgxAnisotropic(nDotH, dot(h, anisoT), dot(h, anisoB), alphaT, alphaB);
            vis = visibilitySmithGgxAnisotropic(nDotV, nDotL, dot(anisoT, v), dot(anisoB, v),
                dot(anisoT, l), dot(anisoB, l), alphaT, alphaB);
        } else {
            d = distributionGgx(nDotH, alpha);
            vis = visibilitySmithGgx(nDotV, nDotL, alpha);
        }
        const float3 f = fresnelSchlick(vDotH, f0);
        // Multiple-scattering compensation (§5.2): the single-scatter lobe loses energy at high
        // roughness, and `1 + f0 * (1/r - 1)` scales it back up (r from the fit at this N dot V).
        const float3 specular = f * (d * vis) * directMultiscatter;
        // (1 - F) is the energy split: what the specular lobe reflects is not re-emitted diffusely.
        const float3 diffuse =
            (1.0 - f) * (1.0 - metallic) * albedo * kPiInverse;
        radiance += diffuse * (lambert * visibility * lightColour.rgb) +
            specular * (nDotL * visibility * lightColour.rgb);
    }

    // Point/spot lights. Mode 2 reads the GPU compute lists; mode 1 reads the legacy RGBA8 map;
    // mode 0 keeps the bounded array as the unclustered fallback.
    uint lightCount = punctualCount.x;
    uint packedIndices[3] = { 0u, 0u, 0u };
    const bool hasClusterCell = clusterViewport.x > 0.0f && clusterViewport.y > 0.0f;
    const bool clusterBufferMode = clusterGrid.w == 2u && hasClusterCell;
    const bool clusterMapMode = clusterGrid.w == 1u && hasClusterCell;
    const bool clustered = clusterBufferMode || clusterMapMode;
    const uint capacity = max(uint(clusterViewport.z), 1u);
    uint cluster = 0u;
    if (clustered) {
        const uint2 grid = clusterGrid.xy;
        // A y-down backend's SV_Position origin is top-left while the CPU/GPU cluster grid is
        // built in clip space with y up. Flip the pixel row before selecting the cell or the
        // lists appear in the wrong vertical tile (and lights vanish when looking around).
        const float fragY = clusterViewport.w > 0.5
            ? clusterViewport.y - input.position.y : input.position.y;
        const uint2 cell = min(uint2(float2(input.position.x, fragY) / clusterViewport.xy
                                     * float2(grid)), grid - 1u);
        // The slice coordinate follows the grid's distribution (linear in unit depth or
        // logarithmic in view depth); the cluster lists were built with the same mapping.
        const float sliceCoordinate = clusterSliceCoordinate(clusterGrid, clusterSliceDepth,
                                                             saturate(input.position.z));
        const uint depthCell = min(uint(sliceCoordinate), clusterGrid.z - 1u);
        cluster = (depthCell * grid.y + cell.y) * grid.x + cell.x;
        if (clusterBufferMode) {
            lightCount = min(clusterCountBuffer[cluster], capacity);
        } else {
            const float4 packed = clusterLights.Load(int3(int(cell.x),
                int(cell.y + depthCell * grid.y), 0));
            lightCount = min(uint(round(packed.a * 255.0)), 3u);
            packedIndices[0] = uint(round(packed.r * 255.0));
            packedIndices[1] = uint(round(packed.g * 255.0));
            packedIndices[2] = uint(round(packed.b * 255.0));
        }
    }
    for (uint slot = 0; slot < lightCount; ++slot) {
        const uint index = clusterBufferMode
            ? clusterIndexBuffer[cluster * capacity + slot]
            : (clusterMapMode ? packedIndices[slot] : slot);
        if (index >= punctualCount.x) {
            continue;
        }
        const float4 positionRange = punctualPositionRange[index];
        const float4 colourIntensity = punctualColourIntensity[index];
        const float4 directionKind = punctualDirectionKind[index];
        const float4 cone = punctualCone[index];
        const float3 toLight = positionRange.xyz - input.worldPosition;
        const float distSq = dot(toLight, toLight);
        const float range = colourIntensity.w;
        if (distSq <= 1e-12 || (range > 0.0 && distSq >= range * range)) {
            continue;
        }
        const float invDistance = rsqrt(distSq);
        const float distance = distSq * invDistance;
        const float3 lightDirection = toLight * invDistance;
        const float lightNdotL = saturate(dot(shadingN, lightDirection));
        if (lightNdotL <= 0.0) {
            continue;
        }
        float attenuation = 1.0 / max(distSq, 1e-4);
        if (range > 0.0) {
            const float ratioSq = distSq / (range * range);
            const float window = 1.0 - ratioSq * ratioSq;
            attenuation *= window * window;
        }
        if (directionKind.w > 0.5) {
            const float cosine = dot(normalize(directionKind.xyz), -lightDirection);
            const float inner = cone.x;
            const float outer = cone.y;
            if (cosine <= outer) {
                continue;
            }
            if (cosine < inner) {
                const float coneT = (cosine - outer) / max(inner - outer, 1e-6);
                attenuation *= coneT * coneT * (3.0 - 2.0 * coneT);
            }
            attenuation *= spotVisibility(input.worldPosition, lightNdotL, index);
        } else {
            attenuation *= pointVisibility(input.worldPosition, positionRange.xyz,
                lightNdotL, index);
        }
        const float3 halfVector = normalize(v + lightDirection);
        const float lightNdotH = saturate(dot(shadingN, halfVector));
        const float lightVdotH = saturate(dot(v, halfVector));
        float lightDistribution;
        float lightVisibility;
        if (anisotropyStrength > 0.0) {
            lightDistribution = distributionGgxAnisotropic(lightNdotH, dot(halfVector, anisoT),
                dot(halfVector, anisoB), alphaT, alphaB);
            lightVisibility = visibilitySmithGgxAnisotropic(nDotV, lightNdotL,
                dot(anisoT, v), dot(anisoB, v), dot(anisoT, lightDirection),
                dot(anisoB, lightDirection), alphaT, alphaB);
        } else {
            lightDistribution = distributionGgx(lightNdotH, alpha);
            lightVisibility = visibilitySmithGgx(nDotV, lightNdotL, alpha);
        }
        const float3 lightFresnel = fresnelSchlick(lightVdotH, f0);
        const float3 lightSpecular = lightFresnel * (lightDistribution * lightVisibility)
            * directMultiscatter;
        const float3 lightDiffuse = (1.0 - lightFresnel) * (1.0 - metallic) * albedo *
            kPiInverse;
        const float3 intensity = colourIntensity.rgb * positionRange.w;
        const float lightLambert = pow(lightNdotL, kLambertExponent);
        radiance += lightDiffuse * (lightLambert * attenuation * intensity) +
            lightSpecular * (lightNdotL * attenuation * intensity);
    }
    // Rectangular area lights: exact diffuse solid angle plus the linearly transformed cosine
    // (LTC) specular half (`Material::areaLightLtc`, `ltc_quad.hlsl`). The table gives the
    // inverse transform and magnitude/grazing terms for `(roughness, N·V)`; `ltcEvaluateQuad`
    // clips and integrates the transformed light polygon, so the highlight widens with the
    // emitter instead of collapsing to the closest point.
    for (uint areaIndex = 0; areaIndex < areaCount.x; ++areaIndex) {
        const float4 positionWidth = areaPositionWidth[areaIndex];
        const float4 rightHeight = areaRightHeight[areaIndex];
        const float4 upValue = areaUp[areaIndex];
        const float4 colourValue = areaColour[areaIndex];
        const float3 centre = positionWidth.xyz;
        const float3 right = normalize(rightHeight.xyz);
        const float3 up = normalize(upValue.xyz);
        const float halfWidth = 0.5 * positionWidth.w;
        const float halfHeight = 0.5 * rightHeight.w;
        const float3 offset = input.worldPosition - centre;
        const float s = clamp(dot(offset, right), -halfWidth, halfWidth);
        const float t = clamp(dot(offset, up), -halfHeight, halfHeight);
        const float3 closest = centre + right * s + up * t;
        const float3 toLight = closest - input.worldPosition;
        const float areaDistance = length(toLight);
        if (areaDistance <= 1e-6) {
            continue;
        }
        const float3 areaDirection = toLight / areaDistance;
        const float areaNdotL = saturate(dot(shadingN, areaDirection));
        // Van Oosterom-Strackee solid angle of the four corners; the LTC path below also uses
        // these world-space corners.
        const float3 corners[4] = {
            centre - right * halfWidth - up * halfHeight,
            centre + right * halfWidth - up * halfHeight,
            centre + right * halfWidth + up * halfHeight,
            centre - right * halfWidth + up * halfHeight,
        };
        bool frontSide = false;
        [unroll] for (int corner = 0; corner < 4; ++corner) {
            if (dot(shadingN, corners[corner] - input.worldPosition) >= 0.0) {
                frontSide = true;
            }
        }
        if (!frontSide) {
            continue;
        }
        float solidAngle = 0.0;
        [unroll] for (int edge = 0; edge < 4; ++edge) {
            const float3 a = corners[edge] - input.worldPosition;
            const float3 b = corners[(edge + 1) % 4] - input.worldPosition;
            const float denominator = max(length(a) * length(b), 1e-6);
            solidAngle += acos(clamp(dot(a, b) / denominator, -1.0, 1.0));
        }
        solidAngle = abs(solidAngle);
        if (solidAngle <= 1e-6) {
            continue;
        }
        const float areaNdotV = saturate(dot(shadingN, v));
        float4 ltcTransform;
        float2 ltcTerms;
        ltcLookup(roughness, areaNdotV, ltcTransform, ltcTerms);
        const float ltcIntegral = ltcEvaluateQuad(shadingN, v, input.worldPosition,
            ltcTransform, corners);
        const float3 ltcFresnel = f0 * ltcTerms.x + (1.0 - f0) * ltcTerms.y;
        const float3 areaSpecular = ltcFresnel * ltcIntegral;
        const float3 areaDiffuse = (1.0 - metallic) * albedo * kPiInverse;
        radiance += (areaDiffuse * (areaNdotL * solidAngle) + areaSpecular) * colourValue.rgb;
    }
    // Material surface lobes on the main directional light, mirroring `Material::shadeMaterial`.
    // Sheen sits under clearcoat: add its direct Charlie lobe first, then attenuate the combined
    // base by the clearcoat Fresnel weight and add the coat layer.
    if (nDotL > 0.0 && dot(sheenColour, sheenColour) > 0.0) {
        const float sheenD = charlieSheen(sheenRoughness, nDotH);
        const float sheenV = sheenVisibility(nDotL, nDotV);
        radiance += sheenColour * (sheenD * sheenV * nDotL * visibility) * lightColour.rgb;
    }
    float emissionScale = 1.0;
    if (clearcoatFactor > 0.0) {
        const float2 coatTilt = clearcoatNormalSample.xy * materialSurface.clearcoat.z;
        const float3 coatN = normalize(tangent * coatTilt.x + bitangent * coatTilt.y +
            n * clearcoatNormalSample.z);
        const float coatNdotL = saturate(dot(coatN, l));
        const float coatNdotH = saturate(dot(coatN, h));
        const float coatNdotV = saturate(dot(coatN, v));
        const float coatFresnel = kDielectricF0 + (1.0 - kDielectricF0) *
            pow(1.0 - coatNdotV, 5.0);
        const float coatWeight = saturate(clearcoatFactor * coatFresnel);
        radiance *= (1.0 - coatWeight);
        emissionScale = 1.0 - coatWeight;
        if (nDotL > 0.0 && coatNdotL > 0.0) {
            const float coatAlpha = ggxAlpha(clearcoatRoughness);
            const float coatD = distributionGgx(coatNdotH, coatAlpha);
            const float coatVis = visibilitySmithGgx(coatNdotV, coatNdotL, coatAlpha);
            radiance += (coatWeight * coatD * coatVis * coatNdotL * visibility) *
                lightColour.rgb;
        }
    }
    // The refraction tier (§5.6, `RefractionMode`/`RefractionType`): `materialSurface.surface.z`
    // packs the two flags - bit 0 a thin shell, bit 1 the environment-only (cubemap) tier. The
    // cubemap tier needs a bound environment; without one the material keeps the screen-space
    // march the transmission pass records below.
    const uint shaderFlags = uint(materialSurface.surface.z + 0.5);
    const bool thinShell = (shaderFlags & 1u) != 0u;
    const bool cubemapRefraction = (shaderFlags & 2u) != 0u && environmentParameters.x > 0.5;
    if (cubemapRefraction && transmissionFactor > 0.0) {
        // Environment-only refraction: the transmitted radiance is the static sky along the
        // refracted direction - no scene geometry and no screen-space march, so the transmission
        // pass has nothing to add for this pixel (`recordTransmission` below is zero).
        const float mip = roughness * environmentParameters.w;
        float3 transmitted = environmentSample(refractionDirection(-v, shadingN, safeIor), mip);
        const float dispersionValue = max(materialSurface.surface.y, 0.0);
        if (dispersionValue > 1e-6 && !thinShell) {
            // `dispersionIor` (`Material/LteMaterialSurface.hpp`): the IORs split `20 / Abbe`. A
            // thin shell does not disperse - its two interfaces are parallel.
            const float abbe = 20.0 / dispersionValue;
            const float spread = (safeIor - 1.0) / max(abbe, 1.0);
            transmitted = float3(
                environmentSample(refractionDirection(-v, shadingN,
                    safeIor - 0.5 * spread), mip).r,
                transmitted.g,
                environmentSample(refractionDirection(-v, shadingN,
                    safeIor + 0.5 * spread), mip).b);
        }
        radiance += transmissionFactor * transmitted;
    }
    // Beer-Lambert volume absorption.
    const float attenuationDistance = materialSurface.transmission.z;
    if (volumeThickness > 0.0 && attenuationDistance > 0.0 && attenuationDistance < 1e30) {
        const float3 attenuationColour = saturate(materialSurface.attenuation.rgb);
        const float3 transmittance = pow(attenuationColour,
            float3(volumeThickness / attenuationDistance, volumeThickness / attenuationDistance,
                   volumeThickness / attenuationDistance));
        radiance *= transmittance;
    }
    if (scatterStrength > 0.0 && transmissionFactor > 0.0) {
        // Thin-surface scattered transmission: the multiscatter tint receives direct and ambient
        // light independently of the volume absorption applied above.
        const float3 scatterTint = multiscatterColour * (scatterStrength * transmissionFactor);
        radiance += scatterTint * (lightColour.rgb * (nDotL * lambert * visibility)
            + scatterAmbientLight);
    }
    // A very soft distance haze. It is deliberately weaker than a full fog model: the authored
    // Sponza is an interior, and the point is to separate receding bays, not to hide geometry.
    const float fogDistance = length(cameraPosition.xyz - input.worldPosition);
    const float fogAmount = saturate((1.0 - exp(-fogDistance * fogParameters.a)) * 0.35);
    radiance = lerp(radiance + emissive * emissionScale, fogParameters.rgb, fogAmount);
    // The SSAO pass subtracts the ambient attachment from the colour, applies AO only to this
    // part, and adds it back. Scale the ambient attachment by the fog transmittance so the sum
    // still equals the fogged scene colour.
    // The transmission pass record (§5.6): `transmissionData` is x the screen-space transmission
    // request (zero for the cubemap tier, whose radiance the block above already added), y IOR,
    // z the offset length (`refractionOffsetLength`: zero for a thin shell), a dispersion; and
    // `volumeData.a` is the attenuation distance, negative for a thin shell so the pass can tell
    // `Thin` from `Solid` while it still absorbs over the micro thickness.
    const float attenuationDistanceValue =
        materialSurface.transmission.z < 1e30 ? materialSurface.transmission.z : 0.0;
    const bool absorbsVolume = volumeThickness > 0.0 && attenuationDistanceValue > 0.0;
    const float recordTransmission = cubemapRefraction ? 0.0 : transmissionFactor;
    const float recordThickness = thinShell && !absorbsVolume ? 0.0 : volumeThickness;
    const float recordDistance = thinShell && absorbsVolume
        ? -attenuationDistanceValue : attenuationDistanceValue;
    float4 transmissionInfo = float4(recordTransmission, max(safeIor, 1.0),
        recordThickness, max(materialSurface.surface.y, 0.0));
    const bool ssdActive = !flagsPopulated || (shaderFlagBits & 512u) != 0u;
    if (recordTransmission <= 0.0 && ssdActive) {
        // Non-transmissive pixels repurpose `surfaceData.zw` to gate Screen Space Displacement:
        // z carries a normalized height in [0, 1] and w carries eligibility weight (0 = untouched).
        const bool hasNormalMap = (shaderFlagBits & 8u) != 0u || detailNormalStrength > 0.0;
        const bool hasHeightMap = (shaderFlagBits & 16u) != 0u || materialSurface.surface.w > 0.0;
        float ssdHeight = 0.0;
        float ssdWeight = 0.0;
        if (hasHeightMap) {
            ssdHeight = sampleParallaxHeight(surfaceUv, input.uv1);
            ssdWeight = 1.0;
        } else if (hasNormalMap) {
            const float3 bumpTilt = shadingN - n;
            const float3 dpdx = ddx(input.worldPosition);
            const float3 dpdy = ddy(input.worldPosition);
            const float dxLen = length(dpdx);
            const float dyLen = length(dpdy);
            float bumpCurv = 0.0;
            if (dxLen > 1e-5) {
                bumpCurv += dot(ddx(bumpTilt), dpdx / dxLen);
            }
            if (dyLen > 1e-5) {
                bumpCurv += dot(ddy(bumpTilt), dpdy / dyLen);
            }
            const float aoOffset = surface.flags.z > 0.0 ? (occlusion - 0.5) * 0.6 : 0.0;
            ssdHeight = saturate(0.5 + aoOffset + clamp(bumpCurv * 0.45, -0.45, 0.45));
            ssdWeight = 0.65;
        }
        transmissionInfo = float4(0.0, max(safeIor, 1.0), ssdHeight, ssdWeight);
    } else if (recordTransmission <= 0.0) {
        transmissionInfo = float4(0.0, max(safeIor, 1.0), 0.0, 0.0);
    }
    const float4 volumeInfo = float4(saturate(materialSurface.attenuation.rgb), recordDistance);
    FragmentOutput result = makeOutput(radiance, ambientContribution * (1.0 - fogAmount), n,
                      surface.flags.w, outputAlpha, transmissionInfo, volumeInfo, fragmentDepth,
                      roughness, ambientSpecularShare);
    if (materialSurface.portal.x > 0.5) {
        const float2 screenUv = input.position.xy * materialSurface.portal.yz;
        // Portal is an internal screen-space target: clamp/linear environment sampler.
        result.colour = float4(portalTexture.Sample(environmentSampler, screenUv).rgb, outputAlpha);
    }
    return result;
}

