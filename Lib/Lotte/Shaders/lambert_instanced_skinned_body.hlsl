// Forward instanced + hard-skinned (+ optional morph) vertex stage body.
//
// Applies optional morph deltas (`LOTTE_MORPH_ENABLED`), then joint skinning, then per-instance
// and per-object model transforms (`objectModel * instance.model`), emitting full `lambert.frag`
// PBR attributes (UV0, UV1, cofactor-transformed normal and tangent).
#ifndef LOTTE_LAMBERT_INSTANCED_SKINNED_BODY_HLSL
#define LOTTE_LAMBERT_INSTANCED_SKINNED_BODY_HLSL
#include "instance_common.hlsl"
#if defined(LOTTE_MORPH_ENABLED)
#include "morph_common.hlsl"
#endif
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
    [[vk::location(6)]] float3 objectPosition : TEXCOORD6;
};

#if defined(LOTTE_MORPH_ENABLED)
VsOutput main(VsInput input, uint instanceId : SV_InstanceID, uint vertexId : SV_VertexID) {
#else
VsOutput main(VsInput input, uint instanceId : SV_InstanceID) {
#endif
    VsOutput output;
    float3 position = input.position;
    float3 normal = input.normal;
    float4 tangent = input.tangent;
#if defined(LOTTE_MORPH_ENABLED)
    applyMorph(vertexId, position, normal, tangent);
#endif

    const InstanceTransform instance = instanceRecord(instanceId);
    const float4x4 model = mul(objectModel, instance.model);
    const float4x4 skin = skinMatrix(input.joints, input.weights);
    const float4x4 combined = mul(model, skin);
    const float4 local = mul(skin, float4(position, 1.0));
    const float4 world = mul(model, local) + float4(worldOrigin.xyz, 0.0);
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

    output.colour = input.colour * (instance.tint * objectTint);
    output.worldPosition = world.xyz;
    output.uv = input.uv;
    output.uv1 = input.uv1;
    return output;
}

#endif // LOTTE_LAMBERT_INSTANCED_SKINNED_BODY_HLSL
