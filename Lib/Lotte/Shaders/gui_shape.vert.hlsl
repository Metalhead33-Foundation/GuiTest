struct VsInput {
    float2 position : POSITION;
    float2 localPos : TEXCOORD0;
    float4 fillColor : COLOR;
    float4 borderColor : TEXCOORD1;
    float4 shapeParams : TEXCOORD2;
    float4 cornerData : TEXCOORD3;
};

struct VsOutput {
    float4 position : SV_Position;
    float2 localPos : TEXCOORD0;
    float4 fillColor : COLOR;
    float4 borderColor : TEXCOORD1;
    float4 shapeParams : TEXCOORD2;
    float4 cornerData : TEXCOORD3;
};

VsOutput main(VsInput input) {
    VsOutput output;
    output.position = float4(input.position, 0.0, 1.0);
    output.localPos = input.localPos;
    output.fillColor = input.fillColor;
    output.borderColor = input.borderColor;
    output.shapeParams = input.shapeParams;
    output.cornerData = input.cornerData;
    return output;
}
