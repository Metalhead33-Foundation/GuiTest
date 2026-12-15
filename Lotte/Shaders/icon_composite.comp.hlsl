// Composite operations on premultiplied RGBA: over/add/screen from coverage or a colour buffer.
#include "icon_gpu_common.hlsl"

[[vk::binding(0, 3)]] StructuredBuffer<float> coverage : register(t0);
[[vk::binding(1, 3)]] StructuredBuffer<float> clipCoverage : register(t1);
[[vk::binding(2, 3)]] StructuredBuffer<float4> colourBuffer : register(t2);
[[vk::binding(3, 3)]] StructuredBuffer<float4> compositeIn : register(t3);
[[vk::binding(4, 3)]] RWStructuredBuffer<float4> compositeOut : register(u4);
[[vk::binding(5, 3)]] StructuredBuffer<IconCompositeParams> settings : register(t5);

void overPixel(inout float4 destination, float3 colour, float amount) {
    if (amount <= 0.0) return;
    const float keep = 1.0 - amount;
    destination.x = colour.x * amount + destination.x * keep;
    destination.y = colour.y * amount + destination.y * keep;
    destination.z = colour.z * amount + destination.z * keep;
    destination.w = amount + destination.w * keep;
}

void addPixel(inout float4 destination, float3 colour, float amount) {
    if (amount <= 0.0) return;
    destination.x += colour.x * amount;
    destination.y += colour.y * amount;
    destination.z += colour.z * amount;
    destination.w = iconClamp01(destination.w + amount * 0.5);
}

void screenPixel(inout float4 destination, float3 colour, float amount) {
    if (amount <= 0.0) return;
    const float3 sourceColour = clamp(colour * amount, 0.0, 1.0);
    destination.x = 1.0 - (1.0 - iconClamp01(destination.x)) * (1.0 - sourceColour.x);
    destination.y = 1.0 - (1.0 - iconClamp01(destination.y)) * (1.0 - sourceColour.y);
    destination.z = 1.0 - (1.0 - iconClamp01(destination.z)) * (1.0 - sourceColour.z);
    destination.w = iconClamp01(destination.w + amount * (1.0 - destination.w));
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const IconCompositeParams params = settings[0];
    const uint width = params.flags.z; // width passed in flags.z for generic use
    const uint height = params.flags.w;
    if (id.x >= width || id.y >= height) return;
    const uint index = id.y * width + id.x;
    float4 result = compositeIn[index];
    float amount = coverage[index] * params.colour.w;
    if (params.flags.y != 0u) amount *= clipCoverage[index];
    const uint mode = params.flags.x;
    if (mode == 3u) {
        const float4 sourceColour = colourBuffer[index];
        if (sourceColour.w > 0.0) overPixel(result, sourceColour.rgb, sourceColour.w * params.colour.w);
    } else if (mode == 4u) {
        const float4 sourceColour = colourBuffer[index];
        if (sourceColour.w > 0.0) overPixel(result, sourceColour.rgb, sourceColour.w);
    } else if (mode == 0u) {
        overPixel(result, params.colour.rgb, amount);
    } else if (mode == 1u) {
        addPixel(result, params.colour.rgb, amount);
    } else {
        screenPixel(result, params.colour.rgb, amount);
    }
    compositeOut[index] = result;
}
