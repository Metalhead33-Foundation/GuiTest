// Shared WBOIT emit stage: the frame/surface blocks, the weight formula and the one-sun shading
// of a transparent fragment.
//
// Included by `wboit_accumulate.frag.hlsl` and `wboit_revealage.frag.hlsl`; both use
// `lambert.vert` as their vertex stage, so the `VsOutput` locations below are that module's, not
// a private copy. The weight is `Material::weightedBlendedWeight` (`Lotte/Material/
// LteTransparency.hpp`) transcription for transcription, with the same four constants
// (`kWboitWeightScale`/`Epsilon`/`Floor`/`Ceiling`), which `[transparency][wboit][shader]` pins
// against the cross-compiled GLSL. The lighting is `pbr_shading.hlsl`'s `shadeDirectionalPbr` -
// the same one-sun core `shell.frag` and `grass.frag` use - over the base-colour and
// metallic-roughness maps, so the emit stage has no second GGX implementation.
#ifndef LOTTE_WBOIT_COMMON_HLSL
#define LOTTE_WBOIT_COMMON_HLSL

#include "frame_constants.hlsl"
#include "pbr_shading.hlsl"
#include "procedural_noise.hlsl"

// `Material::SurfaceConstants`, member for member (64 bytes): base-colour factor (rgb) and
// opacity (a), flags, surface parameters (x metallic, y roughness, z normal scale, w alpha cutoff)
// and emissive (rgb + strength).
struct SurfaceConstants {
    float4 baseColour;
    uint4 flags;
    float4 surfaceParameters;
    float4 emissive;
};
[[vk::binding(1, 2)]] cbuffer Surface : register(b1) { SurfaceConstants surface; };

// `WboitPass::EmitInfo`, member for member (16 bytes): x layer count, y the layer this pass
// writes, z the frame seed the stochastic selection reads, w reserved.
[[vk::binding(2, 2)]] cbuffer WboitEmit : register(b2) {
    float4 wboitLayerInfo;
};

[[vk::binding(0, 0)]] Texture2D<float4> baseColourTexture : register(t0);
[[vk::binding(1, 0)]] Texture2D<float4> metallicRoughnessTexture : register(t1);
[[vk::binding(0, 1)]] SamplerState wboitSampler : register(s0);

// `lambert.vert.hlsl`'s output, location for location.
struct VsOutput {
    float4 position : SV_Position;
    [[vk::location(0)]] float3 normal : NORMAL;
    [[vk::location(1)]] float4 colour : COLOR0;
    [[vk::location(2)]] float3 worldPosition : TEXCOORD2;
    [[vk::location(3)]] float2 uv : TEXCOORD0;
    [[vk::location(4)]] float4 tangent : TANGENT;
    [[vk::location(5)]] float2 uv1 : TEXCOORD1;
};

// `Material::kWboitWeightScale`/`Epsilon`/`Floor`/`Ceiling` (`LteTransparency.hpp`).
static const float kWboitWeightScale = 10.0;
static const float kWboitWeightEpsilon = 1e-5;
static const float kWboitWeightFloor = 1e-2;
static const float kWboitWeightCeiling = 3e3;

// `Material::weightedBlendedWeight`: the depth-shaped weight without the coverage factor.
float wboitWeight(float distance) {
    const float d = max(distance, 0.0);
    const float shaped = kWboitWeightScale / (kWboitWeightEpsilon + d * d * d);
    return clamp(shaped, kWboitWeightFloor, kWboitWeightCeiling);
}

// `Material::wboitLayerIndex`: the stochastic layer for a fragment. Drawn from the same
// interleaved-gradient noise hashed alpha uses, so the expected selection is uniform and the
// temporal resolve sees the same kind of pattern; one layer leaves the index at zero.
uint wboitLayerFor(float2 screenPosition, float layerCount, float frameSeed) {
    if (!(layerCount > 1.0)) {
        return 0u;
    }
    const float noise = procInterleavedGradientNoise(screenPosition,
        uint(max(frameSeed, 0.0) + 0.5));
    return min(uint(noise * layerCount), uint(layerCount) - 1u);
}

// True when this fragment belongs to the layer the current emit pass writes.
bool wboitAcceptsLayer(float2 screenPosition) {
    const float layerCount = wboitLayerInfo.x;
    if (!(layerCount > 1.0)) {
        return true;
    }
    return wboitLayerFor(screenPosition, layerCount, wboitLayerInfo.z)
        == uint(max(wboitLayerInfo.y, 0.0) + 0.5);
}

struct WboitFragment {
    float3 radiance;
    float coverage;
};

// One transparent fragment: `MaterialDescription`'s base-colour product and a one-sun PBR shade.
// The alpha cut-out flag reuses the forward shader's `AlphaTestFlag`, so a material that carries
// it still clips rather than contributing a zero-coverage sum.
WboitFragment wboitShade(VsOutput input) {
    const float4 baseSample = baseColourTexture.Sample(wboitSampler, input.uv);
    const float3 albedo = saturate(surface.baseColour.rgb * srgbToLinear(baseSample.rgb)
        * input.colour.rgb);
    const float coverage = saturate(surface.baseColour.a * baseSample.a * input.colour.a);
    const float4 metallicRoughness = metallicRoughnessTexture.Sample(wboitSampler, input.uv);
    const float metallic = saturate(surface.surfaceParameters.x * metallicRoughness.b);
    const float roughness = saturate(surface.surfaceParameters.y * metallicRoughness.g);
    const float3 emissive = surface.emissive.rgb * surface.emissive.a;
    float3 radiance;
    if (surface.flags.x != 0) {
        radiance = albedo + emissive;
    } else {
        radiance = shadeDirectionalPbr(albedo, metallic, roughness, input.normal,
            cameraPosition.xyz - input.worldPosition, lightDirection.xyz, lightColour.rgb,
            ambient.rgb, 1.0) + emissive;
    }
    WboitFragment result;
    result.radiance = radiance;
    result.coverage = coverage;
    return result;
}

#endif // LOTTE_WBOIT_COMMON_HLSL
