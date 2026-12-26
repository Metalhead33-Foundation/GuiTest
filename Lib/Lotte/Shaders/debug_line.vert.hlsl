// Immediate 3D debug-draw line vertex stage (`Gfx::DebugDrawPass`).
//
// Transforms world-space line vertices (shifted by the camera-relative floating origin)
// through the adapted view-projection and forwards linear RGBA colour straight to
// `debug_line.frag.hlsl`.
[[vk::binding(0, 2)]] cbuffer DebugDrawConstants : register(b0) {
    column_major float4x4 viewProjection;
    float4 worldOrigin;
};

struct VsInput {
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(1)]] float4 colour : COLOR0;
};

struct VsOutput {
    float4 position : SV_Position;
    [[vk::location(0)]] float4 colour : COLOR0;
};

VsOutput main(VsInput input) {
    VsOutput output;
    const float4 world = float4(input.position + worldOrigin.xyz, 1.0);
    output.position = mul(viewProjection, world);
    output.colour = input.colour;
    return output;
}
