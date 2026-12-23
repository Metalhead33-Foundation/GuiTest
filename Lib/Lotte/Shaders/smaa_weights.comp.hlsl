// SMAA 1x pass 2: blending weight calculation.
//
// Port of the reference SMAA 1x blending-weight pass (Jimenez et al., MIT licence):
// edge searches use the packed SearchTex, pattern areas use AreaTex, and the
// diagonal/corner branches follow the reference. This is luma-edge SMAA 1x with the
// default subsample index (no temporal 2x/4x pass).
#include "smaa_common.hlsl"

[[vk::binding(0, 0)]] Texture2D<float4> edgesTexture : register(t0);
[[vk::binding(1, 0)]] Texture2D<float2> areaTexture : register(t1);
[[vk::binding(2, 0)]] Texture2D<float> searchTexture : register(t2);
[[vk::binding(0, 1)]] SamplerState smaaSampler : register(s0);
[[vk::binding(0, 4)]] RWTexture2D<float4> weightsImage : register(u0);

float2 smaaSampleEdges(float2 uv) {
    return edgesTexture.SampleLevel(smaaSampler, uv, 0).rg;
}

float2 smaaSampleEdgesOffset(float2 uv, int2 offset) {
    return smaaSampleEdges(uv + float2(offset) * texelSize);
}

float2 smaaSearchDiag1(float2 uv, float2 dir, out float2 e) {
    float4 coord = float4(uv, -1.0, 1.0);
    const float3 stepSize = float3(texelSize, 1.0);
    [loop] while (coord.z < float(maxSearchStepsDiagonal - 1u) && coord.w > 0.9) {
        coord.xyz = mad(stepSize, float3(dir, 1.0), coord.xyz);
        e = smaaSampleEdges(coord.xy);
        coord.w = dot(e, float2(0.5, 0.5));
    }
    return coord.zw;
}

float2 smaaSearchDiag2(float2 uv, float2 dir, out float2 e) {
    float4 coord = float4(uv, -1.0, 1.0);
    coord.x += 0.25 * texelSize.x;
    const float3 stepSize = float3(texelSize, 1.0);
    [loop] while (coord.z < float(maxSearchStepsDiagonal - 1u) && coord.w > 0.9) {
        coord.xyz = mad(stepSize, float3(dir, 1.0), coord.xyz);
        e = smaaDecodeDiagBilinearAccess(smaaSampleEdges(coord.xy));
        coord.w = dot(e, float2(0.5, 0.5));
    }
    return coord.zw;
}

float2 smaaAreaDiag(float2 dist, float2 e, float offset) {
    float2 texcoord = mad(float2(SMAA_AREATEX_MAX_DISTANCE_DIAG, SMAA_AREATEX_MAX_DISTANCE_DIAG),
                          e, dist);
    texcoord = mad(SMAA_AREATEX_PIXEL_SIZE, texcoord, 0.5 * SMAA_AREATEX_PIXEL_SIZE);
    texcoord.x += 0.5;
    texcoord.y += SMAA_AREATEX_SUBTEX_SIZE * offset;
    return areaTexture.SampleLevel(smaaSampler, texcoord, 0);
}

void smaaMovc(bool2 condition, inout float2 variable, float2 value) {
    if (condition.x) variable.x = value.x;
    if (condition.y) variable.y = value.y;
}

void smaaMovc(bool4 condition, inout float4 variable, float4 value) {
    smaaMovc(condition.xy, variable.xy, value.xy);
    smaaMovc(condition.zw, variable.zw, value.zw);
}

