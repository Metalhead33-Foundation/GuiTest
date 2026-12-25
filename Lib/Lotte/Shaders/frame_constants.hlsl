// `Gfx::FrameUniforms` (`Lotte/GFX/LteForwardPass.hpp`), member for member (2912 bytes): the block
// `frameUniformsOf(camera, lights)` fills and the shell and grass pass-level shaders upload.
// Included by `shell_common.hlsl`, `grass.vert.hlsl` and `grass.frag.hlsl` so the layout exists
// once; `lambert.vert`/`lambert.frag` still carry their own copies from before the include.
#ifndef LOTTE_FRAME_CONSTANTS_HLSL
#define LOTTE_FRAME_CONSTANTS_HLSL

[[vk::binding(0, 2)]] cbuffer FrameConstants : register(b0) {
    column_major float4x4 viewProjection;
    column_major float4x4 lightViewProjection;
    column_major float4x4 lightViewProjection1;
    column_major float4x4 lightViewProjection2;
    float4 lightDirection;      // xyz: direction towards the light, world space
    float4 lightColour;         // rgb: radiance along lightDirection
    float4 ambient;             // rgb: radiance added regardless of orientation
    float4 cameraPosition;      // xyz: eye position, world space
    float4 shadowParameters;    // x enabled, y one texel, z normal bias, w slope bias
    float4 shadowCascadeSplits; // x/y first/second far, z count, w blend band fraction
    column_major float4x4 spotViewProjection;
    float4 spotShadowParameters;
    float4 fogParameters;
    float4 environmentParameters;
    column_major float4x4 pointViewProjection[6];
    float4 pointShadowParameters;
    float4 alphaTestParameters; // x hashed-alpha enabled, y frame seed, z object-space hash, w its cell size
    float4 worldOrigin;         // xyz floating-origin translation added back to local positions
    float4 probeBoundsMin;      // xyz probe grid minimum, w 1 when a probe grid is bound
    float4 probeBoundsMax;      // xyz probe grid maximum
    float4 probeCounts;         // xyz probe counts; a zero count disables the probe lookup
    float4 shadowAtlas;         // x/y cascade atlas columns/rows, z spot columns, w point columns
    float4 shadowQuality;       // x PCF grid size, y spot rows, z point rows, w filter mode
    float4 shadowFilterParameters; // PCSS: lightSize, blockerRadius, samples, maxPenumbra; VSM: minVariance, bleed
    float4 spotShadowArrayParameters[4]; // slot: enabled, one texel, normal bias, light index
    column_major float4x4 spotShadowViewProjections[4];
    float4 pointShadowArrayParameters[4]; // slot: enabled, one texel, normal bias, light index
    column_major float4x4 pointShadowViewProjections[24];
};

#endif // LOTTE_FRAME_CONSTANTS_HLSL
