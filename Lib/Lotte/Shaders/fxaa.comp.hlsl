// The one-pass FXAA resolve (`Lotte::Gfx::fxaaResolve`).
//
// A cheap luma-edge FXAA: compare the centre with its four cardinal neighbours, take their
// Rec. 709 luma range, classify the edge axis from the second difference, choose the neighbour
// with the larger luma difference, and blend towards it by
// `clamp01(difference / range) * clamp01(maxBlend)`. A flat or sub-threshold neighbourhood returns
// the centre bit for bit. No temporal history and no MSAA are involved.

#include "luminance.hlsl"

[[vk::binding(0, 0)]] Texture2D<float4> colourTexture : register(t0);
[[vk::binding(0, 1)]] SamplerState resolveSampler : register(s0);

[[vk::binding(0, 2)]] cbuffer FxaaConstants : register(b0) {
    float2 texelSize;
    float threshold;
    float thresholdMin;
    float maxBlend;
    float flipV;     // 1 on a y-down backend; the triangle is symmetric, the sampling is not
    float pad0;
    float pad1;      // 32 bytes, matching FxaaPass::Uniforms
};

[[vk::binding(0, 4)]] RWTexture2D<float4> destinationImage : register(u0);

float luma(float3 colour) {
    return rec709Luminance(colour);
}

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID) {
    const uint2 pixel = dispatchId.xy;
    const uint2 targetSize = uint2(round(1.0 / max(texelSize, float2(1e-6, 1e-6))));
    if (pixel.x >= targetSize.x || pixel.y >= targetSize.y) {
        return;
    }
    const float2 uv0 = float2((pixel.x + 0.5) * texelSize.x, 1.0 - (pixel.y + 0.5) * texelSize.y);
    float2 uv = uv0;
    if (flipV > 0.0) {
        uv.y = 1.0 - uv.y;
    }

    const float3 centre = colourTexture.SampleLevel(resolveSampler, uv, 0).rgb;
    const float3 north = colourTexture.SampleLevel(resolveSampler, uv + float2(0.0, -1.0) * texelSize, 0).rgb;
    const float3 south = colourTexture.SampleLevel(resolveSampler, uv + float2(0.0, 1.0) * texelSize, 0).rgb;
    const float3 east = colourTexture.SampleLevel(resolveSampler, uv + float2(1.0, 0.0) * texelSize, 0).rgb;
    const float3 west = colourTexture.SampleLevel(resolveSampler, uv + float2(-1.0, 0.0) * texelSize, 0).rgb;

    const float lumaCentre = luma(centre);
    const float lumaNorth = luma(north);
    const float lumaSouth = luma(south);
    const float lumaEast = luma(east);
    const float lumaWest = luma(west);
    const float minimum = min(lumaCentre, min(min(lumaNorth, lumaSouth), min(lumaEast, lumaWest)));
    const float maximum = max(lumaCentre, max(max(lumaNorth, lumaSouth), max(lumaEast, lumaWest)));
    const float range = maximum - minimum;
    if (range <= max(thresholdMin, maximum * threshold)) {
        destinationImage[pixel] = float4(centre, 1.0);
        return;
    }

    const float horizontalGradient = abs(lumaWest + lumaEast - 2.0 * lumaCentre);
    const float verticalGradient = abs(lumaNorth + lumaSouth - 2.0 * lumaCentre);
    float3 partner = centre;
    float difference = 0.0;
    if (horizontalGradient >= verticalGradient) {
        const float westDifference = abs(lumaWest - lumaCentre);
        const float eastDifference = abs(lumaEast - lumaCentre);
        if (westDifference >= eastDifference) {
            partner = west;
            difference = westDifference;
        } else {
            partner = east;
            difference = eastDifference;
        }
    } else {
        const float northDifference = abs(lumaNorth - lumaCentre);
        const float southDifference = abs(lumaSouth - lumaCentre);
        if (northDifference >= southDifference) {
            partner = north;
            difference = northDifference;
        } else {
            partner = south;
            difference = southDifference;
        }
    }
    const float weight = clamp(difference / range, 0.0, 1.0) * clamp(maxBlend, 0.0, 0.5);
    destinationImage[pixel] = float4(lerp(centre, partner, weight), 1.0);
}
