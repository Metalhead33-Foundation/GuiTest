// Bilinear plane translation, matching the CPU `shifted()` helper.
#include "icon_gpu_common.hlsl"

[[vk::binding(0, 3)]] StructuredBuffer<float> source : register(t0);
[[vk::binding(1, 3)]] RWStructuredBuffer<float> destination : register(u1);
[[vk::binding(2, 3)]] StructuredBuffer<IconShiftParams> settings : register(t2);

float sampleBilinear(int x, int y, int width, int height) {
    const int cx = clamp(x, 0, width - 1);
    const int cy = clamp(y, 0, height - 1);
    return source[cy * uint(width) + cx];
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const IconShiftParams params = settings[0];
    const int width = int(params.size.x);
    const int height = int(params.size.y);
    if (int(id.x) >= width || int(id.y) >= height) return;
    const float sx = float(id.x) + 0.5 - params.offset.x;
    const float sy = float(id.y) + 0.5 - params.offset.y;
    const float localX = sx - 0.5;
    const float localY = sy - 0.5;
    const int x0 = int(floor(localX));
    const int y0 = int(floor(localY));
    const float tx = localX - float(x0);
    const float ty = localY - float(y0);
    const float v = lerp(lerp(sampleBilinear(x0, y0, width, height),
        sampleBilinear(x0 + 1, y0, width, height), tx),
        lerp(sampleBilinear(x0, y0 + 1, width, height),
        sampleBilinear(x0 + 1, y0 + 1, width, height), tx), ty);
    destination[id.y * params.size.x + id.x] = v;
}
