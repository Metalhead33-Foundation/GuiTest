// Shared HLSL transcription of the `EuphNoise` primitives the procedural recipes use.
// Included by `procedural_material.comp.hlsl`; `ShaderGen` passes `-I` for this directory.
#ifndef PROCEDURAL_NOISE_HLSL
#define PROCEDURAL_NOISE_HLSL

static const float PROC_PI = 3.141592653589793;

uint procHashUints(uint a, uint b, uint seed) {
    uint h = a * 0x9E3779B1u ^ (b * 0x85EBCA77u + seed);
    h ^= h >> 16;
    h *= 0x7feb352du;
    h ^= h >> 15;
    h *= 0x846ca68bu;
    h ^= h >> 16;
    return h;
}

float procHashToUnit(uint hash) {
    return float(hash >> 8) * (1.0 / 16777216.0);
}

float procFastFloor(float x) {
    const int truncated = int(x);
    return float(x > 0.0 ? truncated : truncated - 1);
}

float procLerp(float a, float b, float t) {
    return a + (b - a) * t;
}

float3 procLerp3(float3 a, float3 b, float t) {
    return a + (b - a) * t;
}

float procSmoothStep(float edge0, float edge1, float value) {
    const float span = edge1 - edge0;
    if (span == 0.0) {
        return value < edge0 ? 0.0 : 1.0;
    }
    float t = (value - edge0) / span;
    t = t < 0.0 ? 0.0 : (t > 1.0 ? 1.0 : t);
    return t * t * (3.0 - 2.0 * t);
}

float2 procRotated(float2 position, float angle) {
    const float cosine = cos(angle);
    const float sine = sin(angle);
    return float2(position.x * cosine + position.y * sine,
                  -position.x * sine + position.y * cosine);
}

float procGradientDot(uint hash, float offsetX, float offsetY) {
    const float2 directions[8] = {
        float2(1.0, 0.0), float2(-1.0, 0.0), float2(0.0, 1.0), float2(0.0, -1.0),
        float2(0.70710678, 0.70710678), float2(-0.70710678, 0.70710678),
        float2(0.70710678, -0.70710678), float2(-0.70710678, -0.70710678)
    };
    const float2 direction = directions[hash & 7u];
    return direction.x * offsetX + direction.y * offsetY;
}

float procLatticeGradient2D(float x, float y, uint seed) {
    const float xi = procFastFloor(x);
    const float yi = procFastFloor(y);
    const float fx = x - xi;
    const float fy = y - yi;
    const uint x0 = uint(int(xi));
    const uint y0 = uint(int(yi));
    const float n00 = procGradientDot(procHashUints(x0, y0, seed), fx, fy);
    const float n10 = procGradientDot(procHashUints(x0 + 1u, y0, seed), fx - 1.0, fy);
    const float n01 = procGradientDot(procHashUints(x0, y0 + 1u, seed), fx, fy - 1.0);
    const float n11 = procGradientDot(procHashUints(x0 + 1u, y0 + 1u, seed), fx - 1.0, fy - 1.0);
    const float u = fx * fx * fx * (fx * (fx * 6.0 - 15.0) + 10.0);
    const float v = fy * fy * fy * (fy * (fy * 6.0 - 15.0) + 10.0);
    const float value = procLerp(procLerp(n00, n10, u), procLerp(n01, n11, u), v);
    const float unit = clamp(value * 0.70710678 + 0.5, 0.0, 1.0);
    return unit;
}

float procLatticeGradientFbm2D(float x, float y, uint seed, uint octaves,
                               float rotation, float lacunarity) {
    const float ratio = lacunarity > 1.0 ? lacunarity : 2.03;
    const float rotationCosine = cos(rotation);
    const float rotationSine = sin(rotation);
    float sum = 0.0;
    float amplitude = 0.5;
    float normalisation = 0.0;
    for (uint octave = 0u; octave < octaves; ++octave) {
        sum += amplitude * procLatticeGradient2D(x, y, seed + octave * 101u);
        normalisation += amplitude;
        const float nextX = (x * rotationCosine - y * rotationSine) * ratio + 7.1;
        const float nextY = (x * rotationSine + y * rotationCosine) * ratio - 3.7;
        x = nextX;
        y = nextY;
        amplitude *= 0.5;
    }
    return normalisation > 0.0 ? sum / normalisation : 0.0;
}

float procFbm(float2 position, uint seed, uint octaves) {
    return procLatticeGradientFbm2D(position.x, position.y, seed, octaves, 0.5, 2.03);
}

