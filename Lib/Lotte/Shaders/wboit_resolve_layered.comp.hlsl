// Weighted-blended OIT layered resolve, mirroring `Material::compositeLayeredWeightedBlended`.
//
// One background texture and three textures per layer (up to `Material::kWboitMaxLayers = 3`):
// the layer target's attachment 0 (weighted colour / revealage), attachment 1 (`R16F`, the weight
// sum) and attachment 2 (`R16F`, the weighted depth moment). Non-empty layers are sorted by mean
// depth (`moment / weight`) and composited back to front with the same `lerp(background,
// weighted, 1 - revealage)` `wboit_resolve.comp.hlsl` applies to one bucket; empty layers are
// skipped. `WboitPass::record` selects this module when the pass owns more than one layer.
[[vk::binding(0, 0)]] Texture2D<float4> backgroundTexture : register(t0);
[[vk::binding(1, 0)]] Texture2D<float4> accumulation0 : register(t1);
[[vk::binding(2, 0)]] Texture2D<float4> weight0 : register(t2);
[[vk::binding(3, 0)]] Texture2D<float4> depthMoment0 : register(t3);
[[vk::binding(4, 0)]] Texture2D<float4> accumulation1 : register(t4);
[[vk::binding(5, 0)]] Texture2D<float4> weight1 : register(t5);
[[vk::binding(6, 0)]] Texture2D<float4> depthMoment1 : register(t6);
[[vk::binding(7, 0)]] Texture2D<float4> accumulation2 : register(t7);
[[vk::binding(8, 0)]] Texture2D<float4> weight2 : register(t8);
[[vk::binding(9, 0)]] Texture2D<float4> depthMoment2 : register(t9);
[[vk::binding(0, 1)]] SamplerState wboitSampler : register(s0);

[[vk::binding(0, 2)]] cbuffer WboitConstants : register(b0) {
    float flipV;
    float targetTexelX;
    float targetTexelY;
    float layerCount;
};

[[vk::binding(0, 4)]] RWTexture2D<float4> destinationImage : register(u0);

struct LayerData {
    float3 colour;
    float alpha;
    float depth;
    bool valid;
};

void loadLayer(uint layer, float2 uv, out LayerData data) {
    data.colour = float3(0.0, 0.0, 0.0);
    data.alpha = 0.0;
    data.depth = 0.0;
    data.valid = false;
    float4 accumulation = float4(0.0, 0.0, 0.0, 1.0);
    float weight = 0.0;
    float moment = 0.0;
    if (layer == 0u) {
        accumulation = accumulation0.SampleLevel(wboitSampler, uv, 0);
        weight = weight0.SampleLevel(wboitSampler, uv, 0).r;
        moment = depthMoment0.SampleLevel(wboitSampler, uv, 0).r;
    } else if (layer == 1u) {
        accumulation = accumulation1.SampleLevel(wboitSampler, uv, 0);
        weight = weight1.SampleLevel(wboitSampler, uv, 0).r;
        moment = depthMoment1.SampleLevel(wboitSampler, uv, 0).r;
    } else if (layer == 2u) {
        accumulation = accumulation2.SampleLevel(wboitSampler, uv, 0);
        weight = weight2.SampleLevel(wboitSampler, uv, 0).r;
        moment = depthMoment2.SampleLevel(wboitSampler, uv, 0).r;
    }
    if (!(weight > 1e-5)) {
        return;
    }
    data.colour = accumulation.rgb / weight;
    data.alpha = 1.0 - saturate(accumulation.a);
    data.depth = moment / weight;
    data.valid = true;
}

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
    const float3 background = backgroundTexture.SampleLevel(wboitSampler, uv, 0).rgb;
    const uint activeLayers = min(uint(max(layerCount, 0.0) + 0.5), 3u);
    LayerData layers[3];
    bool used[3] = { false, false, false };
    for (uint layer = 0u; layer < 3u; ++layer) {
        loadLayer(layer, uv, layers[layer]);
    }
    float3 result = background;
    for (uint step = 0u; step < 3u; ++step) {
        if (step >= activeLayers) {
            break;
        }
        uint best = 3u;
        float bestDepth = -1.0;
        for (uint layer = 0u; layer < 3u; ++layer) {
            if (layer >= activeLayers || used[layer] || !layers[layer].valid) {
                continue;
            }
            if (layers[layer].depth > bestDepth) {
                bestDepth = layers[layer].depth;
                best = layer;
            }
        }
        if (best >= 3u) {
            break;
        }
        result = lerp(result, layers[best].colour, layers[best].alpha);
        used[best] = true;
    }
    destinationImage[pixel] = float4(result, 1.0);
}
