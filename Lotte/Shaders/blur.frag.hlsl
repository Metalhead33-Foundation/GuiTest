// Separable box/Gaussian blur, matching `Lotte::Gfx::blurImage`.
//
// One pass is horizontal or vertical; the caller brackets it with the destination render target.
// Edges are clamped by the sampler, which is the same boundary rule the CPU reference uses.

[[vk::binding(0, 0)]] Texture2D<float4> colourTexture : register(t0);
[[vk::binding(0, 1)]] SamplerState blurSampler : register(s0);

[[vk::binding(0, 2)]] cbuffer BlurConstants : register(b0) {
    float2 texelSize;
    float radius;
    float sigma;
    float kind;       // 0 box, 1 Gaussian
    float direction;  // 0 horizontal, 1 vertical
    float flipV;      // 1 on a y-down backend
    float padding;
};

struct VsOutput {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

float4 main(VsOutput input) : SV_Target {
    float2 uv = input.uv;
    if (flipV > 0.0) {
        uv.y = 1.0 - uv.y;
    }
    const float2 axis = direction > 0.5 ? float2(0.0, texelSize.y) : float2(texelSize.x, 0.0);
    const int tapRadius = clamp(int(radius + 0.5), 0, 15);
    const float safeSigma = max(sigma, 1e-4);
    float3 sum = float3(0.0, 0.0, 0.0);
    float weightSum = 0.0;
    for (int i = -tapRadius; i <= tapRadius; ++i) {
        float weight = 1.0;
        if (kind > 0.5) {
            weight = exp(-float(i * i) / (2.0 * safeSigma * safeSigma));
        }
        sum += colourTexture.SampleLevel(blurSampler, uv + axis * float(i), 0).rgb * weight;
        weightSum += weight;
    }
    return float4(sum / max(weightSum, 1e-5), 1.0);
}
