// Bounded depth-tested projected decal, mirroring `Gfx::decalLocal`.
[[vk::binding(0, 0)]] Texture2D<float4> sceneColour : register(t0);
[[vk::binding(1, 0)]] Texture2D<float> sceneDepth : register(t1);
[[vk::binding(2, 0)]] Texture2D<float4> decalTexture : register(t2);
[[vk::binding(0, 1)]] SamplerState decalSampler : register(s0);
[[vk::binding(1, 1)]] SamplerState decalMaterialSampler : register(s1);

[[vk::binding(0, 2)]] cbuffer DecalConstants : register(b0) {
    column_major float4x4 inverseViewProjection;
    column_major float4x4 worldToDecal;
    float4 parameters; // x opacity, y fade, z/w reserved
    float4 targetRect; // x/y one destination texel, z/w destination size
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
    const float2 uv = uv0;
    const float3 background = sceneColour.SampleLevel(decalSampler, uv, 0).rgb;
    const float depth = sceneDepth.SampleLevel(decalSampler, uv, 0);
    const float2 ndc = float2(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0);
    const float4 world = mul(inverseViewProjection, float4(ndc, depth, 1.0));
    const float3 worldPosition = world.xyz / max(world.w, 1e-6);
    const float3 local = mul(worldToDecal, float4(worldPosition, 1.0)).xyz;
    if (any(abs(local) > 1.0)) {
        destinationImage[pixel] = float4(background, 1.0); return;
    }
    const float2 decalUv = local.xy * 0.5 + 0.5;
    const float4 decal = decalTexture.SampleLevel(decalMaterialSampler, decalUv, 0);
    const float edge = saturate((1.0 - max(abs(local.x), abs(local.y))) / max(parameters.y, 1e-4));
    const float alpha = saturate(decal.a * parameters.x * edge);
    destinationImage[pixel] = float4(lerp(background, decal.rgb, alpha), 1.0);
}
