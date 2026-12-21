// The instanced sibling of `lambert.vert.hlsl` (`docs/graphics/RENDERING_ROADMAP.md` §5.8).
//
// `lambert.vert.hlsl` draws world-space geometry because the caller bakes each node's transform
// into the vertex buffer. An instanced draw cannot do that: one vertex buffer is drawn many
// times, so the object-to-world matrix has to arrive per instance. It reads the
// `Gfx::InstanceRecord` texel form (`Gfx::instanceTexels`, `GFX/LteInstancing.hpp`) from the
// storage buffer the forward pass declares at slot 1 of set 3: four `float4` columns of the model
// matrix followed by one `float4` tint, five texels per instance, indexed by `SV_InstanceID`.
// The packed form is the one `Gfx::SkinPalette::texels()` already uses for its palette, so a
// module that reads a skin palette reads instances the same way.
//
// Normals and tangents take the cofactor (the adjugate transpose) of the model's upper 3x3 rather
// than its plain 3x3 part, so a non-uniform scale transforms them correctly without a second
// record: the cofactor's columns are the three cross products of the basis columns, and for a
// rotation with uniform scale it is that rotation times the squared scale - which normalises back
// to the same direction. The floating origin is added after the instance transform, exactly as
// `lambert_skinned.vert.hlsl` adds it after the palette.

// One `float4` of an `InstanceRecord`'s texel form. The element is a named struct rather than a
// bare `float4` on purpose: SPIRV-Cross names an anonymous storage block after its type
// (`type_StructuredBuffer_v4float`), which is the same block name the fragment module's probe
// grid gets at another binding - and a GL program whose two stages declare a same-named buffer
// block at different bindings fails to link with *buffer block with binding 5 has mismatching
// definitions*. The struct gives the vertex block its own name; the byte layout is unchanged.
struct InstanceTexel {
    float4 value;
};
[[vk::binding(1, 3)]] StructuredBuffer<InstanceTexel> instanceTexels : register(t1);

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
};

VsOutput main(VsInput input, uint instanceId : SV_InstanceID) {
    VsOutput output;
    const uint base = instanceId * 5;
    const float4x4 model = float4x4(instanceTexels[base + 0].value, instanceTexels[base + 1].value,
                                    instanceTexels[base + 2].value, instanceTexels[base + 3].value);
    const float4 tint = instanceTexels[base + 4].value;
    // The cofactor of the upper 3x3: `cross(b, c)`, `cross(c, a)`, `cross(a, b)`.
    const float3 axisX = model[0].xyz;
    const float3 axisY = model[1].xyz;
    const float3 axisZ = model[2].xyz;
    const float3 cofactorX = cross(axisY, axisZ);
    const float3 cofactorY = cross(axisZ, axisX);
    const float3 cofactorZ = cross(axisX, axisY);
    const float3 world = mul(model, float4(input.position, 1.0)).xyz + worldOrigin.xyz;
    output.position = mul(viewProjection, float4(world, 1.0));
    const float3 modelNormal = cofactorX * input.normal.x + cofactorY * input.normal.y
                             + cofactorZ * input.normal.z;
    const float normalLength = length(modelNormal);
    output.normal = normalLength > 1e-12 ? modelNormal / normalLength : input.normal;
    output.colour = input.colour * tint;
    output.worldPosition = world;
    output.uv = input.uv;
    output.uv1 = input.uv1;
    const float3 modelTangent = cofactorX * input.tangent.x + cofactorY * input.tangent.y
                              + cofactorZ * input.tangent.z;
    const float tangentLength = length(modelTangent);
    output.tangent = tangentLength > 1e-12
        ? float4(modelTangent / tangentLength, input.tangent.w)
        : float4(0.0, 0.0, 0.0, input.tangent.w);
    return output;
}
