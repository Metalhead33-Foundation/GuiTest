// Shared vertex-stage morph-target application for the morph vertex variants.
//
// The buffer is `Gfx::UploadedMorphTargets`: weight texels first, then three `float4` delta
// texels per target/vertex (position, normal, tangent). `morphInfo` carries
// (targetCount, vertexCount, vertexBase, deltaTexelOffset); the weight texel count is derived as
// (targetCount + 3) / 4. The base Lambert and shadow vertex modules do not include this file, so
// their pipeline layouts stay unchanged.
#ifndef LOTTE_MORPH_COMMON_HLSL
#define LOTTE_MORPH_COMMON_HLSL

struct MorphTexel {
    float4 value;
};
[[vk::binding(6, 3)]] StructuredBuffer<MorphTexel> morphTexels : register(t6);

[[vk::binding(5, 2)]] cbuffer MorphConstants : register(b5) {
    uint4 morphInfo;
};

// Adds the weighted local-space deltas to a vertex. The vertex index is the mesh's vertex index
// (`SV_VertexID`); a zero target count or out-of-range index leaves the vertex untouched.
void applyMorph(uint vertexIndex, inout float3 position, inout float3 normal, inout float4 tangent) {
    const uint targetCount = morphInfo.x;
    const uint vertexCount = morphInfo.y;
    const uint vertexBase = morphInfo.z;
    if (targetCount == 0u || vertexIndex < vertexBase) {
        return;
    }
    const uint localVertex = vertexIndex - vertexBase;
    if (localVertex >= vertexCount) {
        return;
    }
    const uint weightTexelCount = (targetCount + 3u) / 4u;
    for (uint target = 0u; target < targetCount; ++target) {
        const uint weightTexel = target / 4u;
        if (weightTexel >= weightTexelCount) {
            break;
        }
        const float weight = morphTexels[weightTexel].value[target % 4u];
        if (weight == 0.0) {
            continue;
        }
        const uint base = morphInfo.w + (target * vertexCount + localVertex) * 3u;
        position += weight * morphTexels[base + 0u].value.xyz;
        normal += weight * morphTexels[base + 1u].value.xyz;
        tangent.xyz += weight * morphTexels[base + 2u].value.xyz;
    }
}

#endif // LOTTE_MORPH_COMMON_HLSL
