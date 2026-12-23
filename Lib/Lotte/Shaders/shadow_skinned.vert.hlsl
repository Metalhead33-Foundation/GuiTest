// Skinned directional shadow caster: the same depth-only contract as `shadow.vert.hlsl`
// with the joint palette binding `lambert_skinned.vert` uses.
[[vk::binding(0, 3)]] StructuredBuffer<float4> skinColumns : register(t0);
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
    [[vk::location(1)]] uint4 joints : BLENDINDICES0;
    [[vk::location(2)]] float4 weights : BLENDWEIGHT0;
};

struct VsOutput {
    float4 position : SV_Position;
};

float4x4 paletteMatrix(uint joint) {
    const uint base = joint * 4;
    return float4x4(skinColumns[base + 0], skinColumns[base + 1],
                    skinColumns[base + 2], skinColumns[base + 3]);
}

VsOutput main(VsInput input) {
    VsOutput output;
    const float4x4 skin = paletteMatrix(input.joints.x) * input.weights.x
                        + paletteMatrix(input.joints.y) * input.weights.y
                        + paletteMatrix(input.joints.z) * input.weights.z
                        + paletteMatrix(input.joints.w) * input.weights.w;
    const float4x4 combined = mul(objectModel, skin);
    const float4 world = mul(combined, float4(input.position, 1.0))
                       + float4(worldOrigin.xyz, 0.0);
    output.position = mul(lightViewProjection, world);
    return output;
}
