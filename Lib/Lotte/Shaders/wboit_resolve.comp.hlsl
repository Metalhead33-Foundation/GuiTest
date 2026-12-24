// Weighted-blended OIT resolve, mirroring `Material::compositeWeightedBlended`.
//
// Three inputs: the opaque background, the emit target's attachment 0 (premultiplied weighted
// colour in `rgb`, revealage in `a`) and attachment 1 (`R16F`, the weight sum the colour divides
// by). One layer needs no moment: the mean depth only matters when layers have to be sorted.
[[vk::binding(0, 0)]] Texture2D<float4> backgroundTexture : register(t0);
[[vk::binding(1, 0)]] Texture2D<float4> accumulationTexture : register(t1);
[[vk::binding(2, 0)]] Texture2D<float4> weightTexture : register(t2);
[[vk::binding(0, 1)]] SamplerState wboitSampler : register(s0);

[[vk::binding(0, 2)]] cbuffer WboitConstants : register(b0) {
    float flipV;
    float targetTexelX;
    float targetTexelY;
    float layerCount; // 16 bytes, matching WboitPass::Uniforms (`1` for this single-layer path)
};

[[vk::binding(0, 4)]] RWTexture2D<float4> destinationImage : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID) {
    const uint2 pixel = dispatchId.xy;
    const float2 targetTexel = float2(targetTexelX, targetTexelY);
    const uint2 targetSize = uint2(round(1.0 / max(targetTexel, float2(1e-6, 1e-6))));
    if (pixel.x >= targetSize.x || pixel.y >= targetSize.y) {
        return;
    }
    const float2 uv0 = float2((pixel.x + 0.5) * targetTexel.x, 1.0 - (pixel.y + 0.5) * targetTexel.y);
    const float2 uv = flipV > 0.5 ? float2(uv0.x, 1.0 - uv0.y) : uv0;
    const float4 background = backgroundTexture.SampleLevel(wboitSampler, uv, 0);
    const float4 accumulation = accumulationTexture.SampleLevel(wboitSampler, uv, 0);
    const float weight = weightTexture.SampleLevel(wboitSampler, uv, 0).r;
    if (weight <= 1e-5) {
        destinationImage[pixel] = float4(background.rgb, 1.0);
        return;
    }
    const float alpha = 1.0 - saturate(accumulation.a);
    const float3 weighted = accumulation.rgb / weight;
    destinationImage[pixel] = float4(lerp(background.rgb, weighted, alpha), 1.0);
}
