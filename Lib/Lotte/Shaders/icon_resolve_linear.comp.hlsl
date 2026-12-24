// Resolves premultiplied linear colour to a display-referred float buffer (cube emblem).
#include "icon_gpu_common.hlsl"

[[vk::binding(0, 3)]] StructuredBuffer<float4> composite : register(t0);
[[vk::binding(1, 3)]] RWStructuredBuffer<float4> outputPixels : register(u1);
[[vk::binding(2, 3)]] StructuredBuffer<uint4> settings : register(t2);

float tonemap(float value) {
    const float mapped = value <= 1.0 ? value : 1.0 + (value - 1.0) / (1.0 + (value - 1.0));
    return iconClamp01(mapped);
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const uint width = settings[0].x;
    const uint height = settings[0].y;
    if (id.x >= width || id.y >= height) return;
    const float4 pixel = composite[id.y * width + id.x];
    const float alpha = iconClamp01(pixel.w);
    float4 result = float4(0.0, 0.0, 0.0, 0.0);
    if (alpha > 1.0e-5) {
        const float3 straight = float3(pixel.x, pixel.y, pixel.z) / alpha;
        result = float4(tonemap(straight.x), tonemap(straight.y), tonemap(straight.z), alpha);
    }
    outputPixels[id.y * width + id.x] = result;
}
