// Forward hard-skinned vertex stage body, shared by the four palette permutations.
//
// The wrapper module defines the payload form and the device binding before including this
// file; `skin_common.hlsl` reads those defines, gathers the palette and blends the influences:
//
//   lambert_skinned.vert.hlsl          matrix, storage buffer   (the default form)
//   lambert_skinned_tex.vert.hlsl      matrix, RGBA32F texture  (the no-SSBO fallback)
//   lambert_skinned_dq.vert.hlsl       dual quaternion, storage buffer
//   lambert_skinned_dq_tex.vert.hlsl   dual quaternion, RGBA32F texture
//
// Uses the canonical 8-channel PBR skinned vertex layout and emits full `lambert.frag` outputs
// (UV0, UV1, world-space cofactor-transformed normal and tangent with handedness).
#ifndef LOTTE_LAMBERT_SKINNED_BODY_HLSL
#define LOTTE_LAMBERT_SKINNED_BODY_HLSL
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
    // Object-space (post-skin, pre-model) position for the hashed-alpha object-space stipple.
    [[vk::location(6)]] float3 objectPosition : TEXCOORD6;
};

VsOutput main(VsInput input) {
    VsOutput output;
    const float4x4 skin = skinMatrix(input.joints, input.weights);
    const float4x4 combined = mul(objectModel, skin);
    const float4 local = mul(skin, float4(input.position, 1.0));
    const float4 world = mul(objectModel, local) + float4(worldOrigin.xyz, 0.0);
    output.position = mul(viewProjection, world);
    output.objectPosition = local.xyz;

    // Cofactor (adjugate transpose) of `combined` upper 3x3 matches `lambert.vert.hlsl`.
    const float3 axisX = combined[0].xyz;
    const float3 axisY = combined[1].xyz;
    const float3 axisZ = combined[2].xyz;
    const float3 cofactorX = cross(axisY, axisZ);
    const float3 cofactorY = cross(axisZ, axisX);
    const float3 cofactorZ = cross(axisX, axisY);

    const float3 modelNormal = cofactorX * input.normal.x + cofactorY * input.normal.y
                             + cofactorZ * input.normal.z;
    const float normalLength = length(modelNormal);
    output.normal = normalLength > 1e-12 ? modelNormal / normalLength : input.normal;

    const float3 modelTangent = cofactorX * input.tangent.x + cofactorY * input.tangent.y
                              + cofactorZ * input.tangent.z;
    const float tangentLength = length(modelTangent);
    output.tangent = tangentLength > 1e-12
        ? float4(modelTangent / tangentLength, input.tangent.w)
        : float4(0.0, 0.0, 0.0, input.tangent.w);

    output.colour = input.colour * objectTint;
    output.worldPosition = world.xyz;
    output.uv = input.uv;
    output.uv1 = input.uv1;
    return output;
}

#endif // LOTTE_LAMBERT_SKINNED_BODY_HLSL
