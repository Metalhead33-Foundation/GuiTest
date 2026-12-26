// Forward morphing, hard-skinned vertex stage body, shared by the four palette permutations.
//
// The morph deltas (position, normal, tangent) are applied in local space before the palette,
// matching glTF semantics (morph first, then skin). Emits full `lambert.frag` PBR outputs.
#ifndef LOTTE_LAMBERT_MORPH_SKINNED_BODY_HLSL
#define LOTTE_LAMBERT_MORPH_SKINNED_BODY_HLSL
#include "morph_common.hlsl"
#include "frame_constants.hlsl"
#include "skin_common.hlsl"

[[vk::binding(4, 2)]] cbuffer ObjectConstants : register(b4) {
    column_major float4x4 objectModel;
    float4 objectTint;
};

struct VsInput {
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(1)]] float3 normal : NORMAL;
    [[vk::location(2)]] float4 tangent : TANGENT;
    [[vk::location(3)]] float4 colour : COLOR0;
    [[vk::location(4)]] float2 uv : TEXCOORD0;
    [[vk::location(5)]] float2 uv1 : TEXCOORD1;
    [[vk::location(6)]] uint4 joints : BLENDINDICES0;
    [[vk::location(7)]] float4 weights : BLENDWEIGHT0;
};

struct VsOutput {
    float4 position : SV_Position;
    [[vk::location(0)]] float3 normal : NORMAL;
    [[vk::location(1)]] float4 colour : COLOR0;
    [[vk::location(2)]] float3 worldPosition : TEXCOORD2;
    [[vk::location(3)]] float2 uv : TEXCOORD0;
    [[vk::location(4)]] float4 tangent : TANGENT;
    [[vk::location(5)]] float2 uv1 : TEXCOORD1;
    // Object-space (post-morph, post-skin, pre-model) position for the object-space stipple.
    [[vk::location(6)]] float3 objectPosition : TEXCOORD6;
};

VsOutput main(VsInput input, uint vertexId : SV_VertexID) {
    VsOutput output;
    float3 position = input.position;
    float3 normal = input.normal;
    float4 tangent = input.tangent;
    applyMorph(vertexId, position, normal, tangent);

    const float4x4 skin = skinMatrix(input.joints, input.weights);
    const float4x4 combined = mul(objectModel, skin);
    const float4 local = mul(skin, float4(position, 1.0));
    const float4 world = mul(objectModel, local) + float4(worldOrigin.xyz, 0.0);
    output.position = mul(viewProjection, world);
    output.objectPosition = local.xyz;

    const float3 axisX = combined[0].xyz;
    const float3 axisY = combined[1].xyz;
    const float3 axisZ = combined[2].xyz;
    const float3 cofactorX = cross(axisY, axisZ);
    const float3 cofactorY = cross(axisZ, axisX);
    const float3 cofactorZ = cross(axisX, axisY);

    const float3 modelNormal = cofactorX * normal.x + cofactorY * normal.y
                             + cofactorZ * normal.z;
    const float normalLength = length(modelNormal);
    output.normal = normalLength > 1e-12 ? modelNormal / normalLength : normal;

    const float3 modelTangent = cofactorX * tangent.x + cofactorY * tangent.y
                              + cofactorZ * tangent.z;
    const float tangentLength = length(modelTangent);
    output.tangent = tangentLength > 1e-12
        ? float4(modelTangent / tangentLength, tangent.w)
        : float4(0.0, 0.0, 0.0, tangent.w);

    output.colour = input.colour * objectTint;
    output.worldPosition = world.xyz;
    output.uv = input.uv;
    output.uv1 = input.uv1;
    return output;
}

#endif // LOTTE_LAMBERT_MORPH_SKINNED_BODY_HLSL
