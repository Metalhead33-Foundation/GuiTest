// Coverage from a role field; mode 0 overwrites, mode 1 grows the target by max.
#include "icon_gpu_common.hlsl"

[[vk::binding(0, 3)]] StructuredBuffer<float2> field : register(t0);
[[vk::binding(1, 3)]] RWStructuredBuffer<float> target : register(u1);
[[vk::binding(2, 3)]] StructuredBuffer<IconCoverageParams> settings : register(t2);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const IconCoverageParams params = settings[0];
    if (id.x >= params.size.x || id.y >= params.size.y) return;
    const uint index = id.y * params.size.x + id.x;
    const float value = iconClamp01(field[index].x + params.grow.x + 0.5);
    if (params.size.z == 0u) target[index] = value;
    else target[index] = max(target[index], value);
}
