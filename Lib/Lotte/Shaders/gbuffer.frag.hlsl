// Tier-5 Clustered Deferred G-buffer fragment stage (`docs/SDK_ROADMAP.md` §7).
//
// Pairs directly with `lambert.vert.hlsl`: packs linear PBR surface attributes into four
// MRT attachments so `deferred_lighting.comp.hlsl` evaluates directional + clustered
// punctual lighting without hitting the forward pass's 32-texture / 16-sampler ceiling.
//
// Attachment layout:
//   SV_Target0 (RGBA8U) : albedo.rgb, metallic
//   SV_Target1 (RGBA16F): shadingNormal.rgb * 0.5 + 0.5, roughness
//   SV_Target2 (RGBA16F): emissive.rgb, ambientOcclusion
//   SV_Target3 (RGBA16F): uv.xy, flags (bit 0 = unlit), 0
#include "pbr_shading.hlsl"

[[vk::binding(1, 0)]] Texture2D<float4> baseColourMap : register(t1);
[[vk::binding(2, 0)]] Texture2D<float4> metallicRoughnessMap : register(t2);
[[vk::binding(3, 0)]] Texture2D<float4> normalMap : register(t3);
[[vk::binding(4, 0)]] Texture2D<float4> occlusionMap : register(t4);
[[vk::binding(5, 0)]] Texture2D<float4> emissiveMap : register(t5);
[[vk::binding(1, 1)]] SamplerState materialSampler : register(s1);

[[vk::binding(1, 2)]] cbuffer DeferredSurfaceConstants : register(b1) {
    float4 baseColour;    // linear RGBA factor
    float4 mrEmissive;    // x metallic, y roughness, z normalScale, w occlusionStrength
    float4 emissiveFlags; // rgb emissive factor, w bitmask (1 = unlit, 2 = alphaMask)
    float4 alphaCutoff;   // x alpha cutoff, yzw reserved
};

struct PsInput {
    float4 position : SV_Position;
    [[vk::location(0)]] float3 normal : NORMAL;
    [[vk::location(1)]] float4 colour : COLOR0;
    [[vk::location(2)]] float3 worldPosition : TEXCOORD2;
    [[vk::location(3)]] float2 uv : TEXCOORD0;
    [[vk::location(4)]] float4 tangent : TANGENT;
    [[vk::location(5)]] float2 uv1 : TEXCOORD1;
    [[vk::location(6)]] float3 objectPosition : TEXCOORD6;
};

struct PsOutput {
    float4 albedoMetal : SV_Target0;
    float4 normalRoughness : SV_Target1;
    float4 emissiveAo : SV_Target2;
    float4 meta : SV_Target3;
};

PsOutput main(PsInput input) {
    const float4 baseSample = baseColourMap.Sample(materialSampler, input.uv);
    const float alpha = baseSample.a * baseColour.a * input.colour.a;
    const uint flags = uint(emissiveFlags.w + 0.5);
    if ((flags & 2u) != 0u && alpha < alphaCutoff.x) {
        discard;
    }

    const float3 albedo = saturate(srgbToLinear(baseSample.rgb) * baseColour.rgb * input.colour.rgb);
    const float4 mrSample = metallicRoughnessMap.Sample(materialSampler, input.uv);
    const float metallic = saturate(mrSample.b * mrEmissive.x);
    const float roughness = clamp(mrSample.g * mrEmissive.y, kMinRoughness, 1.0);

    const float3 geomNormal = normalizeOr(input.normal, float3(0.0, 1.0, 0.0));
    float3 shadingNormal = geomNormal;
    if (mrEmissive.z > 0.0) {
        float3 tangent = input.tangent.xyz - geomNormal * dot(geomNormal, input.tangent.xyz);
        float tangentSign = input.tangent.w < 0.0 ? -1.0 : 1.0;
        if (dot(tangent, tangent) < 1e-8) {
            const float3 dp1 = ddx(input.worldPosition);
            const float3 dp2 = ddy(input.worldPosition);
            const float2 duv1 = ddx(input.uv);
            const float2 duv2 = ddy(input.uv);
            const float3 dp2perp = cross(dp2, geomNormal);
            const float3 dp1perp = cross(geomNormal, dp1);
            const float3 uvT = dp2perp * duv1.x + dp1perp * duv2.x;
            const float3 uvB = dp2perp * duv1.y + dp1perp * duv2.y;
            const float uvMax = max(dot(uvT, uvT), dot(uvB, uvB));
            if (uvMax > 1e-12) {
                tangent = uvT * rsqrt(uvMax);
                tangentSign = dot(cross(geomNormal, tangent), uvB) >= 0.0 ? 1.0 : -1.0;
            } else {
                const float3 helper = abs(geomNormal.y) < 0.999
                    ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
                tangent = normalizeOr(cross(helper, geomNormal), float3(1.0, 0.0, 0.0));
                tangentSign = 1.0;
            }
        }
        const float3 t = normalizeOr(tangent, float3(1.0, 0.0, 0.0));
        const float3 b = cross(geomNormal, t) * tangentSign;
        const float3 sampled = normalMap.Sample(materialSampler, input.uv).xyz * 2.0 - 1.0;
        const float3 scaled = float3(sampled.xy * mrEmissive.z, sampled.z);
        shadingNormal = normalizeOr(t * scaled.x + b * scaled.y + geomNormal * scaled.z, geomNormal);
    }

    const float aoSample = occlusionMap.Sample(materialSampler, input.uv).r;
    const float occlusion = saturate(lerp(1.0, aoSample, saturate(mrEmissive.w)));
    const float3 emissive = max(float3(0.0, 0.0, 0.0),
                                srgbToLinear(emissiveMap.Sample(materialSampler, input.uv).rgb) * emissiveFlags.rgb);

    PsOutput output;
    output.albedoMetal = float4(albedo, metallic);
    output.normalRoughness = float4(shadingNormal * 0.5 + 0.5, roughness);
    output.emissiveAo = float4(emissive, occlusion);
    output.meta = float4(input.uv, float(flags & 1u), 0.0);
    return output;
}
