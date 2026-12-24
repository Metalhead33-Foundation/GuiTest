// Cluster-grid 3D fog volume fill, mirroring `Lotte::Gfx::buildFroxelVolume`.
//
// One invocation writes one RGBA16F voxel: rgb is phase-free scattered radiance for the
// segment, a is the segment transmittance. The composite (`fog.comp.hlsl`) applies the
// view-dependent Henyey-Greenstein phase and integrates the bounded view ray.
[[vk::binding(0, 2)]] cbuffer FogConstants : register(b0) {
    column_major float4x4 inverseViewProjection;
    float4 cameraPosition;
    float4 parameters;    // x density, y anisotropy, z max distance
    float4 scattering;    // rgb
    float4 lightDirection; // xyz
    float4 lightColour;   // rgb
    float4 texelSize;     // x/y one texel, z y-flip flag
    uint4 froxelGrid;     // x/y/z volume dimensions, w reserved
    float4 sliceDepth;    // x near plane, y far plane, z logarithmic flag
};

[[vk::binding(0, 4)]] RWTexture3D<float4> volumeTexture : register(u0);

[numthreads(8, 8, 4)]
void main(uint3 dispatchId : SV_DispatchThreadID) {
    if (dispatchId.x >= froxelGrid.x || dispatchId.y >= froxelGrid.y
        || dispatchId.z >= froxelGrid.z) {
        return;
    }
    const float depth = float(max(froxelGrid.z, 1u));
    // Slice thickness: `maxDistance / depth` when the slices are linear, or the gap between two
    // logarithmic boundaries `n (f/n)^((k+1)/depth) - n (f/n)^(k/depth)` - the same distribution
    // the cluster grid uses (`clusterSliceViewDepth` on the CPU side).
    float cellThickness = max(parameters.z, 0.0) / depth;
    if (sliceDepth.z > 0.5 && sliceDepth.x > 0.0 && sliceDepth.y > sliceDepth.x) {
        const float ratio = sliceDepth.y / sliceDepth.x;
        const float k = float(dispatchId.z);
        cellThickness = sliceDepth.x * (pow(ratio, (k + 1.0) / depth) - pow(ratio, k / depth));
    }
    const float transmittance = exp(-max(parameters.x, 0.0) * cellThickness);
    const float3 inscatter = scattering.rgb * lightColour.rgb * (1.0 - transmittance);
    volumeTexture[dispatchId] = float4(inscatter, transmittance);
}
