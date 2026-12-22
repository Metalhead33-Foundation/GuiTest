// Unpremultiplies, tonemaps and writes the final display-referred icon image.
#include "icon_gpu_common.hlsl"

// Binding convention (KaldiVK/README.md): storage buffers live in set 3, storage images in
// set 4; the portable slot number is the binding within each set.
[[vk::binding(0, 3)]] StructuredBuffer<float4> composite : register(t0);
[[vk::binding(1, 3)]] StructuredBuffer<uint4> settings : register(t1);
[[vk::binding(2, 4)]] RWTexture2D<float4> outputImage : register(u2);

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
    outputImage[id.xy] = result;
}
