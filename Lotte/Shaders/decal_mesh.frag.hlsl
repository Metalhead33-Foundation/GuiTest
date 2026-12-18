// Mesh-decal fragment stage: samples the decal texture and scales alpha by the opacity parameter.
[[vk::binding(0, 0)]] Texture2D<float4> decalTexture : register(t0);
[[vk::binding(0, 1)]] SamplerState decalSampler : register(s0);
[[vk::binding(0, 0)]] cbuffer DecalMeshConstants : register(b0) {
    column_major float4x4 viewProjection;
    float4 parameters;
};

struct VsOutput {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

float4 main(VsOutput input) : SV_Target {
    const float4 texel = decalTexture.Sample(decalSampler, input.uv);
    return float4(texel.rgb, saturate(texel.a * parameters.x));
}
