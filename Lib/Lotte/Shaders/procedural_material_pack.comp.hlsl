// Packs the two-float4 procedural sample buffer into forward-material textures.
// Base colour is sRGB-encoded because `lambert.frag.hlsl` decodes base-colour textures.
//
// Binding convention (KaldiVK/README.md): storage images live in set 4, storage buffers in
// set 3; the portable slot number is the binding within each set.
[[vk::binding(0, 4)]] RWTexture2D<float4> baseColourTexture : register(u0);
[[vk::binding(1, 4)]] RWTexture2D<float4> metallicRoughnessTexture : register(u1);
[[vk::binding(2, 4)]] RWTexture2D<float4> normalTexture : register(u2);
[[vk::binding(3, 4)]] RWTexture2D<float4> occlusionTexture : register(u3);
[[vk::binding(4, 4)]] RWTexture2D<float4> emissiveTexture : register(u4);
[[vk::binding(5, 3)]] StructuredBuffer<float4> samples : register(t5);
[[vk::binding(6, 3)]] StructuredBuffer<float4> parameters : register(t6);

float linearToSrgbChannel(float value) {
    const float clamped = saturate(value);
    return clamped <= 0.0031308 ? 12.92 * clamped
        : 1.055 * pow(clamped, 1.0 / 2.4) - 0.055;
}

float3 linearToSrgb(float3 value) {
    return float3(linearToSrgbChannel(value.x), linearToSrgbChannel(value.y),
                  linearToSrgbChannel(value.z));
}

float microAt(int x, int y, int width, int height) {
    const int cx = clamp(x, 0, width - 1);
    const int cy = clamp(y, 0, height - 1);
    return samples[(uint(cy) * uint(width) + uint(cx)) * 2u].a;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const int width = int(parameters[0].x);
    const int height = int(parameters[0].y);
    if (int(id.x) >= width || int(id.y) >= height) {
        return;
    }
    const uint index = id.y * uint(width) + id.x;
    const float4 albedoMicro = samples[index * 2u];
    const float4 surface = samples[index * 2u + 1u];
    const float3 albedo = saturate(albedoMicro.rgb);
    baseColourTexture[id.xy] = float4(linearToSrgb(albedo), 1.0);

    const float gloss = max(surface.z, 0.0);
    const float roughness = clamp(sqrt(2.0 / (gloss + 2.0)), 0.0, 1.0);
    metallicRoughnessTexture[id.xy] = float4(0.0, roughness, saturate(surface.x), 1.0);

    const float slopeX = (microAt(int(id.x) + 1, int(id.y), width, height)
        - microAt(int(id.x) - 1, int(id.y), width, height)) * 0.5;
    const float slopeY = (microAt(int(id.x), int(id.y) + 1, width, height)
        - microAt(int(id.x), int(id.y) - 1, width, height)) * 0.5;
    const float3 normal = normalize(float3(-slopeX, -slopeY, 1.0));
    normalTexture[id.xy] = float4(normal * 0.5 + 0.5, 1.0);
    occlusionTexture[id.xy] = float4(1.0, 1.0, 1.0, 1.0);
    emissiveTexture[id.xy] = float4(0.0, 0.0, 0.0, 1.0);
}
