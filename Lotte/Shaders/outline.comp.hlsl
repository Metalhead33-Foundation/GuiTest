// Selection-outline composite, mirroring `outlineMaskEdge` + `compositeOutline` in `GFX/
// LteOutlinePass.hpp`.
//
// `outlineMask` marks the selected geometry's visible fragments (its mask pass depth-tests
// against the scene depth, so occluded pixels are clear). A set pixel whose neighbourhood within
// `thickness` contains a clear pixel is the inner silhouette boundary; it is blended toward
// `outlineColour.rgb` by `outlineColour.a`. Clear pixels and interior pixels copy the scene colour
// unchanged. Out-of-bounds mask reads count as clear, the same rule the CPU reference applies.
[[vk::binding(0, 0)]] Texture2D<float4> sceneColour : register(t0);
[[vk::binding(1, 0)]] Texture2D<float4> outlineMask : register(t1);
[[vk::binding(0, 1)]] SamplerState outlineSampler : register(s0);

[[vk::binding(0, 2)]] cbuffer OutlineConstants : register(b0) {
    float flipV;
    float targetTexelX;
    float targetTexelY;
    float thickness;
    float4 outlineColour; // rgb linear tint, a opacity
};

[[vk::binding(0, 4)]] RWTexture2D<float4> destinationImage : register(u0);

// Top-left pixel centre to the sampled texture uv, with the backend's row flip.
float2 sampleUvOf(int2 pixel) {
    const float2 uv0 = float2((float(pixel.x) + 0.5) * targetTexelX,
                              1.0 - (float(pixel.y) + 0.5) * targetTexelY);
    return flipV > 0.5 ? float2(uv0.x, 1.0 - uv0.y) : uv0;
}

float maskAt(int2 pixel, int2 size) {
    if (pixel.x < 0 || pixel.y < 0 || pixel.x >= size.x || pixel.y >= size.y) {
        return 0.0;
    }
    return outlineMask.SampleLevel(outlineSampler, sampleUvOf(pixel), 0).r;
}

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID) {
    const uint2 pixel = dispatchId.xy;
    const int2 size = int2(round(1.0 / max(float2(targetTexelX, targetTexelY),
                                           float2(1e-6, 1e-6))));
    if (int(pixel.x) >= size.x || int(pixel.y) >= size.y) {
        return;
    }
    const float3 scene =
        sceneColour.SampleLevel(outlineSampler, sampleUvOf(int2(pixel)), 0).rgb;
    float3 result = scene;
    if (maskAt(int2(pixel), size) > 0.5) {
        const int radius = clamp(int(round(thickness)), 1, 4);
        bool edge = false;
        for (int dy = -radius; dy <= radius && !edge; ++dy) {
            for (int dx = -radius; dx <= radius; ++dx) {
                if (dx == 0 && dy == 0) {
                    continue;
                }
                if (maskAt(int2(pixel) + int2(dx, dy), size) <= 0.5) {
                    edge = true;
                    break;
                }
            }
        }
        if (edge) {
            result = lerp(scene, outlineColour.rgb, saturate(outlineColour.a));
        }
    }
    destinationImage[pixel] = float4(result, 1.0);
}
