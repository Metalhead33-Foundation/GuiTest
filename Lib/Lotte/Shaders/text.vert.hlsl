struct VsInput {
    float2 position : POSITION;
    float2 uv : TEXCOORD0;
    float4 color : COLOR;
    float4 params : TEXCOORD1;
    float4 outlineColor : TEXCOORD2;
    float4 glowColor : TEXCOORD3;
    float4 effectParams : TEXCOORD4;
};

struct VsOutput {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
    float4 color : COLOR;
    float4 params : TEXCOORD1;
    float4 outlineColor : TEXCOORD2;
    float4 glowColor : TEXCOORD3;
    float4 effectParams : TEXCOORD4;
};

VsOutput main(VsInput input) {
    VsOutput output;
    output.position = float4(input.position, 0.0, 1.0);
    output.uv = input.uv;
    output.color = input.color;
    output.params = input.params;
    output.outlineColor = input.outlineColor;
    output.glowColor = input.glowColor;
    output.effectParams = input.effectParams;
    return output;
}
