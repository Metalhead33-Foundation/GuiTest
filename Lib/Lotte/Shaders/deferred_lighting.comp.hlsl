// Tier-5 Clustered Deferred lighting resolve compute shader (`docs/SDK_ROADMAP.md` §7).
//
// Consumes the four MRT G-buffer attachments and scene depth written by `gbuffer.frag.hlsl`
// plus the directional sun and clustered punctual point/spot lights, sharing all GGX math
// with `lambert.frag.hlsl` through `pbr_shading.hlsl`.
#include "pbr_shading.hlsl"

[[vk::binding(0, 0)]] Texture2D<float4> gbufferAlbedoMetal : register(t0);
[[vk::binding(1, 0)]] Texture2D<float4> gbufferNormalRoughness : register(t1);
[[vk::binding(2, 0)]] Texture2D<float4> gbufferEmissiveAo : register(t2);
[[vk::binding(3, 0)]] Texture2D<float4> gbufferMeta : register(t3);
[[vk::binding(4, 0)]] Texture2D<float> sceneDepth : register(t4);
[[vk::binding(0, 1)]] SamplerState gbufferSampler : register(s0);

[[vk::binding(0, 2)]] cbuffer DeferredLightingConstants : register(b0) {
    column_major float4x4 inverseViewProjection;
    float4 cameraPosition;
    float4 lightDirection;    // xyz towards sun, w > 0 enabled
    float4 lightColour;       // rgb linear radiance
    float4 ambient;           // rgb linear ambient
    float4 viewportInfo;      // x width, y height, z yUp (1 GL / 0 VK), w depthZeroToOne (1/0)
    uint4 clusterGrid;        // x/y/z dims, w maxLightsPerCluster (0 = linear over all lights)
    float4 clusterSliceDepth; // x nearPlane, y farPlane, z logarithmic (>0.5), w punctualCount
    float4 clearColour;       // rgb background fallback for sky pixels
};

[[vk::binding(0, 3)]] StructuredBuffer<float4> punctualLights : register(t0, space3);
[[vk::binding(1, 3)]] StructuredBuffer<uint> clusterCounts : register(t1, space3);
[[vk::binding(2, 3)]] StructuredBuffer<uint> clusterIndices : register(t2, space3);

[[vk::binding(0, 4)]] RWTexture2D<float4> destinationImage : register(u0);

float3 reconstructWorld(float2 topLeftUv, float depth) {
    const float clipZ = viewportInfo.w > 0.5 ? depth : (depth * 2.0 - 1.0);
    const float2 ndc = float2(topLeftUv.x * 2.0 - 1.0, 1.0 - topLeftUv.y * 2.0);
    const float4 world = mul(inverseViewProjection, float4(ndc, clipZ, 1.0));
    return world.xyz / max(abs(world.w), 1e-6);
}

uint selectCluster(float2 topLeftUv, float depth, float3 worldPos) {
    const uint cx = min(uint(saturate(topLeftUv.x) * float(clusterGrid.x)), clusterGrid.x - 1u);
    const uint cy = min(uint(saturate(1.0 - topLeftUv.y) * float(clusterGrid.y)), clusterGrid.y - 1u);
    float sliceFrac = saturate(depth);
    if (clusterSliceDepth.z > 0.5 && clusterSliceDepth.x > 0.0
        && clusterSliceDepth.y > clusterSliceDepth.x) {
        const float dist = max(length(worldPos - cameraPosition.xyz), clusterSliceDepth.x);
        const float denom = max(log(clusterSliceDepth.y / clusterSliceDepth.x), 1e-6);
        sliceFrac = saturate(log(dist / clusterSliceDepth.x) / denom);
    }
    const uint cz = min(uint(sliceFrac * float(clusterGrid.z)), clusterGrid.z - 1u);
    return (cz * clusterGrid.y + cy) * clusterGrid.x + cx;
}

