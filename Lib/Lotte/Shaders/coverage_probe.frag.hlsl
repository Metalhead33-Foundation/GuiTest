// Stochastic transparency coverage probe: a forward surface fragment that decides per *sample*
// whether the surface covers it and writes that through `SV_Coverage` (`gl_SampleMask` in the GL
// family) instead of blending or discarding the whole pixel. On a multisampled colour target the
// resolve then averages the surface in proportion to its alpha - stochastic transparency with no
// sort, no layer and no history. `SV_SampleIndex` makes the fragment run once per sample: the
// sample variables are core on GLES 3.2 and GL 4.x, and KaldiGL turns `GL_SAMPLE_SHADING` on for
// a program that uses them (desktop GL needs the state; ES 3.2 derives it from the builtins).
//
// Vertex stage: `lambert.vert`; `VsOutput` below is that module's output, location for location.
// Inputs: the frame block (`b0`), the surface block (`b1`, base colour and opacity), the base
// colour map at slot 0 and the probe block (`b6`: x sample count, y frame seed, z/w reserved).
// The per-sample decision is the shader twin of `Material::stochasticCoverage`
// (`Lotte/Material/LteTransparency.hpp`).
#include "frame_constants.hlsl"
#include "pbr_shading.hlsl"
#include "procedural_noise.hlsl"

// `Material::SurfaceConstants`, member for member (64 bytes): base-colour factor (rgb) and opacity
// (a), flags, surface parameters (x metallic, y roughness, z normal scale, w alpha cutoff) and
// emissive (rgb + strength).
struct SurfaceConstants {
    float4 baseColour;
    uint4 flags;
    float4 surfaceParameters;
    float4 emissive;
};
[[vk::binding(1, 2)]] cbuffer Surface : register(b1) { SurfaceConstants surface; };

// `CoverageProbeConstants`: x sample count of the target, y frame seed, z/w reserved.
[[vk::binding(6, 2)]] cbuffer CoverageProbe : register(b6) {
    uint4 coverageProbeInfo;
};

[[vk::binding(0, 0)]] Texture2D<float4> baseColourTexture : register(t0);
[[vk::binding(0, 1)]] SamplerState coverageSampler : register(s0);

// `lambert.vert.hlsl`'s output, location for location (the object-space position included).
struct VsOutput {
    float4 position : SV_Position;
    float3 normal : TEXCOORD0;
    float4 colour : TEXCOORD1;
    float3 worldPosition : TEXCOORD2;
    float2 uv : TEXCOORD3;
    float4 tangent : TEXCOORD4;
    float2 uv1 : TEXCOORD5;
    float3 objectPosition : TEXCOORD6;
};

struct CoverageProbeOutput {
    float4 colour : SV_Target0;
    uint coverage : SV_Coverage;
};

CoverageProbeOutput main(VsOutput input, uint sampleIndex : SV_SampleIndex) {
    const float4 baseSample = baseColourTexture.Sample(coverageSampler, input.uv);
    const float alpha = saturate(surface.baseColour.a * baseSample.a * input.colour.a);
    CoverageProbeOutput output;
    output.colour = float4(srgbToLinear(baseSample.rgb) * surface.baseColour.rgb
        * input.colour.rgb, 1.0);
    // The mask bit of this sample: `1 << sampleIndex` keeps it, `0` rejects just this sample.
    output.coverage = procStochasticCoverageBit(alpha, sampleIndex, coverageProbeInfo.x,
        input.position.xy, coverageProbeInfo.y)
        ? (1u << sampleIndex) : 0u;
    return output;
}
