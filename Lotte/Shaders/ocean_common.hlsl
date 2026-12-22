// Shared ocean FFT stage code: the uniform block, the complex helpers and the CPU twins of
// `Lotte/GFX/LteOcean.hpp` (`tmaCorrection`, `jonswapSpectrum`, `directionalSpread`,
// `shortWavesFade`, `dispersion`, `dispersionDerivative`, `quantisedDispersion`,
// `initialSpectrumCoefficient`, `evolveSpectrum`).
//
// The reference model is Acerola's `FFTWater.compute` (MIT,
// https://github.com/GarrettGunnell/Water\)\; the hash and the random primitives are this tree's
// `procedural_noise.hlsl` twins of `EuphNoise` (`procCellRandom2D` == `cellRandom2D`).
#ifndef LOTTE_OCEAN_COMMON_HLSL
#define LOTTE_OCEAN_COMMON_HLSL

#include "procedural_noise.hlsl"

// One cascade's spectral shape, member for member with `Gfx::OceanSpectrumBlock` (32 bytes).
struct OceanSpectrumBlock {
    float4 shape; // x scale, y angle, z spreadBlend, w swell
    float4 waves; // x alpha, y peakOmega, z gamma, w shortWavesFade
};

// `Gfx::OceanFftBlock`, member for member (208 bytes).
struct OceanFftBlock {
    float4 ocean;   // x gravity, y depth, z lowCutoff, w highCutoff
    float4 timing;  // x frameTime, y repeatTime, z choppiness, w foam carry flag
    float4 foam;    // x foamDecay, y foamAdd, z foamThreshold, w foamBias
    uint4 layout;   // x size N, y cascades, z seed, w fft direction (0 rows, 1 columns)
    float4 patch;   // x patchSize of cascade 0, y foamDiffusion, z/w reserved
    OceanSpectrumBlock spectrum[4];
};
[[vk::binding(0, 2)]] cbuffer OceanBlock : register(b0) { OceanFftBlock ocean; };

float2 oceanComplexMultiply(float2 a, float2 b) {
    return float2(a.x * b.x - a.y * b.y, a.x * b.y + a.y * b.x);
}

float2 oceanComplexScale(float2 value, float scale) {
    return value * scale;
}

// One uniform hash sample; `oceanUniform(u, v, c, s)` is the CPU twin's seed arithmetic.
float oceanUniform(uint u, uint v, uint cascade, uint sample) {
    return procCellRandom2D(int(u), int(v), ocean.layout.z + cascade * 7919u + sample * 104729u);
}

float2 oceanBoxMuller(float u1, float u2) {
    const float radius = sqrt(-2.0 * log(max(u1, 1e-6)));
    const float theta = 6.283185307179586 * u2;
    return float2(radius * cos(theta), radius * sin(theta));
}

float oceanCascadePatchSize(uint cascade) {
    return max(ocean.patch.x, 1e-4) / float(1u << min(cascade, 16u));
}

float oceanTmaCorrection(float omega) {
    const float gravity = max(ocean.ocean.x, 1e-4);
    const float omegaH = omega * sqrt(max(ocean.ocean.y, 0.0) / gravity);
    if (omegaH <= 1.0) {
        return 0.5 * omegaH * omegaH;
    }
    if (omegaH < 2.0) {
        const float delta = 2.0 - omegaH;
        return 1.0 - 0.5 * delta * delta;
    }
    return 1.0;
}

float oceanJonswap(float omega, OceanSpectrumBlock spectrum) {
    if (!(omega > 0.0)) {
        return 0.0;
    }
    const float peak = max(spectrum.waves.y, 1e-4);
    const float sigma = omega <= peak ? 0.07 : 0.09;
    const float delta = omega - peak;
    const float exponent = -(delta * delta) / (2.0 * sigma * sigma * peak * peak);
    const float ratio = peak / omega;
    const float ratio2 = ratio * ratio;
    const float gravity = max(ocean.ocean.x, 1e-4);
    const float inverseOmega = 1.0 / omega;
    return spectrum.shape.x * oceanTmaCorrection(omega) * spectrum.waves.x * gravity * gravity
        * pow(inverseOmega, 5.0) * exp(-1.25 * ratio2 * ratio2)
        * pow(max(spectrum.waves.z, 1.0), exp(exponent));
}

float oceanCosineNormalisation(float s) {
    const float s2 = s * s;
    const float s3 = s2 * s;
    const float s4 = s3 * s;
    if (s < 5.0) {
        return -0.000564 * s4 + 0.00776 * s3 - 0.044 * s2 + 0.192 * s + 0.163;
    }
    return -4.80e-08 * s4 + 1.07e-05 * s3 - 9.53e-04 * s2 + 5.90e-02 * s + 3.93e-01;
}

float oceanDirectionalSpread(float theta, float omega, OceanSpectrumBlock spectrum) {
    const float peak = max(spectrum.waves.y, 1e-4);
    const float ratio = omega / peak;
    const float power = omega > peak ? 9.77 * pow(abs(ratio), -2.5) : 6.97 * pow(abs(ratio), 5.0);
    const float s = power + 16.0 * tanh(min(ratio, 20.0)) * spectrum.shape.w * spectrum.shape.w;
    const float cosine2s = oceanCosineNormalisation(s)
        * pow(abs(cos(0.5 * (theta - spectrum.shape.y))), 2.0 * s);
    const float cosine2 = (2.0 / 3.1415) * cos(theta) * cos(theta);
    return cosine2 + (cosine2s - cosine2) * spectrum.shape.z;
}

