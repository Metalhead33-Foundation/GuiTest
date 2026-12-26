// Dynamic motion-vector vertex stage for hard-skinned and morphed-skinned geometry.
//
// Reads `position` (loc 0), `joints` (loc 6) and `weights` (loc 7) directly from the canonical
// 8-channel PBR skinned vertex buffer so callers need no duplicate velocity mesh. Applies current
// morph weights (`slot 6`) + current skin palette (`slot 0`) for `currentClip`, and previous
// morph weights (`slot 7`) + previous skin palette (`slot 1`) for `previousClip`.
[[vk::binding(0, 2)]] cbuffer DynamicVelocityConstants : register(b0) {
    column_major float4x4 currentViewProjection;
    column_major float4x4 previousViewProjection;
    column_major float4x4 currentModel;
    column_major float4x4 previousModel;
    float4 currentWorldOrigin;  // xyz origin, w = yUp flag
    float4 previousWorldOrigin; // xyz previous origin, w = reserved
};

[[vk::binding(5, 2)]] cbuffer MorphConstants : register(b5) {
    uint4 morphInfo; // targetCount, vertexCount, vertexBase, deltaTexelOffset
};

struct SkinTexel {
    float4 value;
};
[[vk::binding(0, 3)]] StructuredBuffer<SkinTexel> currentSkinColumns : register(t0);
[[vk::binding(1, 3)]] StructuredBuffer<SkinTexel> previousSkinColumns : register(t1);
[[vk::binding(6, 3)]] StructuredBuffer<SkinTexel> morphTexels : register(t6);
[[vk::binding(7, 3)]] StructuredBuffer<SkinTexel> previousMorphWeights : register(t7);

float4x4 loadPaletteMatrix(StructuredBuffer<SkinTexel> columns, uint joint) {
    const uint base = joint * 4u;
    return float4x4(columns[base + 0u].value, columns[base + 1u].value,
                    columns[base + 2u].value, columns[base + 3u].value);
}

float4x4 blendSkin(StructuredBuffer<SkinTexel> columns, uint4 joints, float4 weights) {
    return loadPaletteMatrix(columns, joints.x) * weights.x
         + loadPaletteMatrix(columns, joints.y) * weights.y
         + loadPaletteMatrix(columns, joints.z) * weights.z
         + loadPaletteMatrix(columns, joints.w) * weights.w;
}

float3 applyMorphPosition(uint vertexIndex, float3 basePos, bool usePreviousWeights) {
    const uint targetCount = morphInfo.x;
    const uint vertexCount = morphInfo.y;
    const uint vertexBase = morphInfo.z;
    if (targetCount == 0u || vertexIndex < vertexBase) {
        return basePos;
    }
    const uint localVertex = vertexIndex - vertexBase;
    if (localVertex >= vertexCount) {
        return basePos;
    }
    const uint weightTexelCount = (targetCount + 3u) / 4u;
    float3 pos = basePos;
    for (uint target = 0u; target < targetCount; ++target) {
        const uint weightTexel = target / 4u;
        if (weightTexel >= weightTexelCount) {
            break;
        }
        const float weight = usePreviousWeights
            ? previousMorphWeights[weightTexel].value[target % 4u]
            : morphTexels[weightTexel].value[target % 4u];
        if (weight == 0.0) {
            continue;
        }
        const uint base = morphInfo.w + (target * vertexCount + localVertex) * 3u;
        pos += weight * morphTexels[base + 0u].value.xyz;
    }
    return pos;
}

struct VsInput {
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(6)]] uint4 joints : BLENDINDICES0;
    [[vk::location(7)]] float4 weights : BLENDWEIGHT0;
};

struct VsOutput {
    float4 position : SV_Position;
    [[vk::location(0)]] float4 currentClip : TEXCOORD0;
    [[vk::location(1)]] float4 previousClip : TEXCOORD1;
    [[vk::location(2)]] float yUp : TEXCOORD2;
};

VsOutput main(VsInput input, uint vertexId : SV_VertexID) {
    VsOutput output;
    const float3 curLocalMorphed = applyMorphPosition(vertexId, input.position, false);
    const float3 prevLocalMorphed = applyMorphPosition(vertexId, input.position, true);

    const float4 curLocal = mul(blendSkin(currentSkinColumns, input.joints, input.weights),
                                float4(curLocalMorphed, 1.0));
    const float4 prevLocal = mul(blendSkin(previousSkinColumns, input.joints, input.weights),
                                 float4(prevLocalMorphed, 1.0));

    const float4 currentWorld = float4(mul(currentModel, curLocal).xyz + currentWorldOrigin.xyz, 1.0);
    const float4 previousWorld = float4(mul(previousModel, prevLocal).xyz + previousWorldOrigin.xyz, 1.0);
    output.currentClip = mul(currentViewProjection, currentWorld);
    output.previousClip = mul(previousViewProjection, previousWorld);
    output.position = output.currentClip;
    output.yUp = currentWorldOrigin.w;
    return output;
}
