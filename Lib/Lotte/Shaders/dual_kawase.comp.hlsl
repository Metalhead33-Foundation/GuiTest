// Dual-Kawase blur, mirroring `Lotte::Gfx::dualKawaseDown` / `dualKawaseUp`.
//
// One dispatch is one level of the chain. `mode == 0` is the down kernel: centre tap weight 4,
// four diagonal taps at half a destination texel weight 1, divided by 8. `mode == 1` is the up
// kernel: four axis taps at one destination texel weight 1, four diagonal taps weight 2, divided
// by 12. Offsets and the pixel-centre UV are in the *destination* texel units, so the same
// shader serves every level of both chains.
//
// The kernel weights follow the dual-Kawase formulation published in Marius Bjørge's
// *Bandwidth-Efficient Rendering* notes and implemented by AcerolaFX-Godot (MIT, Copyright (c)
// 2026 Acerola, https://github.com/GarrettGunnell/AcerolaFX-Godot).
//
// Binding convention (KaldiVK/README.md): sampled images in set 0, samplers in set 1, uniform
// buffers in set 2, storage buffers in set 3, storage images in set 4.
struct DualKawaseConstants {
    float4 params;    // x sampleDistance, y mode (0 down / 1 up), z targetWidth, w targetHeight
    float4 texelSize; // x/y one destination texel, z/w reserved
};

[[vk::binding(0, 0)]] Texture2D<float4> sourceTexture : register(t0);
[[vk::binding(0, 1)]] SamplerState sourceSampler : register(s0);
[[vk::binding(0, 3)]] StructuredBuffer<DualKawaseConstants> constants : register(t1);
[[vk::binding(0, 4)]] RWTexture2D<float4> destinationTexture : register(u0);

float3 sampleAt(float2 uv) {
    return sourceTexture.SampleLevel(sourceSampler, uv, 0).rgb;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    const DualKawaseConstants c = constants[0];
    const uint targetWidth = uint(c.params.z + 0.5);
    const uint targetHeight = uint(c.params.w + 0.5);
    if (id.x >= targetWidth || id.y >= targetHeight) {
        return;
    }
    const float2 uv = (float2(id.xy) + 0.5) * c.texelSize.xy;
    const float2 texel = c.texelSize.xy * max(c.params.x, 1e-3);
    const float2 halfOffset = texel * 0.5;

    float3 sum = 0.0;
    if (c.params.y < 0.5) {
        sum = 4.0 * sampleAt(uv);
        sum += sampleAt(uv - halfOffset);
        sum += sampleAt(uv + float2(halfOffset.x, -halfOffset.y));
        sum += sampleAt(uv + float2(-halfOffset.x, halfOffset.y));
        sum += sampleAt(uv + halfOffset);
        sum /= 8.0;
    } else {
        sum = sampleAt(uv + float2(-texel.x, 0.0));
        sum += sampleAt(uv + float2(-halfOffset.x, halfOffset.y)) * 2.0;
        sum += sampleAt(uv + float2(0.0, texel.y));
        sum += sampleAt(uv + halfOffset) * 2.0;
        sum += sampleAt(uv + float2(texel.x, 0.0));
        sum += sampleAt(uv + float2(halfOffset.x, -halfOffset.y)) * 2.0;
        sum += sampleAt(uv + float2(0.0, -texel.y));
        sum += sampleAt(uv - halfOffset) * 2.0;
        sum /= 12.0;
    }
    destinationTexture[id.xy] = float4(sum, 1.0);
}
