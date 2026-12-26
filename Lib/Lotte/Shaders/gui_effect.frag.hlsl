[[vk::binding(0, 0)]] Texture2D<float4> sourceTex : register(t0);
[[vk::binding(0, 1)]] SamplerState guiSampler : register(s0);

struct VsOutput {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
    float4 color : COLOR;
    float4 params : TEXCOORD1;
    float4 extra : TEXCOORD2;
};

float hash12(float2 p) {
    float3 p3 = frac(float3(p.xyx) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return frac((p3.x + p3.y) * p3.z);
}

float4 main(VsOutput input) : SV_Target {
    float kind = input.extra.x;
    float intensity = input.params.x;
    float timeSec = input.params.y;
    float freq = input.params.z;

    if (kind < 0.5) {
        // BackdropBlur: 9-tap circular kernel blended with frosted tint color.
        float2 stepUv = input.extra.yz * max(intensity, 0.0);
        float4 sum = sourceTex.Sample(guiSampler, input.uv) * 0.2;
        sum += sourceTex.Sample(guiSampler, input.uv + float2(stepUv.x, 0.0)) * 0.1;
        sum += sourceTex.Sample(guiSampler, input.uv - float2(stepUv.x, 0.0)) * 0.1;
        sum += sourceTex.Sample(guiSampler, input.uv + float2(0.0, stepUv.y)) * 0.1;
        sum += sourceTex.Sample(guiSampler, input.uv - float2(0.0, stepUv.y)) * 0.1;
        float2 d = stepUv * 0.70710678;
        sum += sourceTex.Sample(guiSampler, input.uv + float2(d.x, d.y)) * 0.1;
        sum += sourceTex.Sample(guiSampler, input.uv + float2(-d.x, d.y)) * 0.1;
        sum += sourceTex.Sample(guiSampler, input.uv + float2(d.x, -d.y)) * 0.1;
        sum += sourceTex.Sample(guiSampler, input.uv + float2(-d.x, -d.y)) * 0.1;
        float3 frosted = lerp(sum.rgb, input.color.rgb, clamp(input.color.a * 0.5, 0.0, 1.0));
        return float4(frosted, max(sum.a, input.color.a));
    }

    float4 base = sourceTex.Sample(guiSampler, input.uv) * input.color;

    if (kind < 1.5) {
        // Scanlines.
        float lineWave = 0.5 + 0.5 * sin(input.uv.y * max(freq, 1.0) * 6.2831853 + timeSec * 2.0);
        float mod = 1.0 - clamp(intensity, 0.0, 1.0) * lineWave;
        return float4(base.rgb * mod, base.a);
    }

    if (kind < 2.5) {
        // Hologram: scanlines + vertical edge glow + rolling flicker band.
        float lineWave = 0.5 + 0.5 * sin(input.uv.y * max(freq, 60.0) * 6.2831853 + timeSec * 8.0);
        float band = smoothstep(0.0, 0.25, abs(frac(input.uv.y - timeSec * 0.25) - 0.5));
        float edge = max(abs(input.uv.x - 0.5), abs(input.uv.y - 0.5)) * 2.0;
        float flicker = 0.85 + 0.15 * sin(timeSec * 23.0 + input.uv.y * 5.0);
        float mod = (1.0 - 0.35 * clamp(intensity, 0.0, 1.0) * lineWave) * (0.9 + 0.1 * band) * flicker;
        float e = saturate(edge);
        float3 holo = base.rgb * mod + input.color.rgb * (e * e * e) * 0.25 * intensity;
        return float4(holo, base.a);
    }

    if (kind < 3.5) {
        // NightVision: luminance tint + vignette + film grain.
        float lum = dot(sourceTex.Sample(guiSampler, input.uv).rgb, float3(0.299, 0.587, 0.114));
        float grain = (hash12(input.uv * 256.0 + float2(timeSec * 17.0, timeSec * 31.0)) - 0.5) * 0.15 * intensity;
        float2 centered = (input.uv - 0.5) * 2.0;
        float vig = saturate(1.0 - dot(centered, centered) * 0.35 * intensity);
        float3 nv = input.color.rgb * saturate(lum * (1.0 + intensity * 0.35) + grain) * vig;
        return float4(nv, base.a);
    }

    // Sheen: animated diagonal specular highlight sweeping across the surface.
    float pos = input.uv.x * 0.7 + input.uv.y * 0.3;
    float sweep = frac(timeSec * max(freq, 0.25));
    float d = (pos - sweep) * 8.0;
    float band = exp(-(d * d)) * clamp(intensity, 0.0, 2.0);
    return float4(base.rgb + input.color.rgb * band, base.a);
}
