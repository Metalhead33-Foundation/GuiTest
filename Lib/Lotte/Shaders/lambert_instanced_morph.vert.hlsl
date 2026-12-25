// The instanced sibling of `lambert.vert.hlsl` (`docs/graphics/RENDERING_ROADMAP.md` §5.8).
//
// `lambert.vert.hlsl` draws local geometry through the per-object `ObjectUniforms` matrix. An
// instanced draw adds one matrix per instance on top of that: one vertex buffer is drawn many
// times, so each instance has its own object-to-world transform. It reads the
// `Gfx::InstanceRecord` texel form (`Gfx::instanceTexels`, `GFX/LteInstancing.hpp`) from the
// storage buffer the forward pass declares at slot 1 of set 3, through `instance_common.hlsl`
// (shared with `shadow_instanced.vert.hlsl`): four `float4` columns of the model matrix followed
// by one `float4` tint, five texels per instance, indexed by `SV_InstanceID`.
//
// Normals and tangents take the cofactor (the adjugate transpose) of the model's upper 3x3 rather
// than its plain 3x3 part, so a non-uniform scale transforms them correctly without a second
// record: the cofactor's columns are the three cross products of the basis columns, and for a
// rotation with uniform scale it is that rotation times the squared scale - which normalises back
// to the same direction. The object uniform composes as `objectModel * instance.model`; its
// identity default leaves existing world-space instance batches unchanged. The floating origin
// is added after the instance transform, exactly as `lambert_skinned.vert.hlsl` adds it after the
// palette.
// The instanced morph sibling: `lambert_instanced.vert.hlsl` plus the morph-target deltas
// `morph_common.hlsl` applies, so an instanced draw whose mesh morphs combines the two
// existing vertex paths instead of adding a third storage layout. `applyMorph` runs on the
// local vertex first (using `SV_VertexID`), then the per-instance transform, the cofactor
// and the tint are applied exactly as the plain instanced path does.
#include "instance_common.hlsl"
#include "morph_common.hlsl"

[[vk::binding(4, 2)]] cbuffer ObjectConstants : register(b4) {
    column_major float4x4 objectModel;
    float4 objectTint;
};

[[vk::binding(0, 2)]] cbuffer FrameConstants : register(b0) {
    column_major float4x4 viewProjection;
    column_major float4x4 lightViewProjection; // the shadow map's camera (step 4)
    column_major float4x4 lightViewProjection1;
    column_major float4x4 lightViewProjection2;
    float4 lightDirection;
    float4 lightColour;
    float4 ambient;
    float4 cameraPosition;
    float4 shadowParameters; // x enabled, y one texel, z normal bias, w slope bias
    float4 shadowCascadeSplits;
    column_major float4x4 spotViewProjection;
    float4 spotShadowParameters;
    float4 fogParameters;
    float4 environmentParameters;
    column_major float4x4 pointViewProjection[6];
    float4 pointShadowParameters;
    float4 alphaTestParameters;
    float4 worldOrigin; // xyz floating-origin translation added back to local positions
    float4 probeBoundsMin; // xyz probe grid minimum, w 1 when a probe grid is bound
    float4 probeBoundsMax; // xyz probe grid maximum
    float4 probeCounts;    // xyz probe counts; a zero count disables the probe lookup
    float4 shadowAtlas;    // x/y cascade atlas columns/rows, z spot columns, w point columns
    float4 shadowQuality;  // x PCF grid size, y spot rows, z point rows, w filter mode
    float4 shadowFilterParameters; // PCSS: lightSize, blockerRadius, samples, maxPenumbra; VSM: minVariance, bleed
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

VsOutput main(VsInput input, uint instanceId : SV_InstanceID, uint vertexId : SV_VertexID) {
    VsOutput output;
    float3 morphedPosition = input.position;
    float3 morphedNormal = input.normal;
    float4 morphedTangent = input.tangent;
    applyMorph(vertexId, morphedPosition, morphedNormal, morphedTangent);
    const InstanceTransform instance = instanceRecord(instanceId);
    const float4x4 model = mul(objectModel, instance.model);
    const float4 tint = instance.tint * objectTint;
    // The cofactor of the upper 3x3: `cross(b, c)`, `cross(c, a)`, `cross(a, b)`.
    const float3 axisX = model[0].xyz;
    const float3 axisY = model[1].xyz;
    const float3 axisZ = model[2].xyz;
    const float3 cofactorX = cross(axisY, axisZ);
    const float3 cofactorY = cross(axisZ, axisX);
    const float3 cofactorZ = cross(axisX, axisY);
    const float3 world = mul(model, float4(morphedPosition, 1.0)).xyz + worldOrigin.xyz;
    output.position = mul(viewProjection, float4(world, 1.0));
    const float3 modelNormal = cofactorX * morphedNormal.x + cofactorY * morphedNormal.y
                             + cofactorZ * morphedNormal.z;
    const float normalLength = length(modelNormal);
    output.normal = normalLength > 1e-12 ? modelNormal / normalLength : morphedNormal;
    output.colour = input.colour * tint;
    output.worldPosition = world;
    output.uv = input.uv;
    output.uv1 = input.uv1;
    output.objectPosition = morphedPosition;
    const float3 modelTangent = cofactorX * morphedTangent.x + cofactorY * morphedTangent.y
                              + cofactorZ * morphedTangent.z;
    const float tangentLength = length(modelTangent);
    output.tangent = tangentLength > 1e-12
        ? float4(modelTangent / tangentLength, morphedTangent.w)
        : float4(0.0, 0.0, 0.0, morphedTangent.w);
    return output;
}
