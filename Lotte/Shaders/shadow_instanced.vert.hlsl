// Instanced directional shadow caster: the depth-only contract of `shadow.vert.hlsl` with the
// per-instance record `lambert_instanced.vert.hlsl` also reads (`instance_common.hlsl`, slot 1 of
// set 3). One vertex buffer is drawn once per instance, so the object-to-world matrix arrives by
// `SV_InstanceID` instead of being baked into the vertices; the floating origin is added after the
// instance transform, exactly as the instanced forward stage does.
#include "instance_common.hlsl"

[[vk::binding(4, 2)]] cbuffer ObjectConstants : register(b4) {
    column_major float4x4 objectModel;
    float4 objectTint;
};

[[vk::binding(0, 2)]] cbuffer ShadowConstants : register(b0) {
    column_major float4x4 lightViewProjection;
    float4 worldOrigin; // xyz floating-origin translation added back to local positions
};

struct VsInput {
    [[vk::location(0)]] float3 position : POSITION;
};

struct VsOutput {
    float4 position : SV_Position;
};

VsOutput main(VsInput input, uint instanceId : SV_InstanceID) {
    VsOutput output;
    const InstanceTransform instance = instanceRecord(instanceId);
    const float4x4 model = mul(objectModel, instance.model);
    const float3 world = mul(model, float4(input.position, 1.0)).xyz + worldOrigin.xyz;
    output.position = mul(lightViewProjection, float4(world, 1.0));
    return output;
}
