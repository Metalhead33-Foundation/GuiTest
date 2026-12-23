// Inverse DFT height field, mirroring `Lotte::Gfx::inverseDftHeights`.
// Spectrum texels are `(real, imag)` pairs in a flat `float2` storage buffer.
struct OceanSettingsBlock {
    uint4 parameters; // x size, y/z/w reserved
};

[[vk::binding(0, 3)]] StructuredBuffer<float2> spectrum : register(t0);
[[vk::binding(1, 3)]] StructuredBuffer<OceanSettingsBlock> settings : register(t1);
[[vk::binding(2, 3)]] RWStructuredBuffer<float> heights : register(u2);

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const uint n = max(settings[0].parameters.x, 1u);
    if (id.x >= n || id.y >= n) {
        return;
    }
    const float twoPi = 6.28318530718;
    float height = 0.0;
    for (uint v = 0u; v < n; ++v) {
        for (uint u = 0u; u < n; ++u) {
            const float angle = twoPi * (float(u) * float(id.x) + float(v) * float(id.y)) / float(n);
            const float2 coefficient = spectrum[v * n + u];
            height += coefficient.x * cos(angle) - coefficient.y * sin(angle);
        }
    }
    heights[id.y * n + id.x] = height;
}
