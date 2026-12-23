// One bloom mip step: a 2x2 area average of the previous level.
//
// The four taps sit half a source texel from the target pixel's centre, which for the chain's 2:1
// ratio are exactly the four source texel centres under that pixel - so this is an area average,
// not a bilinear guess. That distinction is the energy contract: an area average preserves the
// integral, which is what makes a bright square's total bloom output independent of the level count
// (`UnitTests '[bloom]'`).

[[vk::binding(0, 0)]] Texture2D<float4> levelTexture : register(t0);
[[vk::binding(0, 1)]] SamplerState bloomSampler : register(s0);

[[vk::binding(0, 2)]] cbuffer BloomConstants : register(b0) {
    float2 texelSize;
    float threshold;
    float softKnee;
    float weight;
    float pad0;
    float pad1;
    float pad2;
    float4 targetRect; // x/y one destination texel, z/w destination size (48 bytes)
};

[[vk::binding(0, 4)]] RWTexture2D<float4> destinationImage : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID) {
    const uint2 pixel = dispatchId.xy;
    const uint2 targetSize = uint2(targetRect.z + 0.5, targetRect.w + 0.5);
    if (pixel.x >= targetSize.x || pixel.y >= targetSize.y) {
        return;
    }
    const float2 uv0 = float2((pixel.x + 0.5) * targetRect.x, 1.0 - (pixel.y + 0.5) * targetRect.y);
    const float2 uv = float2(uv0.x, 1.0 - uv0.y);
    const float2 offset = texelSize * 0.5;
    const float3 topLeft = levelTexture.SampleLevel(bloomSampler, uv + float2(-offset.x, -offset.y), 0).rgb;
    const float3 topRight = levelTexture.SampleLevel(bloomSampler, uv + float2(offset.x, -offset.y), 0).rgb;
    const float3 bottomLeft = levelTexture.SampleLevel(bloomSampler, uv + float2(-offset.x, offset.y), 0).rgb;
    const float3 bottomRight = levelTexture.SampleLevel(bloomSampler, uv + float2(offset.x, offset.y), 0).rgb;
    destinationImage[pixel] = float4((topLeft + topRight + bottomLeft + bottomRight) * 0.25, 1.0);
}
