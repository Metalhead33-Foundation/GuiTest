struct VsInput {
    float2 position : POSITION;
    float2 uv : TEXCOORD0;
    float2 maskUv : TEXCOORD1;
    float4 color : COLOR;
    float4 maskParams : TEXCOORD2;
    float2 localPos : TEXCOORD3;
};

struct VsOutput {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
    float2 maskUv : TEXCOORD1;
    float4 color : COLOR;
    float4 maskParams : TEXCOORD2;
    float2 localPos : TEXCOORD3;
};

VsOutput main(VsInput input) {
    VsOutput output;
    output.position = float4(input.position, 0.0, 1.0);
    output.uv = input.uv;
    output.maskUv = input.maskUv;
    output.color = input.color;
    output.maskParams = input.maskParams;
    output.localPos = input.localPos;
    return output;
}
