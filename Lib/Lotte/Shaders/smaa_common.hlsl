// Shared SMAA 1x constants, uniform block and lookup helpers.
//
// Ported from the reference SMAA implementation by Jorge Jimenez et al.
// (https://github.com/iryoku/smaa, MIT licence); the precomputed AreaTex/SearchTex
// data is embedded in `GFX/LteSmaaTableData.inc`. This is the luma-edge SMAA 1x
// path: three compute passes (edge, weights, blend), no predication or temporal
// subsampling.
#ifndef LOTTE_SMAA_COMMON_HLSL
#define LOTTE_SMAA_COMMON_HLSL

#define SMAA_AREATEX_MAX_DISTANCE 16.0
#define SMAA_AREATEX_MAX_DISTANCE_DIAG 20.0
#define SMAA_AREATEX_PIXEL_SIZE (1.0 / float2(160.0, 560.0))
#define SMAA_AREATEX_SUBTEX_SIZE (1.0 / 7.0)
#define SMAA_SEARCHTEX_SIZE float2(66.0, 33.0)
#define SMAA_SEARCHTEX_PACKED_SIZE float2(64.0, 16.0)

// 48 bytes, matching `SmaaPass::Uniforms` in GFX/LtePostChain.hpp.
[[vk::binding(0, 2)]] cbuffer SmaaConstants : register(b0) {
    float2 texelSize;
    float flipV;       // 1 on the y-down compute convention used by the post chain
    float blendScale;  // 1 at the default maxBlend (0.5); lower scales the final blend
    float threshold;
    float localContrastAdaptationFactor;
    float cornerRounding;
    float pad0;
    uint maxSearchSteps;
    uint maxSearchStepsDiagonal;
    uint pad1;
    uint pad2;
};

// The texture origin of the post-chain images: a pixel centre mapped to [0, 1] with
// the same flip rule the previous one-pass SMAA shader used.
float2 smaaPixelUv(uint2 pixel) {
    const float2 uv0 = float2((pixel.x + 0.5) * texelSize.x,
                              1.0 - (pixel.y + 0.5) * texelSize.y);
    return float2(uv0.x, flipV > 0.5 ? 1.0 - uv0.y : uv0.y);
}

float2 smaaUvOffset(float2 uv, float2 offsetPixels) {
    return uv + offsetPixels * texelSize;
}

float2 smaaDecodeDiagBilinearAccess(float2 e) {
    e.x = e.x * abs(5.0 * e.x - 5.0 * 0.75);
    e.y = e.y * abs(5.0 * e.y - 5.0 * 0.75);
    return round(e);
}

float4 smaaDecodeDiagBilinearAccess(float4 e) {
    e.rb = e.rb * abs(5.0 * e.rb - 5.0 * 0.75);
    return round(e);
}

#endif // LOTTE_SMAA_COMMON_HLSL
