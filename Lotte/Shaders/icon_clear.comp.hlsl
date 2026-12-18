// Fills a float plane with a constant value.
#include "icon_gpu_common.hlsl"

[[vk::binding(0, 3)]] RWStructuredBuffer<float> target : register(u0);
[[vk::binding(1, 3)]] StructuredBuffer<IconCoverageParams> settings : register(t1);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const IconCoverageParams params = settings[0];
    if (id.x >= params.size.x || id.y >= params.size.y) return;
    target[id.y * params.size.x + id.x] = params.grow.x;
}
