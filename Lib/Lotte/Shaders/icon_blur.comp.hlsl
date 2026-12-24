// One separable box-blur pass with clamped edges, matching the CPU boxBlurX/Y.
#include "icon_gpu_common.hlsl"

[[vk::binding(0, 3)]] StructuredBuffer<float> source : register(t0);
[[vk::binding(1, 3)]] RWStructuredBuffer<float> destination : register(u1);
[[vk::binding(2, 3)]] StructuredBuffer<IconBlurParams> settings : register(t2);

float clampedAt(int x, int y, int width, int height) {
    const uint cx = uint(clamp(x, 0, width - 1));
    const uint cy = uint(clamp(y, 0, height - 1));
    return source[cy * uint(width) + cx];
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const IconBlurParams params = settings[0];
    const int width = int(params.size.x);
    const int height = int(params.size.y);
    if (int(id.x) >= width || int(id.y) >= height) return;
    const int radius = int(params.size.z);
    const bool horizontal = params.size.w != 0u;
    float sum = 0.0;
    for (int offset = -radius; offset <= radius; ++offset) {
        sum += horizontal ? clampedAt(int(id.x) + offset, int(id.y), width, height)
            : clampedAt(int(id.x), int(id.y) + offset, width, height);
    }
    destination[id.y * params.size.x + id.x] = sum / float(2 * radius + 1);
}
