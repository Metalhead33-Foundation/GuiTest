// Bezier fragment stage: visualises the geometric normal (the CPU reference carries no texture).
struct DsInput {
    float4 position : SV_Position;
    float3 world : POSITION;
    float3 normal : NORMAL;
    float2 uv : TEXCOORD0;
};

float4 main(DsInput input) : SV_Target {
    return float4(input.normal * 0.5 + 0.5, 1.0);
}
