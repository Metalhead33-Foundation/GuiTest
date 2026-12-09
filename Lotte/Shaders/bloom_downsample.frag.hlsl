// One bloom mip step: a 2x2 area average of the previous level.
//
// The four taps sit half a source texel from the target pixel's centre, which for the chain's 2:1
// ratio are exactly the four source texel centres under that pixel - so this is an area average,
// not a bilinear guess. That distinction is the energy contract: an area average preserves the
// integral, which is what makes a bright square's total bloom output independent of the level count
// (`UnitTests '[bloom]'`).

[[vk::binding(0, 0)]] Texture2D<float4> levelTexture : register(t0);
[[vk::binding(0, 1)]] SamplerState bloomSampler : register(s0);

cbuffer BloomConstants : register(b0) {
    float2 texelSize;
    float threshold;
    float softKnee;
    float weight;
    float pad0;
    float pad1;
    float pad2; // 32 bytes, matching Gfx::BloomUniforms
};

struct VsOutput {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

float4 main(VsOutput input) : SV_Target {
    const float2 offset = texelSize * 0.5;
    const float3 topLeft = levelTexture.SampleLevel(bloomSampler, input.uv + float2(-offset.x, -offset.y), 0).rgb;
    const float3 topRight = levelTexture.SampleLevel(bloomSampler, input.uv + float2(offset.x, -offset.y), 0).rgb;
    const float3 bottomLeft = levelTexture.SampleLevel(bloomSampler, input.uv + float2(-offset.x, offset.y), 0).rgb;
    const float3 bottomRight = levelTexture.SampleLevel(bloomSampler, input.uv + float2(offset.x, offset.y), 0).rgb;
    return float4((topLeft + topRight + bottomLeft + bottomRight) * 0.25, 1.0);
}
