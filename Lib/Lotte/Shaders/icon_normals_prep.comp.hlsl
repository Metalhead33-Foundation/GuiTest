// Copies the smooth field clamped to the bevel range into a normal plane.
#include "icon_gpu_common.hlsl"

[[vk::binding(0, 3)]] StructuredBuffer<float2> field : register(t0);
[[vk::binding(1, 3)]] RWStructuredBuffer<float> target : register(u1);
[[vk::binding(2, 3)]] StructuredBuffer<IconMergeParams> settings : register(t2);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const IconMergeParams params = settings[0];
    if (id.x >= params.size.x || id.y >= params.size.y) return;
    const uint index = id.y * params.size.x + id.x;
    target[index] = clamp(field[index].y, -params.params.x, params.params.x);
}
