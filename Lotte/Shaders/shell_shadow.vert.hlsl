// Shell shadow vertex stage: the shell extrusion of `shell.vert` (`shellLayerHeight`, the curvature
// displacement and the floating origin, in `shell_common.hlsl`) projected through a cascade's light
// camera. The shell index still arrives as the per-instance attribute at location 3, so the shadow
// of every shell layer is one instanced draw.
#include "shell_common.hlsl"

// `Gfx::ShellPass`'s shadow block: the cascade's combined view-projection (64 bytes).
[[vk::binding(3, 2)]] cbuffer ShellShadowBlock : register(b3) {
    column_major float4x4 cascadeLightViewProjection;
};

struct VsInput {
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(1)]] float3 normal : NORMAL;
    [[vk::location(2)]] float2 uv : TEXCOORD0;
    [[vk::location(3)]] float shellIndex : TEXCOORD3; // per-instance stream (binding 1)
};

struct VsOutput {
    float4 position : SV_Position;
    [[vk::location(0)]] float2 uv : TEXCOORD0;
    [[vk::location(1)]] nointerpolation float shellLayer : TEXCOORD1;
};

VsOutput main(VsInput input) {
    VsOutput output;
    const float layerCount = shell.shellAo.z;
    const float height = shellLayerHeight(input.shellIndex, layerCount);
    const float3 normal = normalize(input.normal);
    const float displacement = pow(height, max(shell.shellShape.z, 0.0))
        * max(shell.shellShape.w, 0.0);
    const float3 world = input.position + worldOrigin.xyz
        + normal * (max(shell.shellShape.x, 0.0) * height)
        + shell.shellDirection.xyz * displacement;
    output.position = mul(cascadeLightViewProjection, float4(world, 1.0));
    output.uv = input.uv;
    output.shellLayer = input.shellIndex;
    return output;
}
