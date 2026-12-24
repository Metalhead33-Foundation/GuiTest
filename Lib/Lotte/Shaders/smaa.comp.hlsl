// SMAA 1x pass 3: neighborhood blending.
//
// Port of the reference SMAA 1x neighborhood-blending pass (Jimenez et al., MIT
// licence). It samples the four blending weights stored in the weights image, picks
// the horizontal or vertical pair with the larger weight and blends the current
// texel with the two chosen neighbours through the hardware bilinear path.
#include "smaa_common.hlsl"

[[vk::binding(0, 0)]] Texture2D<float4> colourTexture : register(t0);
[[vk::binding(1, 0)]] Texture2D<float4> blendTexture : register(t1);
[[vk::binding(0, 1)]] SamplerState smaaSampler : register(s0);
[[vk::binding(0, 4)]] RWTexture2D<float4> destinationImage : register(u0);

void smaaMovc(bool2 condition, inout float2 variable, float2 value) {
    if (condition.x) variable.x = value.x;
    if (condition.y) variable.y = value.y;
}

void smaaMovc(bool4 condition, inout float4 variable, float4 value) {
    smaaMovc(condition.xy, variable.xy, value.xy);
    smaaMovc(condition.zw, variable.zw, value.zw);
}

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID) {
    const uint2 pixel = dispatchId.xy;
    const uint2 targetSize = uint2(round(1.0 / max(texelSize, float2(1e-6, 1e-6))));
    if (pixel.x >= targetSize.x || pixel.y >= targetSize.y) {
        return;
    }
    const float2 uv = smaaPixelUv(pixel);
    const float4 offset = uv.xyxy + float4(1.0, 0.0, 0.0, 1.0) * texelSize.xyxy;

    float4 a;
    a.x = blendTexture.SampleLevel(smaaSampler, offset.xy, 0).a; // Right
    a.y = blendTexture.SampleLevel(smaaSampler, offset.zw, 0).g; // Top
    const float4 currentWeights = blendTexture.SampleLevel(smaaSampler, uv, 0);
    a.w = currentWeights.x; // Bottom / Left
    a.z = currentWeights.z;

    if (dot(a, float4(1.0, 1.0, 1.0, 1.0)) < 1e-5) {
        destinationImage[pixel] = colourTexture.SampleLevel(smaaSampler, uv, 0);
        return;
    }

    const bool horizontal = max(a.x, a.z) > max(a.y, a.w);
    float4 blendingOffset = float4(0.0, a.y, 0.0, a.w);
    float2 blendingWeight = a.yw;
    if (horizontal) {
        blendingOffset = float4(a.x, 0.0, a.z, 0.0);
        blendingWeight = a.xz;
    }
    blendingWeight /= dot(blendingWeight, float2(1.0, 1.0));
    const float4 blendingCoord = uv.xyxy +
        blendingOffset * float4(texelSize.x, texelSize.y, -texelSize.x, -texelSize.y);
    float4 colour = blendingWeight.x * colourTexture.SampleLevel(smaaSampler, blendingCoord.xy, 0);
    colour += blendingWeight.y * colourTexture.SampleLevel(smaaSampler, blendingCoord.zw, 0);
    if (blendScale < 0.999) {
        const float4 centre = colourTexture.SampleLevel(smaaSampler, uv, 0);
        colour = lerp(centre, colour, saturate(blendScale));
    }
    destinationImage[pixel] = colour;
}
