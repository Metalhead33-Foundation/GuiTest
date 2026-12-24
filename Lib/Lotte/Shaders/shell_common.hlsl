// Shared shell-texturing stage code: the frame and shell blocks plus the CPU-twin formulas of
// `Lotte/Material/LteShell.hpp`.
//
// Included by `shell.vert.hlsl` and `shell.frag.hlsl`. The formulas mirror `shellLayerHeight`,
// `shellStrandSeed` (via `procCellHash`), `shellStrandCoverage` and `shellAmbientOcclusion` term
// for term; `UnitTests '[shell][material]'` pins the CPU side and `[shading][shader]` checks the
// cross-compiled GLSL. Acerola's strand mask is the reference
// (<https://github.com/GarrettGunnell/Shell-Texturing>); the lighting is `pbr_shading.hlsl`.
#ifndef LOTTE_SHELL_COMMON_HLSL
#define LOTTE_SHELL_COMMON_HLSL

#include "procedural_noise.hlsl"

#include "frame_constants.hlsl"

// `Gfx::ShellPass`'s ShellUniforms, member for member (64 bytes).
struct ShellConstants {
    float4 shellShape;     // x thickness, y heightAttenuation, z curvature, w displacementStrength
    float4 shellStrand;    // x density, y noiseMin, z noiseMax, w strandThickness
    float4 shellAo;        // x aoAttenuation, y aoBias, z layerCount, w reserved
    float4 shellDirection; // xyz curvature displacement direction (world), w reserved
};
[[vk::binding(1, 2)]] cbuffer ShellBlock : register(b1) { ShellConstants shell; };

// `shellLayerHeight`: pow(t, heightAttenuation) of t = layer / (layerCount - 1); 0 at layer 0.
float shellLayerHeight(float layer, float layerCount) {
    if (layerCount <= 1.0 || layer <= 0.0) {
        return 0.0;
    }
    const float t = saturate(min(layer, layerCount - 1.0) / max(layerCount - 1.0, 1.0));
    return pow(t, max(shell.shellShape.y, 0.0));
}

// `shellStrandCoverage`: a radial ramp from 1 at the cell centre to 0 at the strand radius. Layer 0
// (the base mesh) is always covered, `radius <= 0` (the strand has ended at this height) is not.
float shellStrandCoverage(float2 uv, float layer, float layerCount) {
    if (layerCount <= 0.0) {
        return 0.0;
    }
    if (layer <= 0.0 || layerCount <= 1.0) {
        return 1.0;
    }
    if (!(shell.shellStrand.x > 0.0)) {
        return 0.0;
    }
    const float height = shellLayerHeight(layer, layerCount);
    const float rand01 = saturate(procCellHash(uv, shell.shellStrand.x, 0u));
    const float strand = shell.shellStrand.y + (shell.shellStrand.z - shell.shellStrand.y) * rand01;
    const float radius = max(shell.shellStrand.w, 0.0) * (strand - height);
    if (!(radius > 0.0)) {
        return 0.0;
    }
    const float2 cell = uv * shell.shellStrand.x;
    const float2 local = cell - floor(cell);
    const float distance = length(local * 2.0 - 1.0);
    return saturate((radius - distance) / radius);
}

// `shellAmbientOcclusion`: saturate(pow(h, aoAttenuation) + aoBias), dark at the base.
float shellAmbientOcclusion(float layer, float layerCount) {
    const float height = shellLayerHeight(layer, layerCount);
    return saturate(pow(height, max(shell.shellAo.x, 0.0)) + shell.shellAo.y);
}

// `shellBentNormal`: normalize(normal + tip * strength * h), with the tip the component of
// `shellDirection` perpendicular to the normal. `shell.shellAo.w` carries the strength (0 keeps
// the geometric normal); the base layer (h == 0) always keeps it.
float3 shellBentNormal(float3 normal, float layer, float layerCount) {
    const float strength = max(shell.shellAo.w, 0.0);
    if (strength <= 0.0 || layerCount <= 1.0) {
        return normal;
    }
    const float height = shellLayerHeight(layer, layerCount);
    const float3 direction = shell.shellDirection.xyz;
    const float3 tip = direction - normal * dot(normal, direction);
    const float tipLength = length(tip);
    if (!(height > 0.0) || !(tipLength > 1e-6)) {
        return normal;
    }
    const float3 bent = normal + (tip / tipLength) * (strength * height);
    const float bentLength = length(bent);
    return bentLength > 1e-6 ? bent / bentLength : normal;
}

#endif // LOTTE_SHELL_COMMON_HLSL
