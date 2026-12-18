// Shared parameter blocks and scalar helpers for the icon/SDF compute modules.
#ifndef ICON_GPU_COMMON_HLSL
#define ICON_GPU_COMMON_HLSL

struct IconRasterParams {
    float4 row0;       // pixels -> uv affine row 0: x coefficients, w unused
    float4 row1;       // pixels -> uv affine row 1
    float4 parameters; // x texelWidth, y texelHeight, z scale, w grow
    float4 extra;      // x msdfTrust, y outputWidth, z outputHeight, w distanceRange
    uint4 flags;       // x invert, y format (0 grey, 1 msdfa), z payloadWidth, w payloadHeight
    uint4 payloadOffset; // x texel offset into the shared payload buffer
};

struct IconMergeParams {
    uint4 size; // x width, y height, z mode (0 union / 1 subtract), w unused
    float4 params; // mode-specific (clamp copy limit)
};

struct IconShiftParams {
    uint4 size;  // x width, y height, z/w unused
    float4 offset; // xy shift in pixels
};

struct IconContextParams {
    uint4 size;  // x width, y height, z/w unused
    float4 style; // x reach, y bevelWidth, z/w unused
};

struct IconBlurParams {
    uint4 size;   // x width, y height, z radius, w horizontal (1 = X, 0 = Y)
};

struct IconCoverageParams {
    uint4 size;  // x width, y height, z mode (0 overwrite, 1 max), w unused
    float4 grow; // x grow distance
};

struct IconEdtParams {
    uint4 size;  // x width, y height, z mode (0 init, 1 row, 2 column, 3 finish), w unused
    float4 limit; // x saturation limit
};

struct IconCompositeParams {
    float4 colour; // rgb constant colour, w opacity
    uint4 flags;   // x mode (0 over, 1 add, 2 screen, 3 over colour buffer, 4 colour+alpha),
                   // y hasClip, z/w unused
};

struct IconMaterialParams {
    uint4 meta;     // x kind, y seed, z crackOffset, w crackSize
    float4 colour0; // dark / deep
    float4 colour1; // mid / bright
    float4 colour2; // light
    float4 colour3; // frost
    float4 params0; // stone: angle, streak, crack, wear
    float4 params1; // stone: wearWidth, scale, microAmplitude, brightness
    float4 params2; // gem depth / spare
    float4 params3; // stone: frost rgb, pad
};

struct IconLayerPaintParams {
    float4 hi;          // rgb hi, w fill mode
    float4 lo;          // rgb lo, w blend mode
    float4 edge;        // rgb edge, w outlineWidth
    float4 rim;         // rgb rim, w rimWidth
    float4 shadow;      // rgb shadowColour, w shadowOpacity
    float4 shadowParams;// xy offset, z softness, w bevelWidth
    float4 glow;        // rgb glowColour, w glowWidth
    float4 glowParams;  // x glowStrength, y glowFalloff, z extrusionDepth, w opacity
    float4 extrusion;   // rgb extrusionColour, w bevelStrength
    float4 light;       // xyz light, w glossExponent
    float4 halfVector;  // xyz half, w specular
    float4 materialTint;// rgb tint, w gloss
    float4 innerGlow;   // rgb inner glow colour, w innerGlowStrength
    float4 pattern;     // rgb pattern colour, w pattern flags
    float4 params0;     // x maxDepth, y centreX, z centreY, w radialRadius
    float4 params1;     // x rampTop, y rampHeight, z innerGlowWidth, w patternLines
    float4 params2;     // x left, y top, z right, w bottom
    float4 params3;     // x metalness, y verticalGradient, z extrusionDir.x, w extrusionDir.y
    uint4 canvas;       // x width, y height, z/w unused
    uint4 flags;        // x materialFill, y paintPattern, z hasMaterial, w unused
};

struct IconCubeFaceParams {
    uint4 size;     // x side, y seed, z face kind (0 front, 1 top, 2 flank), w unused
    float4 stoneDark;
    float4 stoneLight;
};

struct IconCubeDishParams {
    uint4 size;     // x faceSide, y dishField width, z dishField height, w mode (0 coverage, 1 soft, 2 deep)
    float4 paletteDish;
    float4 params;  // x px, y faceSide, z/w unused
};

struct IconCubeRaycastParams {
    uint4 sizes;      // x output, y faceSide, z smallSide, w supersample
    float4 rotation0;
    float4 rotation1;
    float4 rotation2;
    float4 inverse0;
    float4 inverse1;
    float4 inverse2;
    float4 camera;    // x scale, y centreX, z centreY, w unused
    float4 light;     // xyz light, w cubeBevel
    float4 halfVector;// xyz half, w cubeGlowStrength
    float4 direction; // xyz direction, w cubeShadowStrength
    float4 paletteGlow;// rgb glow, w unused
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

float iconRemainder(float value, float divisor) {
    return value - round(value / divisor) * divisor;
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
