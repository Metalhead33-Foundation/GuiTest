// Tonemapping and colour grading for the composite pass.
//
// Input: the HDR scene target (`t0`), the optional 3D colour lookup table (`t1`, a Clut cube),
// and the grade constants. Output: display-referred colour, ready for the output encoding.
//
// Order matters and is the one §5.7 of docs/graphics/RENDERING_ROADMAP.md specifies:
// exposure -> tonemap -> LUT, because a grading table is built for display-referred values.

#include "luminance.hlsl"
#include "procedural_noise.hlsl"

[[vk::binding(0, 0)]] Texture2D<float4> sceneTexture : register(t0);
[[vk::binding(1, 0)]] Texture3D<float4> gradLut : register(t1);
[[vk::binding(2, 0)]] Texture2D<float4> exposureTexture : register(t2);
[[vk::binding(0, 1)]] SamplerState gradeSampler : register(s0);

[[vk::binding(0, 2)]] cbuffer GradeConstants : register(b0) {
    float exposure;
    float lutStrength;
    uint toneMap;
    uint lutEnabled;
    float flipV;          // 16
    float srgbEncode;     // 20: 1 applies the linear -> sRGB transfer curve
    float dither;         // 24: 1 applies the 4x4 ordered-dither threshold
    float grain;          // 28: film-grain amplitude, 0 disables
    float grainFrame;     // 32: frame seed for the interleaved-gradient grain
    float ditherMode;     // 36: 0 ordered table, 1 blue-noise threshold
    float autoExposure;   // 40: 1 multiplies exposureTexture.g into the exposure
    float ditherScale;    // 44: ordered table reciprocal (1/2047, or 1/8191 for a 10-bit target)
    float noiseStep;      // 48: blue-noise offset spacing (1/255, or 1/1023 for a 10-bit target)
    float gradePadding1;  // 52
    float gradePadding2;  // 56
    float gradePadding3;  // 60
    float4 targetRect;    // x/y one destination texel, z/w destination size (80 bytes)
};

[[vk::binding(0, 4)]] RWTexture2D<float4> destinationImage : register(u0);

float3 tonemapReinhard(float3 colour) {
    return colour / (1.0 + colour);
}

// Narkowicz's ACES fit, the usual game shortcut for the full ACES RRT+ODT chain.
float3 tonemapAces(float3 colour) {
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    return saturate((colour * (a * colour + b)) / (colour * (c * colour + d) + e));
}

// Hable's Uncharted 2 curve, normalised so white stays white.
float3 tonemapHable(float3 colour) {
    const float A = 0.15;
    const float B = 0.50;
    const float C = 0.10;
    const float D = 0.20;
    const float E = 0.02;
    const float F = 0.30;
    float3 curve = ((colour * (A * colour + C * B) + D * E) / (colour * (A * colour + B) + D * F)) - E / F;
    const float white = 11.2;
    const float3 whiteCurve = ((white * (A * white + C * B) + D * E) / (white * (A * white + B) + D * F)) - E / F;
    return curve / whiteCurve;
}

// Lottes-style filmic shoulder, matching `GradeSettings::shade` (`c * (1 + c/2) / (1 + c)`).
float3 tonemapLottes(float3 colour) {
    return colour * (float3(1.0, 1.0, 1.0) + colour * 0.5) / (float3(1.0, 1.0, 1.0) + colour);
}

// Uchimura's Gran Turismo curve, the twin of `uchimura` in `LteColorGrading.cpp`: a power toe T,
// a linear section L and an exponential shoulder S blended by the smooth weights w0/w1/w2.
// Published defaults: P 1, a 1, m 0.22 (middle grey), l 0.4, c 1.33, b 0.
float3 tonemapUchimura(float3 colour) {
    const float P = 1.0;
    const float a = 1.0;
    const float m = 0.22;
    const float l = 0.4;
    const float c = 1.33;
    const float b = 0.0;
    const float l0 = ((P - m) * l) / a;
    const float S0 = m + l0;
    const float S1 = m + a * l0;
    const float C2 = (a * P) / (P - S1);
    const float CP = -C2 / P;
    const float3 ones = float3(1.0, 1.0, 1.0);
    const float3 w0 = ones - smoothstep(float3(0.0, 0.0, 0.0), float3(m, m, m), colour);
    const float3 w2 = step(float3(S0, S0, S0), colour);
    const float3 w1 = ones - w0 - w2;
    const float3 toe = m * pow(max(colour / m, float3(0.0, 0.0, 0.0)), float3(c, c, c))
        + float3(b, b, b);
    const float3 linearPart = m + a * (colour - m);
    const float3 shoulder = P - (P - S1) * exp(CP * (colour - S0));
    return toe * w0 + linearPart * w1 + shoulder * w2;
}

