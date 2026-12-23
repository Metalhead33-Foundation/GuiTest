// Generic field operations: init-to-far, role union, cut subtraction, copy and clamp-copy.
#include "icon_gpu_common.hlsl"

[[vk::binding(0, 3)]] StructuredBuffer<float2> source : register(t0);
[[vk::binding(1, 3)]] StructuredBuffer<float2> operand : register(t1);
[[vk::binding(2, 3)]] RWStructuredBuffer<float2> destination : register(u2);
[[vk::binding(3, 3)]] StructuredBuffer<IconMergeParams> settings : register(t3);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const IconMergeParams params = settings[0];
    const uint width = params.size.x;
    const uint height = params.size.y;
    if (id.x >= width || id.y >= height) return;
    const uint index = id.y * width + id.x;
    const uint mode = params.size.z;
    if (mode == 0u) {
        destination[index] = float2(-1.0e4, -1.0e4);
        return;
    }
    if (mode == 1u) {
        destination[index] = max(source[index], operand[index]);
        return;
    }
    if (mode == 2u) {
        destination[index] = min(source[index], -operand[index]);
        return;
    }
    if (mode == 3u) {
        const float limit = params.params.x;
        const float2 value = source[index];
        destination[index] = float2(value.x, clamp(value.y, -limit, limit));
        return;
    }
    destination[index] = source[index];
}
