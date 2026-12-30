// Full-resolution depth-aware bilateral upsample and composite for half-resolution SSAO.
//
// Reads `(ao, halfDepth)` produced by `ssao_half.comp.hlsl` and composites diffuse AO plus
// `specularOcclusion` onto the linear HDR scene colour identically to `ssao.comp.hlsl`.
#include "pbr_shading.hlsl"

[[vk::binding(0, 0)]] Texture2D<float4> sceneColour : register(t0);
[[vk::binding(1, 0)]] Texture2D<float> sceneDepth : register(t1);
[[vk::binding(2, 0)]] Texture2D<float4> sceneNormal : register(t2);
[[vk::binding(3, 0)]] Texture2D<float4> sceneAmbient : register(t3);
[[vk::binding(4, 0)]] Texture2D<float4> halfAoDepth : register(t4);
[[vk::binding(0, 1)]] SamplerState aoSampler : register(s0);

[[vk::binding(0, 2)]] cbuffer AoConstants : register(b0) {
    column_major float4x4 inverseViewProjection;
    column_major float4x4 viewProjection;
    float4 parameters;
    float4 texelSize;   // x/y one full-res texel, z y-flip, w world-space radius
    float4 variantInfo;
};

[[vk::binding(0, 4)]] RWTexture2D<float4> destinationImage : register(u0);

float3 worldAt(float2 topLeftUv, float depth) {
    const float2 ndc = float2(topLeftUv.x * 2.0 - 1.0, 1.0 - topLeftUv.y * 2.0);
    const float4 clip = float4(ndc, depth, 1.0);
    const float4 world = mul(inverseViewProjection, clip);
    return world.xyz / max(world.w, 1e-6);
}

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID) {
    const uint2 pixel = dispatchId.xy;
    const uint2 targetSize = uint2(round(1.0 / max(texelSize.xy, float2(1e-6, 1e-6))));
    if (pixel.x >= targetSize.x || pixel.y >= targetSize.y) {
        return;
    }
    const float2 uv0 = float2((pixel.x + 0.5) * texelSize.x, 1.0 - (pixel.y + 0.5) * texelSize.y);
    const float2 topLeftUv = texelSize.z > 0.5 ? uv0 : float2(uv0.x, 1.0 - uv0.y);
    const float2 sampleUv = texelSize.z > 0.5
        ? float2(topLeftUv.x, 1.0 - topLeftUv.y) : topLeftUv;
    const float centreDepth = sceneDepth.SampleLevel(aoSampler, sampleUv, 0);
    const float3 colour = sceneColour.SampleLevel(aoSampler, sampleUv, 0).rgb;
    if (centreDepth >= 0.999999) {
        destinationImage[pixel] = float4(colour, 1.0);
        return;
    }

    // 4-tap depth-aware bilateral upsample over the 2x2 half-res texel neighbourhood.
    const uint2 halfSize = max((targetSize + 1u) / 2u, uint2(1u, 1u));
    const float2 invHalfSize = 1.0 / float2(halfSize);
    const float2 halfPos = (float2(pixel) + 0.5) * 0.5 - 0.5;
    const int2 base = int2(floor(halfPos));
    const float2 fracPos = saturate(halfPos - float2(base));
    const int2 maxHalf = int2(halfSize) - int2(1, 1);
    const float invOneMinusDepth = 1.0 / max(1.0 - centreDepth, 1e-5);

    float aoSum = 0.0;
    float weightSum = 0.0;
    float nearestAo = 1.0;
    float nearestErr = 1e30;
    [unroll] for (int dy = 0; dy <= 1; ++dy) {
        const float wy = dy == 0 ? (1.0 - fracPos.y) : fracPos.y;
        [unroll] for (int dx = 0; dx <= 1; ++dx) {
            const float wx = dx == 0 ? (1.0 - fracPos.x) : fracPos.x;
            const int2 coord = clamp(base + int2(dx, dy), int2(0, 0), maxHalf);
            const float2 hUv = (float2(coord) + 0.5) * invHalfSize;
            const float2 tap = halfAoDepth.SampleLevel(aoSampler, hUv, 0).rg;
            const float relErr = abs(tap.y - centreDepth) * invOneMinusDepth;
            if (relErr < nearestErr) {
                nearestErr = relErr;
                nearestAo = tap.x;
            }
            const float depthWeight = 1.0 / (relErr * 16.0 + 0.05);
            const float w = (wx * wy + 1e-4) * depthWeight;
            aoSum += tap.x * w;
            weightSum += w;
        }
    }
    const float ao = weightSum > 1e-6 ? saturate(aoSum / weightSum) : saturate(nearestAo);

    const float3 centreWorld = worldAt(topLeftUv, centreDepth);
    const float4 normalSample = sceneNormal.SampleLevel(aoSampler, sampleUv, 0);
    const float3 rawNormal = normalSample.rgb * 2.0 - 1.0;
    const float3 centreNormal = dot(rawNormal, rawNormal) > 1e-6
        ? normalize(rawNormal) : float3(0.0, 1.0, 0.0);
    const float roughness = saturate(normalSample.a);
    const float3 toEye = worldAt(topLeftUv, 0.0) - centreWorld;
    const float eyeDistance = length(toEye);
    const float3 viewDirection = eyeDistance > 1e-6 ? toEye / eyeDistance
        : float3(0.0, 0.0, 1.0);
    const float nDotV = saturate(dot(centreNormal, viewDirection));

    const float4 ambientSample = sceneAmbient.SampleLevel(aoSampler, sampleUv, 0);
    const float3 ambient = ambientSample.rgb;
    const float specularShare = saturate(ambientSample.a);
    const float3 direct = max(colour - ambient, 0.0);
    const float3 diffuse = ambient * (1.0 - specularShare);
    const float3 specular = ambient * specularShare;
    const float specularAO = specularOcclusion(nDotV, ao, roughness);
    destinationImage[pixel] = float4(direct + diffuse * ao + specular * specularAO, 1.0);
}
