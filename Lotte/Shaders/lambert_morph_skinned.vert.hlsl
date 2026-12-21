// Hard-skinned, morphing forward vertex stage (`Gfx::ForwardPass::createMorphed(..., true)`).
//
// Morph deltas are applied in local space before the joint palette, matching the base skinned
// path's order, then the object transform and floating-origin offset follow as usual.
#include "morph_common.hlsl"

[[vk::binding(0, 3)]] StructuredBuffer<float4> skinColumns : register(t0);

[[vk::binding(4, 2)]] cbuffer ObjectConstants : register(b4) {
    column_major float4x4 objectModel;
    float4 objectTint;
};

[[vk::binding(0, 2)]] cbuffer FrameConstants : register(b0) {
    column_major float4x4 viewProjection;
    column_major float4x4 lightViewProjection;
    column_major float4x4 lightViewProjection1;
    column_major float4x4 lightViewProjection2;
    float4 lightDirection;
    float4 lightColour;
    float4 ambient;
    float4 cameraPosition;
    float4 shadowParameters;
    float4 shadowCascadeSplits;
    column_major float4x4 spotViewProjection;
    float4 spotShadowParameters;
    float4 fogParameters;
    float4 environmentParameters;
    column_major float4x4 pointViewProjection[6];
    float4 pointShadowParameters;
    float4 alphaTestParameters;
    float4 worldOrigin;
    float4 probeBoundsMin;
    float4 probeBoundsMax;
    float4 probeCounts;
    float4 shadowAtlas;
    float4 shadowQuality;
    float4 shadowFilterParameters;
    float4 spotShadowArrayParameters[4];
    column_major float4x4 spotShadowViewProjections[4];
    float4 pointShadowArrayParameters[4];
    column_major float4x4 pointShadowViewProjections[24];
};

struct VsInput {
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(1)]] float3 normal : NORMAL;
    [[vk::location(2)]] float4 colour : COLOR0;
    [[vk::location(3)]] uint4 joints : BLENDINDICES0;
    [[vk::location(4)]] float4 weights : BLENDWEIGHT0;
};

struct VsOutput {
    float4 position : SV_Position;
    [[vk::location(0)]] float3 normal : NORMAL;
    [[vk::location(1)]] float4 colour : COLOR0;
    [[vk::location(2)]] float3 worldPosition : TEXCOORD2;
};

float4x4 paletteMatrix(uint joint) {
    const uint base = joint * 4;
    return float4x4(skinColumns[base + 0], skinColumns[base + 1],
                    skinColumns[base + 2], skinColumns[base + 3]);
}

VsOutput main(VsInput input, uint vertexId : SV_VertexID) {
    VsOutput output;
    float3 morphedPosition = input.position;
    float3 morphedNormal = input.normal;
    float4 unusedTangent = float4(0.0, 0.0, 0.0, 0.0);
    applyMorph(vertexId, morphedPosition, morphedNormal, unusedTangent);

    const float4x4 skin = paletteMatrix(input.joints.x) * input.weights.x
                        + paletteMatrix(input.joints.y) * input.weights.y
                        + paletteMatrix(input.joints.z) * input.weights.z
                        + paletteMatrix(input.joints.w) * input.weights.w;
    const float4x4 combined = mul(objectModel, skin);
    const float4 world = mul(combined, float4(morphedPosition, 1.0))
                       + float4(worldOrigin.xyz, 0.0);
    output.position = mul(viewProjection, world);
    output.normal = normalize(mul((float3x3)combined, morphedNormal));
    output.colour = input.colour * objectTint;
    output.worldPosition = world.xyz;
    return output;
}