float3 linearToSrgb(float3 linearValue) {
    const float3 value = saturate(linearValue);
    return float3(value.x <= 0.0031308 ? value.x * 12.92 : 1.055 * pow(value.x, 1.0 / 2.4) - 0.055,
                  value.y <= 0.0031308 ? value.y * 12.92 : 1.055 * pow(value.y, 1.0 / 2.4) - 0.055,
                  value.z <= 0.0031308 ? value.z * 12.92 : 1.055 * pow(value.z, 1.0 / 2.4) - 0.055);
}

// The 4x4 ordered-dither table from `Elv::Util::OrderedDither<std::uint8_t>` (scaled by the
// reciprocal the pixel path uses: 1/2047 for an 8-bit target, 1/8191 for a 10-bit one). The same
// table is walked by `GradeSettings::shade`, so a CPU test and the composite stay one arithmetic.
float3 orderedDither(float3 colour, int2 pixel) {
    static const float table[4][4] = {
        { 0.0, 8.0, -2.0, 10.0 },
        { 12.0, -4.0, 14.0, -6.0 },
        { -3.0, 11.0, -1.0, 9.0 },
        { 15.0, -7.0, 13.0, -5.0 }
    };
    const float threshold = table[pixel.y % 4][pixel.x % 4] * ditherScale;
    return saturate(colour + threshold);
}

// Blue-noise-style threshold, mirroring `Elv::Util::BlueNoiseDither`.
float blueNoiseThreshold(int2 pixel) {
    const float inner = 0.06711056 * float(pixel.x) + 0.00583715 * float(pixel.y);
    const float wrapped = inner - floor(inner);
    const float value = 52.9829189 * wrapped;
    return value - floor(value);
}

float3 blueNoiseDither(float3 colour, int2 pixel) {
    const float offset = (blueNoiseThreshold(pixel) - 0.5) * noiseStep;
    return saturate(colour + offset);
}

float3 filmGrain(float3 colour, int2 pixel, uint frame, float strength) {
    const float luminance = saturate(rec709Luminance(colour));
    const float amount = max(strength, 0.0) * (1.0 - luminance);
    if (amount <= 0.0) {
        return colour;
    }
    const float noise = procInterleavedGradientNoise(float2(pixel), frame);
    return saturate(colour + (noise - 0.5) * 2.0 * amount);
}

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID) {
    const uint2 pixel = dispatchId.xy;
    const uint2 targetSize = uint2(targetRect.z + 0.5, targetRect.w + 0.5);
    if (pixel.x >= targetSize.x || pixel.y >= targetSize.y) {
        return;
    }
    const float2 uv0 = float2((pixel.x + 0.5) * targetRect.x, 1.0 - (pixel.y + 0.5) * targetRect.y);
    float2 uv = uv0;
    if (flipV > 0.0) {
        // A y-down backend mirrors the picture; the triangle is symmetric, so the correction
        // belongs on the texture coordinate.
        uv.y = 1.0 - uv.y;
    }

    float exposureValue = exposure;
    if (autoExposure > 0.5) {
        // The 1x1 state image: r adapted luminance, g derived exposure (`AutoExposurePass`).
        exposureValue *= exposureTexture.SampleLevel(gradeSampler, float2(0.5, 0.5), 0).g;
    }
    float3 colour = sceneTexture.Sample(gradeSampler, uv).rgb * exposureValue;

    if (toneMap == 1) {
        colour = tonemapReinhard(colour);
    } else if (toneMap == 2) {
        colour = tonemapAces(colour);
    } else if (toneMap == 3) {
        colour = tonemapHable(colour);
    } else if (toneMap == 4) {
        colour = tonemapLottes(colour);
    } else if (toneMap == 5) {
        colour = tonemapUchimura(colour);
    }

    colour = saturate(colour);

    if (lutEnabled != 0) {
        // The cube edge comes from the texture, never from the caller: a size that disagrees
        // with the bound table would shift the whole grade by half a texel.
        uint width, height, depth;
        gradLut.GetDimensions(width, height, depth);
        const float lutSize = float(depth);
        if (lutSize > 1.0) {
            // A LUT's lattice point i is at c = i / (N - 1) (endpoints included), while the
            // hardware puts texel i at u = (i + 0.5) / N. The half-texel inset maps the
            // [0, 1] domain onto the texel-centre span, so the fetch lands on lattice
            // position c * (N - 1) - the same interpolation Clut::sample performs on the CPU.
            const float scale = (lutSize - 1.0) / lutSize;
            const float3 coordinate = colour * scale + 0.5 / lutSize;
            const float3 graded = gradLut.SampleLevel(gradeSampler, coordinate, 0).rgb;
            colour = lerp(colour, graded, saturate(lutStrength));
        }
    }

    if (srgbEncode > 0.5) {
        colour = linearToSrgb(colour);
    }
    if (grain > 0.0) {
        colour = filmGrain(colour, int2(pixel), uint(grainFrame + 0.5), grain);
    }
    if (dither > 0.5) {
        if (ditherMode > 0.5) {
            colour = blueNoiseDither(colour, int2(pixel));
        } else {
            colour = orderedDither(colour, int2(pixel));
        }
    }
    destinationImage[pixel] = float4(colour, 1.0);
}
