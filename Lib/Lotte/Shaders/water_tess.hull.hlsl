// Water surface tessellation hull (tess-control) stage: distance-based triangle subdivision.
// Adjacent triangles sharing an edge evaluate `edgeTessFactor` from the same two endpoint
// positions and the same camera position, so shared edges receive identical factors (no cracks).
// Tessellation controls reuse reserved fields of `WaterBlock` so sizeof(WaterConstants) stays 160:
//   water.texelSize.z = minimum target edge length in world units (close to camera)
//   water.texelSize.w = distance scale added per world unit from the camera
//   water.foamColour.w = maximum tessellation factor (clamped to [1, 64])
#include "water_common.hlsl"

struct HsPoint {
    [[vk::location(0)]] float3 position : POSITION;
};

struct PatchConstants {
    float edges[3] : SV_TessFactor;
    float inside : SV_InsideTessFactor;
};

float edgeTessFactor(float3 a, float3 b, float minEdge, float distScale, float maxFactor) {
    const float edgeLen = length(b - a);
    const float midDist = length(0.5 * (a + b) - cameraPosition.xyz);
    const float targetLen = max(minEdge + midDist * distScale, 1e-3);
    return clamp(edgeLen / targetLen, 1.0, maxFactor);
}

PatchConstants PatchConstantFunction(InputPatch<HsPoint, 3> patch) {
    const float minEdge = max(water.texelSize.z, 1e-3);
    const float distScale = max(water.texelSize.w, 0.0);
    const float maxFactor = clamp(water.foamColour.w, 1.0, 64.0);
    PatchConstants constants;
    constants.edges[0] = edgeTessFactor(patch[1].position, patch[2].position, minEdge, distScale, maxFactor);
    constants.edges[1] = edgeTessFactor(patch[2].position, patch[0].position, minEdge, distScale, maxFactor);
    constants.edges[2] = edgeTessFactor(patch[0].position, patch[1].position, minEdge, distScale, maxFactor);
    constants.inside = (constants.edges[0] + constants.edges[1] + constants.edges[2]) / 3.0;
    return constants;
}

[domain("tri")]
[partitioning("fractional_odd")]
[outputtopology("triangle_cw")]
[outputcontrolpoints(3)]
[patchconstantfunc("PatchConstantFunction")]
HsPoint main(InputPatch<HsPoint, 3> patch, uint id : SV_OutputControlPointID) {
    return patch[id];
}
