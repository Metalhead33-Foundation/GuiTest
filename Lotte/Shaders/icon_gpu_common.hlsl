// Shared parameter blocks and scalar helpers for the icon/SDF compute modules.
#ifndef ICON_GPU_COMMON_HLSL
#define ICON_GPU_COMMON_HLSL

struct IconRasterParams {
    float4 row0;       // pixels -> uv affine row 0: x coefficients, w unused
    float4 row1;       // pixels -> uv affine row 1
    float4 parameters; // x texelWidth, y texelHeight, z scale, w grow
    float4 extra;      // x msdfTrust, y outputWidth, z outputHeight, w distanceRange
    uint4 flags;       // x invert, y format (0 grey, 1 msdfa), z payloadWidth, w payloadHeight
};

struct IconPaintParams {
    float4 hi;           // rgb hi, w fill mode
    float4 lo;           // rgb lo, w blend mode
    float4 edge;         // rgb outline colour, w outlineWidth
    float4 rim;          // rgb rim colour, w rimWidth
    float4 shadow;       // rgb shadow colour, w bevelWidth
    float4 light;        // xyz light direction, w bevelStrength
    float4 halfVector;   // xyz half vector, w specular
    float4 materialTint; // rgb material tint, w gloss
    float4 innerGlow;    // rgb inner glow colour, w inner glow strength
    float4 params0;      // x opacity, y glossExponent, z metalness, w verticalGradient
    float4 params1;      // x maxDepth, y centreX, z centreY, w radialRadius
    float4 params2;      // x rampTop, y rampHeight, z innerGlowWidth, w unused
    uint4 region;        // x left, y top, z right, w bottom
    uint4 canvas;        // x width, y height, z/w reserved
};

float iconClamp01(float value) {
    return clamp(value, 0.0, 1.0);
}

float iconLerp(float a, float b, float t) {
    return a + (b - a) * t;
}

float3 iconLerp3(float3 a, float3 b, float t) {
    return a + (b - a) * t;
}

float iconSmoothStep(float edge0, float edge1, float value) {
    const float span = edge1 - edge0;
    if (span == 0.0) {
        return value < edge0 ? 0.0 : 1.0;
    }
    float t = (value - edge0) / span;
    t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
    return t * t * (3.0 - 2.0 * t);
}

#endif // ICON_GPU_COMMON_HLSL
