// Mesh-decal vertex stage: transforms a clipped world-space decal triangle and passes its UV.
[[vk::binding(0, 2)]] cbuffer DecalMeshConstants : register(b0) {
    column_major float4x4 viewProjection;
    float4 parameters; // x opacity, y/z/w reserved
};

struct VsInput {
    float3 position : POSITION;
    float2 uv : TEXCOORD0;
};

struct VsOutput {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

VsOutput main(VsInput input) {
    VsOutput output;
    output.position = mul(viewProjection, float4(input.position, 1.0));
    output.uv = input.uv;
    return output;
}
