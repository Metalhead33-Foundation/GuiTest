// One-pass irradiance probe update, mirroring `Gfx::updateProbeGrid`.
struct ProbeUpdateBlock {
    float4 boundsMin;
    float4 boundsMax;
    uint4 counts; // x/y/z counts, w maxProbes
    float4 ambient; // rgb ambient irradiance
    float4 lightPositionRange; // xyz light position, w range
    float4 lightColour; // rgb
};

[[vk::binding(0, 3)]] RWStructuredBuffer<float4> probes : register(u0);
[[vk::binding(1, 3)]] StructuredBuffer<ProbeUpdateBlock> settings : register(t1);

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const ProbeUpdateBlock block = settings[0];
    const uint maxProbes = block.counts.w;
    if (id.x >= maxProbes) {
        return;
    }
    const uint cx = max(block.counts.x, 1u);
    const uint cy = max(block.counts.y, 1u);
    const uint cz = max(block.counts.z, 1u);
    const uint total = cx * cy * cz;
    if (id.x >= total) {
        return;
    }
    const uint x = id.x % cx;
    const uint y = (id.x / cx) % cy;
    const uint z = id.x / (cx * cy);
    const float3 extent = block.boundsMax.xyz - block.boundsMin.xyz;
    const float3 coordinate = float3(
        cx > 1u ? float(x) / float(cx - 1u) : 0.0,
        cy > 1u ? float(y) / float(cy - 1u) : 0.0,
        cz > 1u ? float(z) / float(cz - 1u) : 0.0);
    const float3 position = block.boundsMin.xyz + extent * coordinate;
    const float range = max(block.lightPositionRange.w, 1e-4);
    const float distance = length(position - block.lightPositionRange.xyz);
    const float falloff = saturate(1.0 - distance / range);
    const float3 irradiance = block.ambient.rgb
        + block.lightColour.rgb * (falloff * falloff);
    probes[id.x] = float4(irradiance, 1.0);
}
