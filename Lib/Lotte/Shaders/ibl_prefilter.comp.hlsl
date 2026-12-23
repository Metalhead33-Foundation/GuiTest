// GPU GGX radiance prefilter: the compute twin of `Material::prefilterRadiance`.
//
// The destination array is bound at one mip level; `roughness` and `faceSize` are the level's
// values. The GGX importance-sampling formula is the CPU reference's formula, term for term.
#include "ibl_common.hlsl"

[[vk::binding(0, 0)]] TextureCube<float4> sourceCube : register(t0);
[[vk::binding(0, 1)]] SamplerState sourceSampler : register(s0);
[[vk::binding(0, 2)]] cbuffer IblConstants : register(b0) {
    uint faceSize;
    uint sampleCount;
    float roughness;
    float pad0;
};
[[vk::binding(0, 4)]] RWTexture2DArray<float4> destination : register(u0);

[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID) {
    const uint2 pixel = dispatchId.xy;
    const uint face = dispatchId.z;
    if (face >= 6u || pixel.x >= faceSize || pixel.y >= faceSize) {
        return;
    }
    const float2 uv = (float2(pixel) + 0.5) / float(faceSize);
    const float3 reflection = iblFaceDirection(face, uv);
    const float3 normal = reflection;
    float3 tangent;
    float3 bitangent;
    iblBasisFromNormal(normal, tangent, bitangent);

    const float alpha = max(roughness * roughness, 1e-4);
    const float alphaSquared = alpha * alpha;
    const uint samples = max(sampleCount, 1u);
    float3 sum = float3(0.0, 0.0, 0.0);
    float weightSum = 0.0;
    [loop] for (uint sample = 0u; sample < samples; ++sample) {
        const float2 xi = iblHammersley(sample, samples);
        const float phi = 2.0 * kIblPi * xi.x;
        const float cosTheta = sqrt(clamp(
            (1.0 - xi.y) / (1.0 + (alphaSquared - 1.0) * xi.y), 0.0, 1.0));
        const float sinTheta = sqrt(max(0.0, 1.0 - cosTheta * cosTheta));
        const float3 halfLocal = float3(sinTheta * cos(phi), sinTheta * sin(phi), cosTheta);
        const float3 halfVector = normalize(tangent * halfLocal.x + bitangent * halfLocal.y
            + normal * halfLocal.z);
        const float3 light = normalize(2.0 * dot(reflection, halfVector) * halfVector
            - reflection);
        const float nDotL = max(dot(normal, light), 0.0);
        if (nDotL <= 0.0) {
            continue;
        }
        sum += sourceCube.SampleLevel(sourceSampler, light, 0.0).rgb * nDotL;
        weightSum += nDotL;
    }
    const float3 result = weightSum > 0.0
        ? sum / weightSum
        : sourceCube.SampleLevel(sourceSampler, reflection, 0.0).rgb;
    destination[uint3(pixel, face)] = float4(result, 1.0);
}
