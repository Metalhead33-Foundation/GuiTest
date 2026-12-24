// Adds the blurred emblem bleed/tight halo into the front face's emissive channel.
#include "icon_gpu_common.hlsl"

[[vk::binding(0, 3)]] StructuredBuffer<float4> faceIn : register(t0);
[[vk::binding(1, 3)]] StructuredBuffer<float> originalCoverage : register(t1);
[[vk::binding(2, 3)]] StructuredBuffer<float> bleed : register(t2);
[[vk::binding(3, 3)]] StructuredBuffer<float> tight : register(t3);
[[vk::binding(4, 3)]] RWStructuredBuffer<float4> faceOut : register(u4);
[[vk::binding(5, 3)]] StructuredBuffer<IconCubeDishParams> settings : register(t5);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const IconCubeDishParams params = settings[0];
    const uint side = params.size.x;
    if (id.x >= side || id.y >= side) return;
    const uint index = id.y * side + id.x;
    float4 albedoHeight = faceIn[index * 2u];
    float4 emissiveGloss = faceIn[index * 2u + 1u];
    const float amount = (bleed[index] * 0.55 + tight[index] * 0.5)
        * (1.0 - originalCoverage[index]);
    emissiveGloss.rgb += params.paletteDish.rgb * amount;
    faceOut[index * 2u] = albedoHeight;
    faceOut[index * 2u + 1u] = emissiveGloss;
}
