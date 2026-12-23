// Water surface prepass fragment stage: the meso world normal (encoded `normal * 0.5 + 0.5`) the
// screen-space reflection pass marches from.
//
// `Gfx::WaterPass::recordSurface` draws the same displaced grid as the shading pass into a small
// colour + depth target before the reflection resolve: the colour target carries this normal and
// the depth attachment carries the surface depth, so `ssr.comp.hlsl` can trace from the water
// pixels against the opaque scene's depth and colour. The normal is built exactly like
// `water.frag.hlsl`'s (`waterNormalFromSlopes(slopes * water.normal.x, depthWeight)`), from the
// same mip-filtered slope samples, so the reflection matches the shaded surface.
#include "water_common.hlsl"

[[vk::binding(15, 0)]] Texture2DArray<float2> slopeTextures : register(t15);
[[vk::binding(1, 1)]] SamplerState waterSampler : register(s1);

struct VsOutput {
    float4 position : SV_Position;
    [[vk::location(0)]] float3 worldPosition : TEXCOORD0;
    [[vk::location(1)]] float fade : TEXCOORD1;
    [[vk::location(2)]] float2 surfaceXZ : TEXCOORD2;
};

float4 main(VsOutput input) : SV_Target {
    const uint cascades = min(water.counts.x, 4u);
    float2 slopes = float2(0.0, 0.0);
    for (uint cascade = 0u; cascade < cascades; ++cascade) {
        // Undisplaced parameter coordinates, exactly as `water.frag.hlsl` samples them.
        const float2 uv = input.surfaceXZ * water.cascadeTiles[cascade];
        slopes += slopeTextures.Sample(waterSampler, float3(uv, cascade)).xy;
    }
    const float depthWeight = waterDepthWeight(input.fade, water.normal.y);
    const float3 normal = waterNormalFromSlopes(slopes * water.normal.x, depthWeight);
    return float4(normal * 0.5 + 0.5, 1.0);
}
