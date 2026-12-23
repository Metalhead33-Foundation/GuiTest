// In-place radix-2 Cooley-Tukey FFT of the ocean spectrum, the GPU twin of `Elv::Util::fft2D`.
//
// One group transforms one line of one channel: `group = channel * N + sequence`, where a channel is a
// `float4` holding two independent complex pairs (`xy`, `zw`). `layout.w == 0` transforms rows,
// `layout.w == 1` transforms columns. The `float4[2][256]` groupshared ping-pong is 8 KiB - inside
// the 32 KiB Direct3D 11 SM 5 budget (A-WA's `float4[2][1024]` is not used). `N` is a runtime
// value and a power of two; threads past `N` load nothing, hit every barrier and write nothing.
#include "ocean_common.hlsl"

[[vk::binding(0, 3)]] RWStructuredBuffer<float4> spectrum : register(u0);

groupshared float4 fftBuffer[2][256];

[numthreads(256, 1, 1)]
void main(uint3 group : SV_GroupID, uint3 threadId : SV_GroupThreadID) {
    const uint n = max(ocean.layout.x, 1u);
    const uint cascades = max(ocean.layout.y, 1u);
    const uint channels = 2u * cascades;
    const uint groupIndex = group.x;
    if (groupIndex >= channels * n || n > 256u) {
        return;
    }
    const uint channel = groupIndex / n;
    const uint sequence = groupIndex % n;
    const uint thread = threadId.x;
    const bool columns = ocean.layout.w > 0u;
    const uint texels = n * n;
    const uint base = channel * texels;
    const uint element = columns ? thread * n + sequence : sequence * n + thread;

    float4 value = float4(0.0, 0.0, 0.0, 0.0);
    if (thread < n) {
        value = spectrum[base + element];
    }
    fftBuffer[0][thread] = value;
    GroupMemoryBarrierWithGroupSync();

    uint flag = 0u;
    const uint stages = firstbithigh(n);
    for (uint step = 0u; step < stages; ++step) {
        const uint block = n >> (step + 1u);
        const uint groupStart = block * (thread / block);
        const uint partner = (groupStart + thread) % n;
        // exp(+i 2π w / N) is the inverse transform's twiddle.
        const float angle = 6.283185307179586 * float(groupStart) / float(n);
        const float2 twiddle = float2(cos(angle), sin(angle));
        float4 first = float4(0.0, 0.0, 0.0, 0.0);
        float4 other = float4(0.0, 0.0, 0.0, 0.0);
        if (thread < n) {
            first = fftBuffer[flag][partner];
            other = fftBuffer[flag][partner + block];
        }
        const float4 rotated = float4(oceanComplexMultiply(twiddle, other.xy),
                                      oceanComplexMultiply(twiddle, other.zw));
        fftBuffer[1u - flag][thread] = first + rotated;
        flag = 1u - flag;
        GroupMemoryBarrierWithGroupSync();
    }

    if (thread < n) {
        spectrum[base + element] = fftBuffer[flag][thread];
    }
}
