// SMAA 1x pass 1: luma edge detection.
//
// Writes `(westEdge, northEdge, 0, 1)` into the edge image. The mip chain is a single
// display-referred LDR image; the luma test and local-contrast adaptation are the
// reference SMAA 1x luma edge detector.
#include "smaa_common.hlsl"
#include "luminance.hlsl"

[[vk::binding(0, 0)]] Texture2D<float4> colourTexture : register(t0);
[[vk::binding(0, 1)]] SamplerState smaaSampler : register(s0);
[[vk::binding(0, 4)]] RWTexture2D<float4> edgesImage : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID) {
    const uint2 pixel = dispatchId.xy;
    const uint2 targetSize = uint2(round(1.0 / max(texelSize, float2(1e-6, 1e-6))));
    if (pixel.x >= targetSize.x || pixel.y >= targetSize.y) {
        return;
    }
    const float2 uv = smaaPixelUv(pixel);
    const float2 leftUv = smaaUvOffset(uv, float2(-1.0, 0.0));
    const float2 topUv = smaaUvOffset(uv, float2(0.0, -1.0));
    const float2 rightUv = smaaUvOffset(uv, float2(1.0, 0.0));
    const float2 bottomUv = smaaUvOffset(uv, float2(0.0, 1.0));
    const float2 leftLeftUv = smaaUvOffset(uv, float2(-2.0, 0.0));
    const float2 topTopUv = smaaUvOffset(uv, float2(0.0, -2.0));

    const float l = rec709Luminance(colourTexture.SampleLevel(smaaSampler, uv, 0).rgb);
    const float lLeft = rec709Luminance(colourTexture.SampleLevel(smaaSampler, leftUv, 0).rgb);
    const float lTop = rec709Luminance(colourTexture.SampleLevel(smaaSampler, topUv, 0).rgb);
    float4 delta;
    delta.xy = abs(l - float2(lLeft, lTop));
    float2 edges = step(threshold, delta.xy);
    if (dot(edges, float2(1.0, 1.0)) == 0.0) {
        edgesImage[pixel] = float4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    const float lRight = rec709Luminance(colourTexture.SampleLevel(smaaSampler, rightUv, 0).rgb);
    const float lBottom = rec709Luminance(colourTexture.SampleLevel(smaaSampler, bottomUv, 0).rgb);
    delta.zw = abs(l - float2(lRight, lBottom));
    float2 maxDelta = max(delta.xy, delta.zw);

    const float lLeftLeft =
        rec709Luminance(colourTexture.SampleLevel(smaaSampler, leftLeftUv, 0).rgb);
    const float lTopTop = rec709Luminance(colourTexture.SampleLevel(smaaSampler, topTopUv, 0).rgb);
    delta.zw = abs(float2(lLeft, lTop) - float2(lLeftLeft, lTopTop));
    maxDelta = max(maxDelta.xy, delta.zw);
    const float finalDelta = max(maxDelta.x, maxDelta.y);
    edges *= step(finalDelta, localContrastAdaptationFactor * delta.xy);
    edgesImage[pixel] = float4(edges, 0.0, 1.0);
}
