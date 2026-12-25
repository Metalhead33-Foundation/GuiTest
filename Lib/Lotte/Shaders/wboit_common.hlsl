// Shared WBOIT emit stage: the frame/surface blocks, the weight formula and the one-sun shading
// of a transparent fragment.
//
// Included by `wboit_accumulate.frag.hlsl` (single layer, two outputs) and
// `wboit_accumulate_layered.frag.hlsl` (layered, three outputs); both use `lambert.vert` as their
// vertex stage, so the `VsOutput` locations below are that module's, not a private copy. The
// weight is `Material::weightedBlendedWeight` (`Lotte/Material/LteTransparency.hpp`)
// transcription for transcription, normalised over the view-depth range the pass uploads in
// `WboitEmit` and fed the view-space depth `wboitViewDepth`; `[transparency][wboit][shader]`
// pins the constants against the cross-compiled GLSL. The lighting is `pbr_shading.hlsl`'s
// `shadeDirectionalPbr` - the same one-sun core `shell.frag` and `grass.frag` use - over the
// base-colour and metallic-roughness maps, so the emit stage has no second GGX implementation.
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

// `WboitPass::EmitInfo`, member for member (48 bytes): x layer count, y the layer this pass
// writes, z the frame seed the stochastic selection reads, w reserved; x/y of the second row the
// near and far planes the depth weight is normalised over; xyz of the third the unit camera
// forward the view-space depth projects onto.
[[vk::binding(2, 2)]] cbuffer WboitEmit : register(b2) {
    float4 wboitLayerInfo;
    float4 wboitWeightRange; // x near plane, y far plane
    float4 wboitViewDirection; // xyz unit camera forward, w reserved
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

// `Material::kWboitWeightScale`/`Epsilon`/`Floor`/`Ceiling`/`FloorSpan` (`LteTransparency.hpp`).
static const float kWboitWeightScale = 10.0;
static const float kWboitWeightEpsilon = 1e-5;
static const float kWboitWeightFloor = 1e-2;
static const float kWboitWeightCeiling = 3e3;
static const float kWboitWeightFloorSpan = 10.0;

// `Material::weightedBlendedWeight`: the depth-shaped weight without the coverage factor,
// normalised over `wboitWeightRange` (x near plane, y far plane) so the floor lands on the far
// plane instead of at a fixed ten world units. `viewDepth` is the view-space depth, not the
// Euclidean distance to the eye.
float wboitWeight(float viewDepth) {
    const float span = max(wboitWeightRange.y - wboitWeightRange.x, 1e-4);
    const float t = max(viewDepth - wboitWeightRange.x, 0.0) / span;
    const float d = kWboitWeightFloorSpan * t;
    const float shaped = kWboitWeightScale / (kWboitWeightEpsilon + d * d * d);
    return clamp(shaped, kWboitWeightFloor, kWboitWeightCeiling);
}

// The view-space depth of a fragment: its axial distance along the camera forward. The direction
// is a unit vector uploaded by the pass, so this needs no view matrix and no divide, and an
// orthographic camera reads the same depth a perspective one does.
float wboitViewDepth(float3 worldPosition) {
    return dot(cameraPosition.xyz - worldPosition, wboitViewDirection.xyz);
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
    float weightSum; // coverage * weight: what the accumulation premultiplies and the weight target sums
    float depth;     // view-space depth: the distance the layered moment stores
};

// One transparent fragment: `MaterialDescription`'s base-colour product, a one-sun PBR shade, the
// alpha cut-out and the stochastic layer discard. Returns false when the fragment is rejected
// (zero coverage, below the cut-out, or in another layer's pass) so the caller only has to
// `discard`.
bool wboitShade(VsOutput input, out WboitFragment fragment) {
    const float4 baseSample = baseColourTexture.Sample(wboitSampler, input.uv);
    const float3 albedo = saturate(surface.baseColour.rgb * srgbToLinear(baseSample.rgb)
        * input.colour.rgb);
    const float coverage = saturate(surface.baseColour.a * baseSample.a * input.colour.a);
    fragment.radiance = float3(0.0, 0.0, 0.0);
    fragment.coverage = coverage;
    fragment.weightSum = 0.0;
    fragment.depth = 0.0;
    if (!(coverage > 0.0)) {
        return false;
    }
    // The alpha cut-out contract of `SurfaceConstants::passesAlphaTest` (flags.y, cutoff in w).
    if (surface.flags.y != 0 && coverage < surface.surfaceParameters.w) {
        return false;
    }
    if (!wboitAcceptsLayer(input.position.xy)) {
        return false;
    }
    const float4 metallicRoughness = metallicRoughnessTexture.Sample(wboitSampler, input.uv);
    const float metallic = saturate(surface.surfaceParameters.x * metallicRoughness.b);
    const float roughness = saturate(surface.surfaceParameters.y * metallicRoughness.g);
    // The emissive unit contract (`Material/LteMaterialModel.hpp`, `EmissiveReferenceNits`):
    // the authored factor and strength are in reference whites of 100 nits, the same rule
    // `lambert.frag.hlsl` applies on the opaque path.
    const float3 emissive = surface.emissive.rgb * (surface.emissive.a * 100.0);
    float3 radiance;
    if (surface.flags.x != 0) {
        radiance = albedo + emissive;
    } else {
        radiance = shadeDirectionalPbr(albedo, metallic, roughness, input.normal,
            cameraPosition.xyz - input.worldPosition, lightDirection.xyz, lightColour.rgb,
            ambient.rgb, 1.0) + emissive;
    }
    const float depth = wboitViewDepth(input.worldPosition);
    const float weight = coverage * wboitWeight(depth);
    fragment.radiance = radiance;
    fragment.weightSum = coverage * weight;
    fragment.depth = depth;
    return true;
}

#endif // LOTTE_WBOIT_COMMON_HLSL