float oceanShortWavesFade(float kLength, OceanSpectrumBlock spectrum) {
    const float fade = spectrum.waves.w * kLength;
    return exp(-fade * fade);
}

float oceanDispersion(float kLength) {
    const float gravity = max(ocean.ocean.x, 1e-4);
    const float depth = max(ocean.ocean.y, 0.0);
    const float k = max(kLength, 0.0);
    return sqrt(gravity * k * tanh(min(k * depth, 20.0)));
}

float oceanDispersionDerivative(float kLength) {
    const float gravity = max(ocean.ocean.x, 1e-4);
    const float depth = max(ocean.ocean.y, 0.0);
    const float k = max(kLength, 0.0);
    const float kd = k * depth;
    const float th = tanh(min(kd, 20.0));
    const float ch = cosh(kd);
    const float omega = oceanDispersion(k);
    if (!(omega > 0.0) || isinf(ch)) {
        return 0.0;
    }
    const float sech2 = 1.0 / (ch * ch);
    return gravity * (depth * k * sech2 + th) / omega / 2.0;
}

float oceanQuantisedDispersion(float kLength) {
    const float repeat = max(ocean.timing.y, 1e-4);
    const float w0 = 6.283185307179586 / repeat;
    if (!(w0 > 0.0)) {
        return 0.0;
    }
    const float gravity = max(ocean.ocean.x, 1e-4);
    const float k = max(kLength, 0.0);
    return floor(sqrt(gravity * k) / w0) * w0;
}

float2 oceanInitialCoefficient(uint u, uint v, uint cascade) {
    const uint n = max(ocean.layout.x, 1u);
    const float halfN = 0.5 * float(n);
    const float deltaK = 6.283185307179586 / oceanCascadePatchSize(cascade);
    const float2 k = (float2(float(u), float(v)) - halfN) * deltaK;
    const float kLength = length(k);
    if (!(kLength > 1e-6) || kLength < ocean.ocean.z || kLength > ocean.ocean.w) {
        return float2(0.0, 0.0);
    }
    const OceanSpectrumBlock spectrum = ocean.spectrum[min(cascade, 3u)];
    const float2 gauss1 = oceanBoxMuller(oceanUniform(u, v, cascade, 0u),
                                         oceanUniform(u, v, cascade, 1u));
    const float2 gauss2 = oceanBoxMuller(oceanUniform(u, v, cascade, 2u),
                                         oceanUniform(u, v, cascade, 3u));
    const float omega = oceanDispersion(kLength);
    const float dOmega = oceanDispersionDerivative(kLength);
    const float theta = atan2(k.y, k.x);
    const float spectrumValue = max(0.0, oceanJonswap(omega, spectrum)
        * oceanDirectionalSpread(theta, omega, spectrum) * oceanShortWavesFade(kLength, spectrum));
    const float amplitude = sqrt(2.0 * spectrumValue * abs(dOmega) / kLength * deltaK * deltaK);
    if (isnan(amplitude) || isinf(amplitude)) {
        return float2(0.0, 0.0);
    }
    return float2(gauss2.x, gauss1.y) * amplitude;
}

// `Gfx::evolveSpectrum`: writes the packed displacement pair and slope pair for one wave vector.
void oceanEvolveTexel(float2 h0, float2 h0Conjugate, float2 k, float time,
                      out float4 outDisplacement, out float4 outSlope) {
    const float kLength = length(k);
    const float kMagRcp = kLength > 1e-4 ? 1.0 / kLength : 1.0;
    const float phase = oceanQuantisedDispersion(kLength) * time;
    const float2 euler = float2(cos(phase), sin(phase));
    const float2 htilde = oceanComplexMultiply(h0, euler)
        + oceanComplexMultiply(h0Conjugate, float2(euler.x, -euler.y));
    const float2 ih = float2(-htilde.y, htilde.x);
    const float2 displacementX = oceanComplexScale(ih, k.x * kMagRcp);
    const float2 displacementZ = oceanComplexScale(ih, k.y * kMagRcp);
    const float2 displacementY = htilde;
    const float2 displacementY_dx = oceanComplexScale(ih, k.x);
    const float2 displacementY_dz = oceanComplexScale(ih, k.y);
    const float2 displacementX_dx = oceanComplexScale(htilde, -k.x * k.x * kMagRcp);
    const float2 displacementZ_dz = oceanComplexScale(htilde, -k.y * k.y * kMagRcp);
    const float2 displacementZ_dx = oceanComplexScale(htilde, -k.x * k.y * kMagRcp);
    const float2 p0 = float2(displacementX.x - displacementZ.y, displacementX.y + displacementZ.x);
    const float2 p1 = float2(displacementY.x - displacementZ_dx.y, displacementY.y + displacementZ_dx.x);
    const float2 p2 = float2(displacementY_dx.x - displacementY_dz.y, displacementY_dx.y + displacementY_dz.x);
    const float2 p3 = float2(displacementX_dx.x - displacementZ_dz.y, displacementX_dx.y + displacementZ_dz.x);
    outDisplacement = float4(p0.x, p0.y, p1.x, p1.y);
    outSlope = float4(p2.x, p2.y, p3.x, p3.y);
}

#endif // LOTTE_OCEAN_COMMON_HLSL
