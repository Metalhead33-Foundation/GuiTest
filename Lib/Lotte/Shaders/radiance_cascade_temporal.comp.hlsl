// The temporal blend of the radiance-cascade passes (`Gfx::RadianceCascadePass`, temporal enabled).
//
// A world-space cascade carries no camera in its indices - probes sit in the world - so temporal
// reuse is a *blend*, not a reprojection: `blended = mix(history, current, blend)` over every
// interval of the chain, radiance and transmittance both. It is the GPU twin of
// `Gfx::blendRadianceCascades`. One flat dispatch per frame, after the levels have been written;
// both the cascade buffer and the history buffer are written with the blend, so the next frame
// reads the previous result as its history. A `blend` of 1 (or a scene cut, which sets it for one
// frame) discards the history.
//
// One module serves both domains: the blend does not care whether a texel is a fan direction or a
// cube-map texel.
struct TemporalBlock {
    uint count;     // intervals in the chain (both buffers hold this many)
    float blend;    // weight of the current frame in [0, 1]
    uint reserved0;
    uint reserved1;
};

[[vk::binding(0, 3)]] RWStructuredBuffer<float4> cascadeBuffer : register(u0);
[[vk::binding(1, 3)]] RWStructuredBuffer<float4> historyBuffer : register(u1);
[[vk::binding(2, 3)]] StructuredBuffer<TemporalBlock> temporalBlock : register(t2);

[numthreads(64, 1, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID) {
    const TemporalBlock block = temporalBlock[0];
    if (dispatchId.x >= block.count) {
        return;
    }
    const float4 current = cascadeBuffer[dispatchId.x];
    const float4 blended = lerp(historyBuffer[dispatchId.x], current, saturate(block.blend));
    cascadeBuffer[dispatchId.x] = blended;
    historyBuffer[dispatchId.x] = blended;
}
