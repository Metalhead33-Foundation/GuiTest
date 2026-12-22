// GPU split-sum BRDF LUT: the compute twin of `Material::generateBrdfLut`.
//
// x is perceptual roughness, y is `N dot V`; the output is `(scale, bias, 0, 1)` and shares
// `visibilitySmithGgx` with the forward shader through `pbr_shading.hlsl`.
#include "ibl_common.hlsl"
#include "pbr_shading.hlsl"

[[vk::binding(0, 2)]] cbuffer IblConstants : register(b0) {
    uint faceSize;
    uint sampleCount;
    float roughness;
    float pad0;
};
[[vk::binding(0, 4)]] RWTexture2D<float4> destination : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID) {
    const uint2 pixel = dispatchId.xy;
    if (pixel.x >= faceSize || pixel.y >= faceSize) {
        return;
    }
    const float nDotV = max((float(pixel.y) + 0.5) / float(faceSize), 1e-4);
    const float sampledRoughness = (float(pixel.x) + 0.5) / float(faceSize);
    const float3 view = float3(sqrt(max(0.0, 1.0 - nDotV * nDotV)), 0.0, nDotV);
    const float alpha = max(sampledRoughness * sampledRoughness, 1e-4);
    const float alphaSquared = alpha * alpha;
    const uint samples = max(sampleCount, 1u);
    float2 sum = float2(0.0, 0.0);
    [loop] for (uint sample = 0u; sample < samples; ++sample) {
        const float2 xi = iblHammersley(sample, samples);
        const float phi = 2.0 * kIblPi * xi.x;
        const float cosTheta = sqrt(clamp(
            (1.0 - xi.y) / (1.0 + (alphaSquared - 1.0) * xi.y), 0.0, 1.0));
        const float sinTheta = sqrt(max(0.0, 1.0 - cosTheta * cosTheta));
        const float3 halfVector = float3(sinTheta * cos(phi), sinTheta * sin(phi), cosTheta);
        const float3 light = 2.0 * dot(view, halfVector) * halfVector - view;
        const float nDotL = light.z;
        const float nDotH = max(halfVector.z, 0.0);
        if (nDotL <= 0.0 || nDotH <= 0.0) {
            continue;
        }
        const float vDotH = max(dot(view, halfVector), 0.0);
        const float visibility = visibilitySmithGgx(nDotV, nDotL, alpha);
        const float weight = visibility * 4.0 * nDotL * vDotH / nDotH;
        const float fresnel = pow(1.0 - vDotH, 5.0);
        sum.x += (1.0 - fresnel) * weight;
        sum.y += fresnel * weight;
    }
    const float2 brdf = sum / float(samples);
    destination[pixel] = float4(brdf, 0.0, 1.0);
}
