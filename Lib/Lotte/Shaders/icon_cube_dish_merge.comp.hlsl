// Merges the dish coverage, blurred soft coverage and deep distance into the front face.
#include "icon_gpu_common.hlsl"

[[vk::binding(0, 3)]] StructuredBuffer<float4> faceIn : register(t0);
[[vk::binding(1, 3)]] StructuredBuffer<float> coverage : register(t1);
[[vk::binding(2, 3)]] StructuredBuffer<float> soft : register(t2);
[[vk::binding(3, 3)]] StructuredBuffer<float> deep : register(t3);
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
    const float cov = coverage[index];
    const float softValue = soft[index];
    if (cov > 0.0 || softValue > 0.0) {
        const float px = params.params.x;
        const float ring = 0.5 + 0.5 * cos(2.0 * 3.14159265 * deep[index] / (10.0 * px));
        const float3 dish = params.paletteDish.rgb
            * ((0.80 + 0.45 * (1.0 - float(id.y) / float(side))) * (1.0 - 0.22 * ring));
        albedoHeight.rgb = lerp(albedoHeight.rgb, dish, cov);
        emissiveGloss.a = lerp(emissiveGloss.a, 0.65, cov);
        albedoHeight.a += -0.11 * softValue + 0.004 * ring * cov;
    }
    faceOut[index * 2u] = albedoHeight;
    faceOut[index * 2u + 1u] = emissiveGloss;
}