float2 smaaCalculateDiagWeights(float2 uv, float2 e) {
    float2 weights = float2(0.0, 0.0);
    float4 d;
    float2 ending;
    if (e.r > 0.0) {
        d.xz = smaaSearchDiag1(uv, float2(-1.0, 1.0), ending);
        d.x += float(ending.y > 0.9);
    } else {
        d.xz = float2(0.0, 0.0);
    }
    d.yw = smaaSearchDiag1(uv, float2(1.0, -1.0), ending);

    [branch] if (d.x + d.y > 2.0) {
        float4 coords = mad(float4(-d.x + 0.25, d.x, d.y, -d.y - 0.25),
                            float4(texelSize.xy, texelSize.xy), uv.xyxy);
        float4 c;
        c.xy = smaaSampleEdgesOffset(coords.xy, int2(-1, 0));
        c.zw = smaaSampleEdgesOffset(coords.zw, int2(1, 0));
        c.yxwz = smaaDecodeDiagBilinearAccess(c.xyzw);
        float2 cc = mad(float2(2.0, 2.0), c.xz, c.yw);
        smaaMovc(bool2(step(0.9, d.zw)), cc, float2(0.0, 0.0));
        weights += smaaAreaDiag(d.xy, cc, 0.0);
    }

    d.xz = smaaSearchDiag2(uv, float2(-1.0, -1.0), ending);
    if (smaaSampleEdgesOffset(uv, int2(1, 0)).r > 0.0) {
        d.yw = smaaSearchDiag2(uv, float2(1.0, 1.0), ending);
        d.y += float(ending.y > 0.9);
    } else {
        d.yw = float2(0.0, 0.0);
    }

    [branch] if (d.x + d.y > 2.0) {
        float4 coords = mad(float4(-d.x, -d.x, d.y, d.y),
                            float4(texelSize.xy, texelSize.xy), uv.xyxy);
        float4 c;
        c.x = smaaSampleEdgesOffset(coords.xy, int2(-1, 0)).g;
        c.y = smaaSampleEdgesOffset(coords.xy, int2(0, -1)).r;
        c.z = smaaSampleEdgesOffset(coords.zw, int2(1, 0)).g;
        c.w = smaaSampleEdgesOffset(coords.zw, int2(1, 0)).r;
        float2 cc = mad(float2(2.0, 2.0), c.xz, c.yw);
        smaaMovc(bool2(step(0.9, d.zw)), cc, float2(0.0, 0.0));
        float2 diagonal = smaaAreaDiag(d.xy, cc, 0.0);
        weights += diagonal.gr;
    }
    return weights;
}
float smaaSearchLength(float2 e, float offset) {
    float2 scale = SMAA_SEARCHTEX_SIZE * float2(0.5, -1.0);
    float2 bias = SMAA_SEARCHTEX_SIZE * float2(offset, 1.0);
    scale += float2(-1.0, 1.0);
    bias += float2(0.5, -0.5);
    scale *= 1.0 / SMAA_SEARCHTEX_PACKED_SIZE;
    bias *= 1.0 / SMAA_SEARCHTEX_PACKED_SIZE;
    return searchTexture.SampleLevel(smaaSampler, mad(scale, e, bias), 0);
}

float smaaSearchXLeft(float2 uv, float end) {
    float2 e = float2(0.0, 1.0);
    [loop] while (uv.x > end && e.g > 0.8281 && e.r == 0.0) {
        e = smaaSampleEdges(uv);
        uv = mad(-float2(2.0, 0.0), texelSize, uv);
    }
    const float offset = mad(-(255.0 / 127.0), smaaSearchLength(e, 0.0), 3.25);
    return mad(texelSize.x, offset, uv.x);
}

float smaaSearchXRight(float2 uv, float end) {
    float2 e = float2(0.0, 1.0);
    [loop] while (uv.x < end && e.g > 0.8281 && e.r == 0.0) {
        e = smaaSampleEdges(uv);
        uv = mad(float2(2.0, 0.0), texelSize, uv);
    }
    const float offset = mad(-(255.0 / 127.0), smaaSearchLength(e, 0.5), 3.25);
    return mad(-texelSize.x, offset, uv.x);
}

float smaaSearchYUp(float2 uv, float end) {
    float2 e = float2(1.0, 0.0);
    [loop] while (uv.y > end && e.r > 0.8281 && e.g == 0.0) {
        e = smaaSampleEdges(uv);
        uv = mad(-float2(0.0, 2.0), texelSize, uv);
    }
    const float offset = mad(-(255.0 / 127.0), smaaSearchLength(e.gr, 0.0), 3.25);
    return mad(texelSize.y, offset, uv.y);
}

float smaaSearchYDown(float2 uv, float end) {
    float2 e = float2(1.0, 0.0);
    [loop] while (uv.y < end && e.r > 0.8281 && e.g == 0.0) {
        e = smaaSampleEdges(uv);
        uv = mad(float2(0.0, 2.0), texelSize, uv);
    }
    const float offset = mad(-(255.0 / 127.0), smaaSearchLength(e.gr, 0.5), 3.25);
    return mad(-texelSize.y, offset, uv.y);
}

float2 smaaArea(float2 dist, float e1, float e2, float offset) {
    float2 texcoord = mad(float2(SMAA_AREATEX_MAX_DISTANCE, SMAA_AREATEX_MAX_DISTANCE),
                          round(4.0 * float2(e1, e2)), dist);
    texcoord = mad(SMAA_AREATEX_PIXEL_SIZE, texcoord, 0.5 * SMAA_AREATEX_PIXEL_SIZE);
    texcoord.y = mad(SMAA_AREATEX_SUBTEX_SIZE, offset, texcoord.y);
    return areaTexture.SampleLevel(smaaSampler, texcoord, 0);
}