float procDetail(float2 position, uint seed) {
    return procLatticeGradient2D(position.x, position.y, seed);
}

float procCellRandom2D(int cellX, int cellY, uint seed) {
    return procHashToUnit(procHashUints(uint(cellX), uint(cellY), seed));
}

// `Euph::Util::Noise::cellRandom3D`: the 3D sibling of `procCellRandom2D`. X and Z fold into one
// hash word, Y is the other, the same fold the CPU function performs.
float procCellRandom3D(int cellX, int cellY, int cellZ, uint seed) {
    const uint folded = uint(cellX) * 0x9E3779B1u ^ uint(cellZ) * 0x85EBCA77u;
    return procHashToUnit(procHashUints(folded, uint(cellY), seed));
}

float procCellHash(float2 position, float scale, uint seed) {
    const int cellX = int(floor(position.x * scale));
    const int cellY = int(floor(position.y * scale));
    return procCellRandom2D(cellX, cellY, seed);
}

// Interleaved-gradient noise, the HLSL twin of `Material::interleavedGradientNoise`
// (`Lotte/Material/LteTransparency.hpp`): a deterministic animated [0, 1) value per pixel. Used by
// the forward shader's hashed-alpha path, the grading pass's blue-noise dither and the shell
// layer coverage.
float procInterleavedGradientNoise(float2 screenPosition, uint frame) {
    const float frameOffset = float(frame % 64u) * 0.61803398875;
    const float inner = 0.06711056 * screenPosition.x + 0.00583715 * screenPosition.y + frameOffset;
    const float wrapped = inner - floor(inner);
    const float value = 52.9829189 * wrapped;
    return value - floor(value);
}

// `Material::kHashedAlphaCoarseRatio` / `kHashedAlphaSeed` (`Lotte/Material/LteTransparency.hpp`).
static const float kHashedAlphaCoarseRatio = 4.0;
static const uint kHashedAlphaCoarseSeed = 0x9e3779b9u;

// Object-space, two-scale hashed-alpha noise, the HLSL twin of `Material::objectSpaceNoise`:
// a fine lattice at `cellSize` and a coarse one `kHashedAlphaCoarseRatio` times larger, summed
// modulo one. Nothing reads the screen position or the frame index, so a static object's stipple
// is stable with no temporal history - the hashed-alpha answer that needs no TAA.
float procObjectSpaceNoise(float3 objectPosition, float cellSize) {
    const float inverse = 1.0 / max(cellSize, 1e-6);
    const float3 scaled = objectPosition * inverse;
    const int3 fine = int3(floor(scaled));
    const int3 coarse = int3(floor(scaled / kHashedAlphaCoarseRatio));
    const float sum = procCellRandom3D(fine.x, fine.y, fine.z, 0u)
        + procCellRandom3D(coarse.x, coarse.y, coarse.z, kHashedAlphaCoarseSeed);
    return sum - floor(sum);
}

// `Material::kStochasticMaxSamples` (`Lotte/Material/LteTransparency.hpp`).
static const uint kStochasticMaxSamples = 32u;

// One sample's stochastic transparency coverage decision, the HLSL twin of
// `Material::stochasticCoverage`: the probe (`coverage_probe.frag.hlsl`) runs once per sample and
// asks this whether its sample is covered. `floor(alpha * samples + noise)` samples are claimed -
// the expectation is exactly `alpha * samples` and never off by one - rotated by a per-pixel
// constant so the subset is not always the low bits.
bool procStochasticCoverageBit(float alpha, uint sampleIndex, uint sampleCount,
                               float2 screenPosition, uint frame) {
    const uint samples = clamp(sampleCount, 1u, kStochasticMaxSamples);
    if (sampleIndex >= samples) {
        return false;
    }
    const float coverage = saturate(alpha);
    if (coverage >= 1.0) {
        return true;
    }
    if (!(coverage > 0.0)) {
        return false;
    }
    const float noise = procInterleavedGradientNoise(screenPosition, frame);
    const uint count = min(samples, uint(coverage * float(samples) + noise));
    const uint rotation = uint(procInterleavedGradientNoise(screenPosition, 0u) * float(samples))
        % samples;
    const uint offset = (sampleIndex + samples - rotation) % samples;
    return offset < count;
}

float procSineWave(float phase) {
    return 0.5 - 0.5 * cos(phase * 2.0 * PROC_PI);
}

float procTriangleWave(float phase) {
    const float fraction = phase - floor(phase);
    return fraction < 0.5 ? fraction * 2.0 : 2.0 - fraction * 2.0;
}

#endif // PROCEDURAL_NOISE_HLSL
