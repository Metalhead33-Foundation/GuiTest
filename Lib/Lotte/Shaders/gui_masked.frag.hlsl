[[vk::binding(0, 0)]] Texture2D<float4> contentTex : register(t0);
[[vk::binding(1, 0)]] Texture2D<float4> maskTex : register(t1);
[[vk::binding(0, 1)]] SamplerState guiSampler : register(s0);

struct VsOutput {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
    float2 maskUv : TEXCOORD1;
    float4 color : COLOR;
    float4 maskParams : TEXCOORD2;
    float2 localPos : TEXCOORD3;
};

float4 main(VsOutput input) : SV_Target {
    float4 content = contentTex.Sample(guiSampler, input.uv) * input.color;
    float maskMode = input.maskParams.z;
    float maskAlpha = 1.0;

    if (maskMode < 0.5) {
        maskAlpha = maskTex.Sample(guiSampler, input.maskUv).a;
    } else if (maskMode < 1.5) {
        float2 halfSize = max(input.maskParams.xy, float2(1.0, 1.0));
        float2 norm = input.localPos / halfSize;
        float dist = (length(norm) - 1.0) * min(halfSize.x, halfSize.y);
        maskAlpha = saturate(0.5 - dist);
    } else {
        float2 halfSize = max(input.maskParams.xy, float2(1.0, 1.0));
        float r = clamp(input.maskParams.w, 0.0, min(halfSize.x, halfSize.y));
        float2 q = abs(input.localPos) - halfSize + r;
        float dist = length(max(q, float2(0.0, 0.0))) + min(max(q.x, q.y), 0.0) - r;
        maskAlpha = saturate(0.5 - dist);
    }

    return float4(content.rgb, content.a * maskAlpha);
}
