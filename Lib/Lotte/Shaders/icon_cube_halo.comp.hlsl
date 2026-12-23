// Combines the cube's wide and tight halo planes into one additive coverage plane.
#include "icon_gpu_common.hlsl"

[[vk::binding(0, 3)]] StructuredBuffer<float> halo : register(t0);
[[vk::binding(1, 3)]] StructuredBuffer<float> tight : register(t1);
[[vk::binding(2, 3)]] RWStructuredBuffer<float> outputCoverage : register(u2);
[[vk::binding(3, 3)]] StructuredBuffer<IconCubeDishParams> settings : register(t3);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const uint output = settings[0].size.x;
    if (id.x >= output || id.y >= output) return;
    const uint index = id.y * output + id.x;
    outputCoverage[index] = iconClamp01((1.35 * halo[index] + 0.65 * tight[index])
        * settings[0].params.y);
}