float3 evaluatePunctual(uint lightIndex, float3 worldPos, float3 normal, float3 viewDir,
                        float3 albedo, float metallic, float roughness, float3 f0) {
    const uint base = lightIndex * 4u;
    const float4 posRange = punctualLights[base + 0u];
    const float4 colInt = punctualLights[base + 1u];
    const float4 dirKind = punctualLights[base + 2u];
    const float4 cone = punctualLights[base + 3u];

    const float3 toLight = posRange.xyz - worldPos;
    const float distSq = dot(toLight, toLight);
    if (distSq <= 1e-8) {
        return float3(0.0, 0.0, 0.0);
    }
    const float dist = sqrt(distSq);
    const float range = colInt.w;
    float rangeAtten = 1.0;
    if (range > 0.0) {
        if (dist >= range) {
            return float3(0.0, 0.0, 0.0);
        }
        const float ratio = dist / range;
        const float ratio2 = ratio * ratio;
        const float win = saturate(1.0 - ratio2 * ratio2);
        rangeAtten = win * win;
    }
    const float3 l = toLight / dist;
    float spotAtten = 1.0;
    if (dirKind.w > 0.5) {
        const float3 spotDir = normalizeOr(dirKind.xyz, float3(0.0, -1.0, 0.0));
        const float cosAngle = dot(-l, spotDir);
        const float denom = max(cone.x - cone.y, 1e-4);
        spotAtten = saturate((cosAngle - cone.y) / denom);
        spotAtten *= spotAtten;
        if (spotAtten <= 0.0) {
            return float3(0.0, 0.0, 0.0);
        }
    }

    const float attenuation = (posRange.w * rangeAtten * spotAtten) / max(distSq, 1e-4);
    const float nDotL = saturate(dot(normal, l));
    const float nDotV = saturate(dot(normal, viewDir));
    if (nDotL <= 0.0 || nDotV <= 0.0) {
        return float3(0.0, 0.0, 0.0);
    }
    const float3 h = normalizeOr(viewDir + l, normal);
    const float nDotH = saturate(dot(normal, h));
    const float vDotH = saturate(dot(viewDir, h));
    const float alpha = ggxAlpha(roughness);
    const float3 f = fresnelSchlick(vDotH, f0);
    const float3 spec = f * (distributionGgx(nDotH, alpha) * visibilitySmithGgx(nDotV, nDotL, alpha))
                      * specularMultiscatterScale(f0, integrateBrdf(nDotV, roughness));
    const float3 diff = (float3(1.0, 1.0, 1.0) - f) * (1.0 - metallic) * albedo * kPiInverse;
    return (diff + spec) * (colInt.rgb * (nDotL * attenuation));
}

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID) {
    const uint2 pixel = dispatchId.xy;
    const uint2 targetSize = uint2(max(viewportInfo.x, 1.0), max(viewportInfo.y, 1.0));
    if (pixel.x >= targetSize.x || pixel.y >= targetSize.y) {
        return;
    }

    const float2 invSize = 1.0 / float2(targetSize);
    const float2 uv0 = float2((pixel.x + 0.5) * invSize.x, 1.0 - (pixel.y + 0.5) * invSize.y);
    const float2 topLeftUv = viewportInfo.z > 0.5 ? uv0 : float2(uv0.x, 1.0 - uv0.y);
    const float2 sampleUv = viewportInfo.z > 0.5 ? float2(topLeftUv.x, 1.0 - topLeftUv.y) : topLeftUv;

    const float depth = sceneDepth.SampleLevel(gbufferSampler, sampleUv, 0);
    if (depth >= 0.999999) {
        destinationImage[pixel] = float4(clearColour.rgb, 1.0);
        return;
    }

    const float4 rt0 = gbufferAlbedoMetal.SampleLevel(gbufferSampler, sampleUv, 0);
    const float4 rt1 = gbufferNormalRoughness.SampleLevel(gbufferSampler, sampleUv, 0);
    const float4 rt2 = gbufferEmissiveAo.SampleLevel(gbufferSampler, sampleUv, 0);
    const float4 rt3 = gbufferMeta.SampleLevel(gbufferSampler, sampleUv, 0);

    const float3 albedo = saturate(rt0.rgb);
    const float metallic = saturate(rt0.a);
    const float3 emissive = max(float3(0.0, 0.0, 0.0), rt2.rgb);
    if (rt3.z > 0.5) {
        destinationImage[pixel] = float4(albedo + emissive, 1.0);
        return;
    }

    const float3 worldPos = reconstructWorld(topLeftUv, depth);
    const float3 normal = normalizeOr(rt1.rgb * 2.0 - 1.0, float3(0.0, 1.0, 0.0));
    const float roughness = clamp(rt1.a, kMinRoughness, 1.0);
    const float ao = saturate(rt2.a);
    const float3 viewDir = normalizeOr(cameraPosition.xyz - worldPos, float3(0.0, 0.0, 1.0));
    const float3 f0 = lerp(float3(kDielectricF0, kDielectricF0, kDielectricF0), albedo, metallic);

    const float3 sunRadiance = lightDirection.w > 0.0 ? lightColour.rgb : float3(0.0, 0.0, 0.0);
    const float3 multiAo = multiBounceAO(ao, albedo);
    float3 colour = shadeDirectionalPbr(albedo, metallic, roughness, normal, viewDir,
                                        lightDirection.xyz, sunRadiance,
                                        ambient.rgb * multiAo, 1.0);

    const uint punctualCount = uint(max(clusterSliceDepth.w, 0.0) + 0.5);
    if (punctualCount > 0u) {
        if (clusterGrid.w > 0u && clusterGrid.x > 0u && clusterGrid.y > 0u && clusterGrid.z > 0u) {
            const uint cell = selectCluster(topLeftUv, depth, worldPos);
            const uint count = min(clusterCounts[cell], clusterGrid.w);
            const uint baseOffset = cell * clusterGrid.w;
            for (uint i = 0u; i < count; ++i) {
                const uint lightIdx = clusterIndices[baseOffset + i];
                if (lightIdx < punctualCount) {
                    colour += evaluatePunctual(lightIdx, worldPos, normal, viewDir,
                                               albedo, metallic, roughness, f0);
                }
            }
        } else {
            for (uint i = 0u; i < punctualCount; ++i) {
                colour += evaluatePunctual(i, worldPos, normal, viewDir,
                                           albedo, metallic, roughness, f0);
            }
        }
    }

    colour += emissive;
    destinationImage[pixel] = float4(colour, 1.0);
}
