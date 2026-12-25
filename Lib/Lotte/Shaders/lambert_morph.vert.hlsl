// The morphing sibling of `lambert.vert.hlsl` (`Gfx::ForwardPass::createMorphed`).
//
// Morph deltas are applied to the local position, normal and tangent before the per-object
// transform, so the object model and floating-origin offset remain the same as the base path.
// `ObjectUniforms` (b4) and `MorphConstants`/`morphTexels` (b5 / slot 6 of set 3) are declared
// only by this pipeline variant; the base vertex module keeps its original layout.
#include "morph_common.hlsl"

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
    [[vk::location(2)]] float4 tangent : TANGENT;
    [[vk::location(3)]] float4 colour : COLOR0;
    [[vk::location(4)]] float2 uv : TEXCOORD0;
    [[vk::location(5)]] float2 uv1 : TEXCOORD1;
};

struct VsOutput {
    float4 position : SV_Position;
    [[vk::location(0)]] float3 normal : NORMAL;
    [[vk::location(1)]] float4 colour : COLOR0;
    [[vk::location(2)]] float3 worldPosition : TEXCOORD2;
    [[vk::location(3)]] float2 uv : TEXCOORD0;
    [[vk::location(4)]] float4 tangent : TANGENT;
    [[vk::location(5)]] float2 uv1 : TEXCOORD1;
    // Object-space position: the hashed-alpha object-space stipple hashes it (no history needed).
    [[vk::location(6)]] float3 objectPosition : TEXCOORD6;
};

VsOutput main(VsInput input, uint vertexId : SV_VertexID) {
    VsOutput output;
    float3 position = input.position;
    float3 normal = input.normal;
    float4 tangent = input.tangent;
    applyMorph(vertexId, position, normal, tangent);

    const float3 axisX = objectModel[0].xyz;
    const float3 axisY = objectModel[1].xyz;
    const float3 axisZ = objectModel[2].xyz;
    const float3 cofactorX = cross(axisY, axisZ);
    const float3 cofactorY = cross(axisZ, axisX);
    const float3 cofactorZ = cross(axisX, axisY);
    const float3 world = mul(objectModel, float4(position, 1.0)).xyz + worldOrigin.xyz;
    output.position = mul(viewProjection, float4(world, 1.0));
    const float3 modelNormal = cofactorX * normal.x + cofactorY * normal.y + cofactorZ * normal.z;
    const float normalLength = length(modelNormal);
    output.normal = normalLength > 1e-12 ? modelNormal / normalLength : normal;
    output.colour = input.colour * objectTint;
    output.worldPosition = world;
    output.uv = input.uv;
    output.uv1 = input.uv1;
    output.objectPosition = position;
    const float3 modelTangent = cofactorX * tangent.x + cofactorY * tangent.y
                              + cofactorZ * tangent.z;
    const float tangentLength = length(modelTangent);
    output.tangent = tangentLength > 1e-12
        ? float4(modelTangent / tangentLength, tangent.w)
        : float4(0.0, 0.0, 0.0, tangent.w);
    return output;
}
