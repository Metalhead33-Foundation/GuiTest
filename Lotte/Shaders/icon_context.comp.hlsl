// Computes one role's conservative paint bounds and largest interior depth (single thread).
#include "icon_gpu_common.hlsl"

[[vk::binding(0, 3)]] StructuredBuffer<float2> field : register(t0);
[[vk::binding(1, 3)]] StructuredBuffer<float> deep : register(t1);
[[vk::binding(2, 3)]] RWStructuredBuffer<float4> context : register(u2);
[[vk::binding(3, 3)]] StructuredBuffer<IconContextParams> settings : register(t3);

[numthreads(1, 1, 1)]
void main() {
    const IconContextParams params = settings[0];
    const uint width = params.size.x;
    const uint height = params.size.y;
    const float reach = params.style.x;
    uint left = width;
    uint top = height;
    uint right = 0;
    uint bottom = 0;
    float maxDepth = 0.0;
    for (uint y = 0; y < height; ++y) {
        for (uint x = 0; x < width; ++x) {
            const uint index = y * width + x;
            if (field[index].x >= -reach) {
                left = min(left, x);
                top = min(top, y);
                right = max(right, x + 1u);
                bottom = max(bottom, y + 1u);
            }
            maxDepth = max(maxDepth, deep[index]);
        }
    }
    context[0] = float4(float(left), float(top), float(right), float(bottom));
    context[1] = float4(maxDepth, (right > left && bottom > top) ? 1.0 : 0.0, 0.0, 0.0);
}
