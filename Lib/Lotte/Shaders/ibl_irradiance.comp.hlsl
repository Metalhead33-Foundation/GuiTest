// GPU irradiance convolution: the compute twin of `Material::convolveIrradiance`.
//
// Writes `E(n) / pi` into one layer per cube face. The cosine-weighted Hammersley grid is the
// same one the CPU reference walks, so the white-furnace property is preserved.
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
    const float3 normal = iblFaceDirection(face, uv);
    float3 tangent;
    float3 bitangent;
    iblBasisFromNormal(normal, tangent, bitangent);

    const uint requested = max(sampleCount, 1u);
    const uint side = max(1u, uint(ceil(sqrt(float(requested)))));
    const float samples = float(side * side);
    float3 sum = float3(0.0, 0.0, 0.0);
    [loop] for (uint j = 0u; j < side; ++j) {
        [loop] for (uint i = 0u; i < side; ++i) {
            const float xi = (float(i) + 0.5) / float(side);
            const float yj = (float(j) + 0.5) / float(side);
            const float phi = 2.0 * kIblPi * xi;
            const float cosTheta = sqrt(max(0.0, 1.0 - yj));
            const float sinTheta = sqrt(clamp(yj, 0.0, 1.0));
            const float3 local = float3(sinTheta * cos(phi), sinTheta * sin(phi), cosTheta);
            const float3 direction = normalize(tangent * local.x + bitangent * local.y
                + normal * local.z);
            sum += sourceCube.SampleLevel(sourceSampler, direction, 0.0).rgb;
        }
    }
    destination[uint3(pixel, face)] = float4(sum / samples, 1.0);
}
