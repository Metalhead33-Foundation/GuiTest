// Depth-only occluder geometry: world-space triangle list transformed to clip space.
[[vk::binding(0, 0)]] cbuffer OccluderConstants : register(b0) {
    column_major float4x4 viewProjection;
};

struct VsInput {
    float3 position : POSITION;
};

float4 main(VsInput input) : SV_Position {
    return mul(viewProjection, float4(input.position, 1.0));
}
