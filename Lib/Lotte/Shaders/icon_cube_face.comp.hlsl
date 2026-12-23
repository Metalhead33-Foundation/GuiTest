// Generates one cube stone face, mirroring `makeStoneFace`.
#include "icon_gpu_common.hlsl"
#include "procedural_noise.hlsl"

[[vk::binding(0, 3)]] RWStructuredBuffer<float4> faceData : register(u0);
[[vk::binding(1, 3)]] StructuredBuffer<IconCubeFaceParams> settings : register(t1);

float roundedBoxSdf(float2 samplePoint, float2 topLeft, float2 bottomRight, float radius) {
    const float2 halfExtent = (bottomRight - topLeft) * 0.5;
    const float clampedRadius = min(radius, min(halfExtent.x, halfExtent.y));
    const float2 centre = (topLeft + bottomRight) * 0.5;
    const float2 offset = abs(samplePoint - centre) - (halfExtent - float2(clampedRadius, clampedRadius));
    const float2 outward = max(offset, float2(0.0, 0.0));
    return length(outward) + min(max(offset.x, offset.y), 0.0) - clampedRadius;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const IconCubeFaceParams params = settings[0];
    const uint side = params.size.x;
    const uint seed = params.size.y;
    if (id.x >= side || id.y >= side) return;
    const uint index = id.y * side + id.x;
    const float u = (float(id.x) + 0.5) / float(side) * 2.0 - 1.0;
    const float v = (float(id.y) + 0.5) / float(side) * 2.0 - 1.0;
    const float coarse = procLatticeGradientFbm2D(u * 3.0 + 10.0, v * 3.0 + 10.0, seed, 4u,
        0.5, 2.03);
    const float medium = procLatticeGradientFbm2D(u * 24.0, v * 24.0, seed + 101u, 3u,
        0.5, 2.03);
    const float fine = procLatticeGradient2D(u * 90.0, v * 90.0, seed + 55u);
    const float tone = iconClamp01(0.72 + (coarse - 0.5) * 0.8 + (medium - 0.5) * 0.45
        + (fine - 0.5) * 0.15);
    float3 stone = lerp(params.stoneDark.rgb, params.stoneLight.rgb, tone);
    const float distance = roundedBoxSdf(float2(u, v), float2(-0.8, -0.8), float2(0.8, 0.8),
        0.13);
    const float recess = 1.0 - procSmoothStep(-0.05, 0.0, distance);
    const float groove = exp(-(distance * distance) / (0.012 * 0.012));
    stone *= (1.0 - 0.10 * recess) * (1.0 - 0.35 * groove);
    const float height = (medium - 0.5) * 0.012 + (fine - 0.5) * 0.004 - 0.06 * recess;
    const float gloss = 0.22 + 0.12 * (1.0 - tone);
    faceData[index * 2u] = float4(stone, height);
    faceData[index * 2u + 1u] = float4(0.0, 0.0, 0.0, gloss);
}
