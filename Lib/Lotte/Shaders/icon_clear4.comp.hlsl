// Clears a float4 buffer.
#include "icon_gpu_common.hlsl"

[[vk::binding(0, 3)]] RWStructuredBuffer<float4> target : register(u0);
[[vk::binding(1, 3)]] StructuredBuffer<uint4> settings : register(t1);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const uint width = settings[0].x;
    const uint height = settings[0].y;
    if (id.x >= width || id.y >= height) return;
    target[id.y * width + id.x] = float4(0.0, 0.0, 0.0, 0.0);
}
