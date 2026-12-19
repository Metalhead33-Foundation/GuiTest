// Weighted-blended OIT resolve, mirroring `Material::compositeWeightedBlended`.
[[vk::binding(0, 0)]] Texture2D<float4> backgroundTexture : register(t0);
[[vk::binding(1, 0)]] Texture2D<float4> accumulationTexture : register(t1);
[[vk::binding(2, 0)]] Texture2D<float4> revealageTexture : register(t2);
[[vk::binding(0, 1)]] SamplerState wboitSampler : register(s0);

[[vk::binding(0, 2)]] cbuffer WboitConstants : register(b0) {
    float flipV;
    float wboitPadding0;
    float wboitPadding1;
    float wboitPadding2;
};

struct VsOutput {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

float4 main(VsOutput input) : SV_Target {
    const float2 uv = flipV > 0.5 ? float2(input.uv.x, 1.0 - input.uv.y) : input.uv;
    const float4 background = backgroundTexture.SampleLevel(wboitSampler, uv, 0);
    const float4 accumulation = accumulationTexture.SampleLevel(wboitSampler, uv, 0);
    const float revealage = saturate(revealageTexture.SampleLevel(wboitSampler, uv, 0).r);
    if (accumulation.a <= 1e-5) {
        return float4(background.rgb, 1.0);
    }
    const float alpha = 1.0 - revealage;
    const float3 weighted = accumulation.rgb / accumulation.a;
    return float4(lerp(background.rgb, weighted, alpha), 1.0);
}
