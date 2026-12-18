// Bezier hull (tess-control) stage: 16 control points per patch, integer quad partitioning.
[[vk::binding(0, 0)]] cbuffer BezierConstants : register(b0) {
    column_major float4x4 viewProjection;
    float4 tessellation; // x segments per edge, y/z/w reserved
};

struct HsPoint {
    float3 position : POSITION;
};

struct PatchConstants {
    float edges[4] : SV_TessFactor;
    float inside[2] : SV_InsideTessFactor;
};

PatchConstants PatchConstantFunction(InputPatch<HsPoint, 16> patch) {
    PatchConstants constants;
    const float level = max(1.0, floor(tessellation.x + 0.5));
    constants.edges[0] = level;
    constants.edges[1] = level;
    constants.edges[2] = level;
    constants.edges[3] = level;
    constants.inside[0] = level;
    constants.inside[1] = level;
    return constants;
}

[domain("quad")]
[partitioning("integer")]
[outputtopology("triangle_cw")]
[outputcontrolpoints(16)]
[patchconstantfunc("PatchConstantFunction")]
HsPoint main(InputPatch<HsPoint, 16> patch, uint id : SV_OutputControlPointID) {
    return patch[id];
}
