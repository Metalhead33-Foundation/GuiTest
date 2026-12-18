// Overlays the resolved GPU emblem onto the front face and writes its coverage.
#include "icon_gpu_common.hlsl"

[[vk::binding(0, 3)]] StructuredBuffer<float4> faceIn : register(t0);
[[vk::binding(1, 3)]] StructuredBuffer<float4> emblem : register(t1);
[[vk::binding(2, 3)]] RWStructuredBuffer<float4> faceOut : register(u2);
[[vk::binding(3, 3)]] RWStructuredBuffer<float> emblemCoverage : register(u3);
[[vk::binding(4, 3)]] StructuredBuffer<IconCubeDishParams> settings : register(t4);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const uint side = settings[0].size.x;
    if (id.x >= side || id.y >= side) return;
    const uint index = id.y * side + id.x;
    float4 albedoHeight = faceIn[index * 2u];
    float4 emissiveGloss = faceIn[index * 2u + 1u];
    const float4 pixel = emblem[index];
    const float alpha = iconClamp01(pixel.a);
    emblemCoverage[index] = alpha;
    if (alpha > 0.0) {
        const float3 colour = pixel.rgb * 0.9;
        albedoHeight.rgb = lerp(albedoHeight.rgb, colour, alpha);
        emissiveGloss.rgb = lerp(emissiveGloss.rgb, pixel.rgb * 0.55, alpha);
        emissiveGloss.a = lerp(emissiveGloss.a, 0.95, alpha);
        albedoHeight.a += 0.045 * alpha;
    }
    faceOut[index * 2u] = albedoHeight;
    faceOut[index * 2u + 1u] = emissiveGloss;
}
