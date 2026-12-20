// Water surface vertex stage: the flat patch displaced by the summed FFT cascade fields and faded
// back to flat with distance (`Gfx::WaterPass`; model Acerola `FFTWater.shader`, MIT,
// https://github.com/GarrettGunnell/Water\). The displacement maps are the `RGBA32F` array
// `OceanFftPass` writes; layer `cascade` is the cascade, sampled at `worldXZ / patch_c`.
#include "water_common.hlsl"

[[vk::binding(14, 0)]] Texture2DArray<float4> displacementTextures : register(t14);
[[vk::binding(1, 1)]] SamplerState waterSampler : register(s1);

struct VsInput {
    [[vk::location(0)]] float3 position : POSITION;
};

struct VsOutput {
    float4 position : SV_Position;
    [[vk::location(0)]] float3 worldPosition : TEXCOORD0;
    [[vk::location(1)]] float fade : TEXCOORD1;
};

VsOutput main(VsInput input) {
    VsOutput output;
    const float3 flat = input.position;
    float3 displacement = float3(0.0, 0.0, 0.0);
    const uint cascades = min(water.counts.x, 4u);
    for (uint cascade = 0u; cascade < cascades; ++cascade) {
        const float2 uv = flat.xz * water.cascadeTiles[cascade];
        displacement += displacementTextures.SampleLevel(waterSampler, float3(uv, cascade), 0).xyz;
    }
    const float eyeDistance = length(flat - cameraPosition.xyz);
    const float fade = waterDisplacementFade(eyeDistance);
    const float3 world = flat + displacement * (water.displacement.x * fade);
    output.worldPosition = world;
    output.fade = fade;
    output.position = mul(viewProjection, float4(world, 1.0));
    return output;
}