void smaaDetectHorizontalCornerPattern(inout float2 weights, float4 texcoord, float2 d) {
    const float2 leftRight = step(d.xy, d.yx);
    float2 rounding = (1.0 - cornerRounding / 100.0) * leftRight;
    rounding /= leftRight.x + leftRight.y;
    float2 factor = float2(1.0, 1.0);
    factor.x -= rounding.x * smaaSampleEdgesOffset(texcoord.xy, int2(0, 1)).r;
    factor.x -= rounding.y * smaaSampleEdgesOffset(texcoord.zw, int2(1, 1)).r;
    factor.y -= rounding.x * smaaSampleEdgesOffset(texcoord.xy, int2(0, -2)).r;
    factor.y -= rounding.y * smaaSampleEdgesOffset(texcoord.zw, int2(1, -2)).r;
    weights *= saturate(factor);
}

void smaaDetectVerticalCornerPattern(inout float2 weights, float4 texcoord, float2 d) {
    const float2 leftRight = step(d.xy, d.yx);
    float2 rounding = (1.0 - cornerRounding / 100.0) * leftRight;
    rounding /= leftRight.x + leftRight.y;
    float2 factor = float2(1.0, 1.0);
    factor.x -= rounding.x * smaaSampleEdgesOffset(texcoord.xy, int2(1, 0)).g;
    factor.x -= rounding.y * smaaSampleEdgesOffset(texcoord.zw, int2(1, 1)).g;
    factor.y -= rounding.x * smaaSampleEdgesOffset(texcoord.xy, int2(-2, 0)).g;
    factor.y -= rounding.y * smaaSampleEdgesOffset(texcoord.zw, int2(-2, 1)).g;
    weights *= saturate(factor);
}
[numthreads(8, 8, 1)]
void main(uint3 dispatchId : SV_DispatchThreadID) {
    const uint2 pixel = dispatchId.xy;
    const uint2 targetSize = uint2(round(1.0 / max(texelSize, float2(1e-6, 1e-6))));
    if (pixel.x >= targetSize.x || pixel.y >= targetSize.y) {
        return;
    }
    const float2 uv = smaaPixelUv(pixel);
    const float2 pixcoord = float2(pixel) + 0.5;
    const float4 offset0 = uv.xyxy + float4(-0.25, -0.125, 1.25, -0.125) * texelSize.xyxy;
    const float4 offset1 = uv.xyxy + float4(-0.125, -0.25, -0.125, 1.25) * texelSize.xyxy;
    const float4 offset2 = float4(offset0.x, offset0.z, offset1.y, offset1.w) +
        float4(-2.0, 2.0, -2.0, 2.0) * float(maxSearchSteps) * texelSize.xxyy;

    float4 weights = float4(0.0, 0.0, 0.0, 0.0);
    float2 e = smaaSampleEdges(uv).rg;

    [branch] if (e.g > 0.0) {
        weights.rg = smaaCalculateDiagWeights(uv, e);
        [branch] if (weights.r == -weights.g) {
            float2 d;
            float3 coords;
            coords.x = smaaSearchXLeft(offset0.xy, offset2.x);
            coords.y = offset1.y;
            d.x = coords.x;
            const float e1 = smaaSampleEdges(coords.xy).r;
            coords.z = smaaSearchXRight(offset0.zw, offset2.y);
            d.y = coords.z;
            d = abs(round(mad(float2(1.0 / texelSize.x, 1.0 / texelSize.x), d, -pixcoord.xx)));
            const float2 sqrtD = sqrt(d);
            const float e2 = smaaSampleEdgesOffset(coords.zy, int2(1, 0)).r;
            weights.rg = smaaArea(sqrtD, e1, e2, 0.0);
            coords.y = uv.y;
            smaaDetectHorizontalCornerPattern(weights.rg, coords.xyzy, d);
        } else {
            e.r = 0.0;
        }
    }

    [branch] if (e.r > 0.0) {
        float2 d;
        float3 coords;
        coords.y = smaaSearchYUp(offset1.xy, offset2.z);
        coords.x = offset0.x;
        d.x = coords.y;
        const float e1 = smaaSampleEdges(coords.xy).g;
        coords.z = smaaSearchYDown(offset1.zw, offset2.w);
        d.y = coords.z;
        d = abs(round(mad(float2(1.0 / texelSize.y, 1.0 / texelSize.y), d, -pixcoord.yy)));
        const float2 sqrtD = sqrt(d);
        const float e2 = smaaSampleEdgesOffset(coords.xz, int2(0, 1)).g;
        weights.ba = smaaArea(sqrtD, e1, e2, 0.0);
        coords.x = uv.x;
        smaaDetectVerticalCornerPattern(weights.ba, coords.xyxz, d);
    }

    weightsImage[pixel] = saturate(weights);
}
