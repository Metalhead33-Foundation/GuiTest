// Shell-layer fragment stage: strand coverage, shell AO and PBR lighting of one shell layer.
//
// The coverage is `shellStrandCoverage` (`shell_common.hlsl`), the GPU twin of
// `Material::shellStrandCoverage`; a fragment with no coverage is discarded, and when the frame
// block turns hashed alpha on (`alphaTestParameters.x`, the forward pass's flag) the coverage
// drives `procInterleavedGradientNoise` instead of a hard cutoff. The lighting is
// `Material::shadePbr` (`LteShading.hpp`) transcribed with the shared `pbr_shading.hlsl`
// building blocks: one directional light plus the ambient term scaled by
// `shellAmbientOcclusion`, the CPU reference being `Material::shellShade`. Linear radiance out:
// gamma and the tonemap stay in the composite pass.
//
// The base colour map is the material's slot-0 texture (a 1x1 white fallback when the material has
// none); the shell texture is procedural, so no second texture asset is required.
#include "shell_common.hlsl"
#include "pbr_shading.hlsl"

// `Material::SurfaceConstants`, member for member (64 bytes): base-colour factor (rgb) and
// opacity (a), flags, surface parameters (x metallic, y roughness, z normal scale, w alpha cutoff)
// and emissive (rgb + strength).
struct SurfaceConstants {
    float4 baseColour;
    uint4 flags;
    float4 surfaceParameters;
    float4 emissive;
};
[[vk::binding(2, 2)]] cbuffer Surface : register(b2) { SurfaceConstants surface; };

[[vk::binding(0, 0)]] Texture2D<float4> baseColourTexture : register(t0);
[[vk::binding(0, 1)]] SamplerState shellSampler : register(s0);

struct VsOutput {
    float4 position : SV_Position;
    [[vk::location(0)]] float3 normal : NORMAL;
    [[vk::location(1)]] float3 worldPosition : TEXCOORD0;
    [[vk::location(2)]] float2 uv : TEXCOORD1;
    [[vk::location(3)]] float shellLayer : TEXCOORD2;
};

float4 main(VsOutput input) : SV_Target {
    const float layerCount = shell.shellAo.z;
    const float coverage = shellStrandCoverage(input.uv, input.shellLayer, layerCount);
    if (!(coverage > 0.0)) {
        discard;
    }
    if (alphaTestParameters.x > 0.5
        && procInterleavedGradientNoise(input.position.xy, uint(alphaTestParameters.y + 0.5))
               >= coverage) {
        discard;
    }

    const float4 baseSample = baseColourTexture.Sample(shellSampler, input.uv);
    const float3 albedo = saturate(srgbToLinear(baseSample.rgb) * surface.baseColour.rgb);
    const float metallic = saturate(surface.surfaceParameters.x);
    const float roughness = saturate(surface.surfaceParameters.y);
    const float3 n = normalize(input.normal);
    const float3 l = normalize(lightDirection.xyz);
    const float3 v = normalize(cameraPosition.xyz - input.worldPosition);
    const float3 h = normalize(v + l);
    const float nDotL = saturate(dot(n, l));
    const float nDotV = saturate(dot(n, v));
    const float nDotH = saturate(dot(n, h));
    const float vDotH = saturate(dot(v, h));
    const float alpha = ggxAlpha(roughness);
    const float3 f0 = lerp(float3(kDielectricF0, kDielectricF0, kDielectricF0), albedo, metallic);

    // Direct light: `(diffuse + specular) * (N·L * lightColour)` of `shadePbr`, with no shadow map.
    float3 direct = float3(0.0, 0.0, 0.0);
    if (nDotL > 0.0 && nDotV > 0.0) {
        const float3 f = fresnelSchlick(vDotH, f0);
        const float3 specular = f * (distributionGgx(nDotH, alpha)
            * visibilitySmithGgx(nDotV, nDotL, alpha));
        const float3 diffuse = (float3(1.0, 1.0, 1.0) - f) * (1.0 - metallic) * albedo * kPiInverse;
        direct = (diffuse + specular) * (nDotL * lightColour.rgb);
    }
    // Ambient: `albedo * (1 - metallic) * ambient` scaled by the shell AO (`shellShade`).
    const float ambientOcclusion = shellAmbientOcclusion(input.shellLayer, layerCount);
    const float3 ambientRadiance = albedo * (1.0 - metallic) * ambient.rgb * ambientOcclusion;
    return float4(direct + ambientRadiance, 1.0);
}
