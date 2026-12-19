// Bounded depth-tested projected decal, mirroring `Gfx::decalLocal`.
[[vk::binding(0, 0)]] Texture2D<float4> sceneColour : register(t0);
[[vk::binding(1, 0)]] Texture2D<float> sceneDepth : register(t1);
[[vk::binding(2, 0)]] Texture2D<float4> decalTexture : register(t2);
[[vk::binding(0, 1)]] SamplerState decalSampler : register(s0);

[[vk::binding(0, 2)]] cbuffer DecalConstants : register(b0) {
    column_major float4x4 inverseViewProjection;
    column_major float4x4 worldToDecal;
    float4 parameters; // x opacity, y fade, z/w reserved
};

struct VsOutput {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

float4 main(VsOutput input) : SV_Target {
    const float2 uv = input.uv;
    const float3 background = sceneColour.SampleLevel(decalSampler, uv, 0).rgb;
    const float depth = sceneDepth.SampleLevel(decalSampler, uv, 0);
    const float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    const float4 world = mul(inverseViewProjection, float4(ndc, depth, 1.0));
    const float3 worldPosition = world.xyz / max(world.w, 1e-6);
    const float3 local = mul(worldToDecal, float4(worldPosition, 1.0)).xyz;
    if (any(abs(local) > 1.0)) {
        return float4(background, 1.0);
    }
    const float2 decalUv = local.xy * 0.5 + 0.5;
    const float4 decal = decalTexture.SampleLevel(decalSampler, decalUv, 0);
    const float edge = saturate((1.0 - max(abs(local.x), abs(local.y))) / max(parameters.y, 1e-4));
    const float alpha = saturate(decal.a * parameters.x * edge);
    return float4(lerp(background, decal.rgb, alpha), 1.0);
}
