[[vk::binding(0, 0)]] Texture2D<float4> guiTexture : register(t0);
[[vk::binding(0, 1)]] SamplerState guiSampler : register(s0);

struct VsOutput {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
    float4 color : COLOR;
};

float4 main(VsOutput input) : SV_Target {
    return guiTexture.Sample(guiSampler, input.uv) * input.color;
}
