// SDF/MSDFA payload rasteriser, mirroring `IconSdfView::sample` + `rasteriseField`.
#include "icon_gpu_common.hlsl"

[[vk::binding(0, 3)]] StructuredBuffer<float4> payload : register(t0);
[[vk::binding(1, 3)]] StructuredBuffer<IconRasterParams> settings : register(t1);
[[vk::binding(2, 3)]] RWStructuredBuffer<float2> outputField : register(u2);

float iconChannel(float4 texel, uint channel) {
    if (channel == 0u) return texel.x;
    if (channel == 1u) return texel.y;
    if (channel == 2u) return texel.z;
    return texel.w;
}

float4 iconFetch(int x, int y, int width, int height, uint offset) {
    const uint cx = uint(clamp(x, 0, width - 1));
    const uint cy = uint(clamp(y, 0, height - 1));
    return payload[offset + cy * uint(width) + cx];
}

float iconBilinear(uint channel, float2 texel, int width, int height, uint offset) {
    const float x = clamp(texel.x, 0.0, float(width));
    const float y = clamp(texel.y, 0.0, float(height));
    const float localX = x - 0.5;
    const float localY = y - 0.5;
    const int x0 = int(floor(localX));
    const int y0 = int(floor(localY));
    const float weightX = localX - float(x0);
    const float weightY = localY - float(y0);
    const float v00 = iconChannel(iconFetch(x0, y0, width, height, offset), channel);
    const float v10 = iconChannel(iconFetch(x0 + 1, y0, width, height, offset), channel);
    const float v01 = iconChannel(iconFetch(x0, y0 + 1, width, height, offset), channel);
    const float v11 = iconChannel(iconFetch(x0 + 1, y0 + 1, width, height, offset), channel);
    return lerp(lerp(v00, v10, weightX), lerp(v01, v11, weightX), weightY);
}

float2 iconSample(float2 texel, IconRasterParams params) {
    const int width = int(params.flags.z);
    const int height = int(params.flags.w);
    float2 result = float2(0.5, 0.5);
    if (width <= 0 || height <= 0) {
        return result;
    }
    const float outX = max(max(-texel.x, texel.x - float(width)), 0.0);
    const float outY = max(max(-texel.y, texel.y - float(height)), 0.0);
    const float range = max(params.extra.w, 1.0e-6);
    const float outside = sqrt(outX * outX + outY * outY) / range;
    const uint offset = params.payloadOffset.x;
    if (params.flags.y == 0u) {
        const float value = iconBilinear(0u, texel, width, height, offset);
        result = float2(value, value);
    } else {
        const float red = iconBilinear(0u, texel, width, height, offset);
        const float green = iconBilinear(1u, texel, width, height, offset);
        const float blue = iconBilinear(2u, texel, width, height, offset);
        const float median = max(min(red, green), min(max(red, green), blue));
        const float alpha = iconBilinear(3u, texel, width, height, offset);
        result.y = alpha;
        result.x = abs(median - alpha) > params.extra.x ? alpha : median;
    }
    result -= outside;
    return result;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const IconRasterParams params = settings[0];
    const uint width = uint(params.extra.y);
    const uint height = uint(params.extra.z);
    if (id.x >= width || id.y >= height) {
        return;
    }
    const float2 pixel = float2(float(id.x) + 0.5, float(id.y) + 0.5);
    const float2 uv = float2(
        params.row0.x * pixel.x + params.row0.y * pixel.y + params.row0.z,
        params.row1.x * pixel.x + params.row1.y * pixel.y + params.row1.z);
    const float2 texel = uv * float2(float(params.flags.z), float(params.flags.w));
    float2 sample = iconSample(texel, params);
    if (params.flags.x != 0u) {
        sample = float2(1.0 - sample.x, 1.0 - sample.y);
    }
    const float grow = params.parameters.w;
    const float scale = params.parameters.z;
    outputField[id.y * width + id.x] = float2((sample.x - 0.5) * scale + grow,
        (sample.y - 0.5) * scale + grow);
}
