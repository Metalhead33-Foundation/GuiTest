// The one-pass AA resolve (`Lotte::Gfx::smaaResolve`).
//
// A morphological resolve over the display-referred image: find the largest absolute luma
// difference between the centre and its four direct neighbours, normalise it by the neighbourhood's
// luma range, and blend towards that neighbour by `clamp01(difference / range) * maxBlend`. A flat
// neighbourhood (`range <= threshold`) returns the centre bit for bit, which is what keeps the pass
// from softening texture detail.
//
// This is MLAA's single-pass form, not full SMAA. `docs/graphics/RENDERING_ROADMAP.md` §5.7 asks for
// "one AA"; the precomputed area/search textures of full SMAA are three passes and a quality tier,
// and `GFX/LtePostChain.hpp` says so rather than letting the class name claim more than it does.

#include "luminance.hlsl"

[[vk::binding(0, 0)]] Texture2D<float4> colourTexture : register(t0);
[[vk::binding(0, 1)]] SamplerState resolveSampler : register(s0);

[[vk::binding(0, 2)]] cbuffer SmaaConstants : register(b0) {
    float2 texelSize;
    float threshold;
    float maxBlend;
    float flipV;     // 1 on a y-down backend; the triangle is symmetric, the sampling is not
    float pad0;
    float pad1;
    float pad2; // 32 bytes, matching SmaaPass::Uniforms
};

[[vk::binding(0, 4)]] RWTexture2D<float4> destinationImage : register(u0);

float luma(float3 colour) {
    return rec709Luminance(colour);
}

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

    const float3 centre = colourTexture.SampleLevel(resolveSampler, uv, 0).rgb;
    const float centreLuma = luma(centre);

    static const float2 offsets[4] = { float2(-1.0, 0.0), float2(1.0, 0.0),
                                       float2(0.0, -1.0), float2(0.0, 1.0) };
    float minimum = centreLuma;
    float maximum = centreLuma;
    float largest = 0.0;
    float3 partner = centre;
    [unroll] for (int i = 0; i < 4; ++i) {
        const float3 neighbour =
            colourTexture.SampleLevel(resolveSampler, uv + offsets[i] * texelSize, 0).rgb;
        const float neighbourLuma = luma(neighbour);
        minimum = min(minimum, neighbourLuma);
        maximum = max(maximum, neighbourLuma);
        const float difference = abs(neighbourLuma - centreLuma);
        if (difference > largest) {
            largest = difference;
            partner = neighbour;
        }
    }

    const float range = maximum - minimum;
    if (range <= threshold || largest <= 0.0) {
        destinationImage[pixel] = float4(centre, 1.0);
        return;
    }
    const float weight = clamp(largest / range, 0.0, 1.0) * clamp(maxBlend, 0.0, 0.5);
    destinationImage[pixel] = float4(lerp(centre, partner, weight), 1.0);
}
