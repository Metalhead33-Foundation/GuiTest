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
};

[[vk::binding(0, 4)]] RWTexture3D<float4> volumeTexture : register(u0);

[numthreads(8, 8, 4)]
void main(uint3 dispatchId : SV_DispatchThreadID) {
    if (dispatchId.x >= froxelGrid.x || dispatchId.y >= froxelGrid.y
        || dispatchId.z >= froxelGrid.z) {
        return;
    }
    const float depth = float(max(froxelGrid.z, 1u));
    const float cellThickness = max(parameters.z, 0.0) / depth;
    const float transmittance = exp(-max(parameters.x, 0.0) * cellThickness);
    const float3 inscatter = scattering.rgb * lightColour.rgb * (1.0 - transmittance);
    volumeTexture[dispatchId] = float4(inscatter, transmittance);
}
