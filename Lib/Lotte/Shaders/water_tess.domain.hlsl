// Water surface tessellation domain (tess-evaluation) stage: barycentric interpolation of the
// subdivided triangle patch followed by the exact same FFT cascade displacement and distance fade
// as `water.vert.hlsl`, emitting the identical `VsOutput` consumed by `water.frag.hlsl` and
// `water_surface.frag.hlsl`.
#include "water_common.hlsl"

[[vk::binding(14, 0)]] Texture2DArray<float4> displacementTextures : register(t14);
[[vk::binding(1, 1)]] SamplerState waterSampler : register(s1);

struct HsPoint {
    [[vk::location(0)]] float3 position : POSITION;
};

struct PatchConstants {
    float edges[3] : SV_TessFactor;
    float inside : SV_InsideTessFactor;
};

struct DsOutput {
    float4 position : SV_Position;
    [[vk::location(0)]] float3 worldPosition : TEXCOORD0;
    [[vk::location(1)]] float fade : TEXCOORD1;
    [[vk::location(2)]] float2 surfaceXZ : TEXCOORD2;
};

[domain("tri")]
DsOutput main(PatchConstants constants, float3 uvw : SV_DomainLocation,
        const OutputPatch<HsPoint, 3> patch) {
    DsOutput output;
    const float3 flat = uvw.x * patch[0].position
                      + uvw.y * patch[1].position
                      + uvw.z * patch[2].position;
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
