// Water surface vertex stage: the flat patch displaced by the summed FFT cascade fields and faded
// back to flat with distance (`Gfx::WaterPass`; model Acerola `FFTWater.shader`, MIT,
// https://github.com/GarrettGunnell/Water\). The displacement maps are the `RGBA32F` array
// `OceanFftPass` writes; layer `cascade` is the cascade, sampled at `worldXZ / patch_c`.
//
// Each cascade is read at its filtered mip level: the mesh is displaced from a fixed vertex
// lattice, so a cascade whose texel is finer than that lattice is read at `cascade + bias` mips
// down, where the filtered level matches the lattice (bias = log2(vertex spacing / texel_0)). A
// cascade sampled at level 0 on a coarser lattice aliases into slowly rotating moire - the
// stretched, flipping triangles the unfiltered vertex stage produced.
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
    // The undisplaced parameter coordinates. The cascade fields are defined on this lattice; the
    // fragment stage samples them here, while `worldPosition` (displaced) is what the view,
    // light and shadow directions use - see `FFTWater.shader`'s `g.uv` vs `g.worldPos`.
    [[vk::location(2)]] float2 surfaceXZ : TEXCOORD2;
};

VsOutput main(VsInput input) {
    VsOutput output;
    const float3 flat = input.position;
    float3 displacement = float3(0.0, 0.0, 0.0);
    const uint cascades = min(water.counts.x, 4u);
    for (uint cascade = 0u; cascade < cascades; ++cascade) {
        const float2 uv = flat.xz * water.cascadeTiles[cascade];
        const float lod = max(float(cascade) + water.displacement.w, 0.0);
        displacement += displacementTextures.SampleLevel(waterSampler, float3(uv, cascade), lod).xyz;
    }
    const float eyeDistance = length(flat - cameraPosition.xyz);
    const float fade = waterDisplacementFade(eyeDistance);
    const float3 world = flat + displacement * (water.displacement.x * fade);
    output.worldPosition = world;
    output.fade = fade;
    output.surfaceXZ = flat.xz;
    output.position = mul(viewProjection, float4(world, 1.0));
    return output;
}
