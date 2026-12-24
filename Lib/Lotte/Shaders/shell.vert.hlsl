// Shell-layer vertex stage: extrudes one mesh instance along the vertex normal by the layer height
// and bends it by the curvature displacement, the GPU twin of `Material::shellLayerOffset`.
//
// The shader follows Acerola's `Shell.shader`
// (<https://github.com/GarrettGunnell/Shell-Texturing>, MIT) for the extrusion and the
// height attenuation. The shell index arrives as a per-instance vertex attribute at location 3
// (`Kld::VertexStepMode::Instance`, vertex binding 1) - one instanced draw with
// `instanceCount = layerCount`, which is why the draw needs no per-shell uniform update.
// Attributes 0..2 are the forward pass's position/normal/uv channels, at the locations
// `VertexLayoutBuilder` gives them; the geometry is world space plus the floating origin, so
// there is no model matrix.
#include "shell_common.hlsl"

struct VsInput {
    [[vk::location(0)]] float3 position : POSITION;
    [[vk::location(1)]] float3 normal : NORMAL;
    [[vk::location(2)]] float2 uv : TEXCOORD0;
    [[vk::location(3)]] float shellIndex : TEXCOORD3; // per-instance stream (binding 1)
};

struct VsOutput {
    float4 position : SV_Position;
    [[vk::location(0)]] float3 normal : NORMAL;
    [[vk::location(1)]] float3 worldPosition : TEXCOORD0;
    [[vk::location(2)]] float2 uv : TEXCOORD1;
    [[vk::location(3)]] float shellLayer : TEXCOORD2; // shell index, interpolated as a constant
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
    // The camera's projection is already adapted to the backend's clip space (`Gfx::Camera`).
    output.position = mul(viewProjection, float4(world, 1.0));
    output.normal = normal;
    output.worldPosition = world;
    output.uv = input.uv;
    output.shellLayer = input.shellIndex;
    return output;
}
