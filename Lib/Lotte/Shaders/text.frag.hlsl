[[vk::binding(0, 0)]] Texture2D<float4> textTexture : register(t0);
[[vk::binding(0, 1)]] SamplerState textSampler : register(s0);

struct VsOutput {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
    float4 color : COLOR;
    float4 params : TEXCOORD1;
    float4 outlineColor : TEXCOORD2;
    float4 glowColor : TEXCOORD3;
    float4 effectParams : TEXCOORD4;
};

float median3(float r, float g, float b) {
    return max(min(r, g), min(max(r, g), b));
}

float4 main(VsOutput input) : SV_Target {
    if (input.params.x > 2.5) {
        // Solid mode: underline and strikethrough quads. The quad is expanded by
        // one pixel around the intended line, so fwidth() gives its pixel size and
        // the distance to the intended edge can fade the extra margin out.
        float2 uvWidth = max(fwidth(input.uv), float2(1.0e-5, 1.0e-5));
        float2 edgeDistance = min(input.uv, 1.0 - input.uv) / uvWidth - 1.0;
        float coverage = saturate(min(edgeDistance.x, edgeDistance.y) + 0.5);
        return float4(input.color.rgb, input.color.a * coverage);
    }
    float4 raw = textTexture.Sample(textSampler, input.uv);
    float distance = (input.params.x < 0.5) ? raw.r : median3(raw.r, raw.g, raw.b);
    float pxRange = max(sqrt(max(input.params.y, 1.0) * max(input.params.z, 1.0)), 1.0);
    // params.w is the weight threshold offset *in pixels*, so it belongs in the
    // distance domain, not in the alpha domain: adding it after the pxRange
    // conversion made a 1.4 px dilation saturate the whole glyph quad (the padding
    // runway too), which turned a bold title into a blob. Positive dilates,
    // negative thins.
    float weightOffset = input.params.w / pxRange;
    float signedPx = (distance - 0.5 + weightOffset) * pxRange;
    float soft = max(input.effectParams.z, 0.0);
    float fillCoverage = (soft > 1.0e-4)
        ? saturate(signedPx / (1.0 + soft * 2.0) + 0.5)
        : saturate(signedPx + 0.5);

    float outlinePx = max(input.effectParams.x, 0.0);
    float glowPx = max(input.effectParams.y, 0.0);
    if (outlinePx <= 1.0e-4 && glowPx <= 1.0e-4) {
        return float4(input.color.rgb, input.color.a * fillCoverage);
    }

    float fillA = input.color.a * fillCoverage;
    float3 premul = input.color.rgb * fillA;
    float outAlpha = fillA;

    if (outlinePx > 1.0e-4 && input.outlineColor.a > 1.0e-4) {
        float outlineCov = saturate(signedPx + outlinePx + 0.5);
        float strokeA = input.outlineColor.a * outlineCov;
        premul = premul + input.outlineColor.rgb * strokeA * (1.0 - outAlpha);
        outAlpha = outAlpha + strokeA * (1.0 - outAlpha);
    }

    if (glowPx > 1.0e-4 && input.glowColor.a > 1.0e-4) {
        float edge0 = -outlinePx - glowPx;
        float edge1 = -outlinePx + 0.5;
        float glowCov = smoothstep(edge0, edge1, signedPx);
        float glowA = input.glowColor.a * glowCov;
        premul = premul + input.glowColor.rgb * glowA * (1.0 - outAlpha);
        outAlpha = outAlpha + glowA * (1.0 - outAlpha);
    }

    if (outAlpha <= 1.0e-5) {
        return float4(0.0, 0.0, 0.0, 0.0);
    }
    return float4(premul / outAlpha, outAlpha);
}
