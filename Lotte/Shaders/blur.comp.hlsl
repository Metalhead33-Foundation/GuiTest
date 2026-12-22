// Separable box/Gaussian blur, matching `Lotte::Gfx::blurImage`.
//
// One dispatch is horizontal or vertical; the caller brackets it with the destination storage
// image and the per-pass block. Edges are clamped by the sampler, which is the same boundary
// rule the CPU reference uses.
//
// The destination texel `(x, y)` corresponds to the vertex stage's attribute uv `(x + 0.5) / W`
// and `1 - (y + 0.5) / H` at that screen texel, so `uv0` reproduces the previous fullscreen
// pass's `input.uv` bit for bit; the existing `flipV` correction then applies unchanged.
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

[[vk::binding(0, 4)]] RWTexture2D<float4> destinationImage : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID) {
    const uint2 pixel = dispatchId.xy;
    const uint2 targetSize = uint2(round(1.0 / max(texelSize, float2(1e-6, 1e-6))));
    if (pixel.x >= targetSize.x || pixel.y >= targetSize.y) {
        return;
    }
    const float2 uv0 = float2((pixel.x + 0.5) * texelSize.x, 1.0 - (pixel.y + 0.5) * texelSize.y);
    float2 uv = uv0;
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
    destinationImage[pixel] = float4(sum / max(weightSum, 1e-5), 1.0);
}
