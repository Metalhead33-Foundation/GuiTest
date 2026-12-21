// Linearly-transformed-cosine (LTC) quad-area-light evaluation for `lambert.frag.hlsl`, the
// HLSL twin of `Material::LtcTable` / `LtcDetail::evaluateQuad` / `areaLightLtcSpecular`
// (`Lotte/Material/LteLtc.hpp`). The 64 x 64 Heitz table (`LteLtcTableData.inc`) is bound as a
// storage buffer at slot 3 of set 3: two `float4` texels per cell instead of two sampled
// textures, because the forward fragment stage already sits at the 32-sampler GL ceiling.
#ifndef LOTTE_LTC_QUAD_HLSL
#define LOTTE_LTC_QUAD_HLSL

[[vk::binding(3, 3)]] StructuredBuffer<float4> ltcTable : register(t14);

// One table cell: texel 0 is `(Minv[0][0], Minv[0][2], Minv[2][0], Minv[2][2])` normalised by
// `Minv[1][1]`, texel 1 is `(lobe magnitude, Schlick grazing term, 0, 0)`.
void ltcFetchCell(uint x, uint y, out float4 t1, out float2 t2) {
    const uint base = (y * 64u + x) * 2u;
    t1 = ltcTable[base];
    const float4 second = ltcTable[base + 1u];
    t2 = second.xy;
}

// Bilinear lookup at `(roughness, sqrt(1 - N·V))`, matching `LtcTable::lookup`: the table axes
// are x = perceptual roughness and y = sqrt(1 - N·V), both sampled at texel centres.
void ltcLookup(float roughness, float nDotV, out float4 t1, out float2 t2) {
    const float2 coord = float2(saturate(roughness), sqrt(saturate(1.0 - nDotV))) * 63.0;
    const float2 clamped = clamp(coord, float2(0.0, 0.0), float2(63.0, 63.0));
    const uint2 base = min(uint2(floor(clamped)), uint2(63u, 63u));
    const uint2 next = min(base + 1u, uint2(63u, 63u));
    const float2 f = clamped - float2(base);
    float4 t1a, t1b, t1c, t1d;
    float2 t2a, t2b, t2c, t2d;
    ltcFetchCell(base.x, base.y, t1a, t2a);
    ltcFetchCell(next.x, base.y, t1b, t2b);
    ltcFetchCell(base.x, next.y, t1c, t2c);
    ltcFetchCell(next.x, next.y, t1d, t2d);
    t1 = lerp(lerp(t1a, t1b, f.x), lerp(t1c, t1d, f.x), f.y);
    t2 = lerp(lerp(t2a, t2b, f.x), lerp(t2c, t2d, f.x), f.y);
}

// Edge integral of the clamped cosine: the reference shader's polynomial approximation of
// `theta / (2 pi sin(theta))`, returned as the `.z` contribution of `(v1 x v2)`.
float ltcIntegrateEdge(float3 v1, float3 v2) {
    const float x = dot(v1, v2);
    const float y = abs(x);
    const float a = 0.8543985 + (0.4965155 + 0.0145206 * y) * y;
    const float b = 3.4175940 + (4.1616724 + y) * y;
    const float v = a / b;
    const float thetaSinTheta = (x > 0.0) ? v : 0.5 * rsqrt(max(1.0 - x * x, 1e-7)) - v;
    return cross(v1, v2).z * thetaSinTheta;
}

// Clips the transformed quad to the upper hemisphere (`z > 0`), preserving the reference
// `ClipQuadToHorizon` branch order and duplicating closing vertices for the 3/4-vertex cases.
int ltcClipQuadToHorizon(inout float3 L[5]) {
    int config = 0;
    if (L[0].z > 0.0) config += 1;
    if (L[1].z > 0.0) config += 2;
    if (L[2].z > 0.0) config += 4;
    if (L[3].z > 0.0) config += 8;
    int n = 0;
    switch (config) {
    case 0:
        break;
    case 1:
        n = 3;
        L[1] = -L[1].z * L[0] + L[0].z * L[1];
        L[2] = -L[3].z * L[0] + L[0].z * L[3];
        break;
    case 2:
        n = 3;
        L[0] = -L[0].z * L[1] + L[1].z * L[0];
        L[2] = -L[2].z * L[1] + L[1].z * L[2];
        break;
    case 3:
        n = 4;
        L[2] = -L[2].z * L[1] + L[1].z * L[2];
        L[3] = -L[3].z * L[0] + L[0].z * L[3];
        break;
    case 4:
        n = 3;
        L[0] = -L[3].z * L[2] + L[2].z * L[3];
        L[1] = -L[1].z * L[2] + L[2].z * L[1];
        break;
    case 5:
        n = 0;
        break;
    case 6:
        n = 4;
        L[0] = -L[0].z * L[1] + L[1].z * L[0];
        L[3] = -L[3].z * L[2] + L[2].z * L[3];
        break;
    case 7:
        n = 5;
        L[4] = -L[3].z * L[0] + L[0].z * L[3];
        L[3] = -L[3].z * L[2] + L[2].z * L[3];
        break;
    case 8:
        n = 3;
        L[0] = -L[0].z * L[3] + L[3].z * L[0];
        L[1] = -L[2].z * L[3] + L[3].z * L[2];
        L[2] = L[3];
        break;
    case 9:
        n = 4;
        L[1] = -L[1].z * L[0] + L[0].z * L[1];
        L[2] = -L[2].z * L[3] + L[3].z * L[2];
        break;
    case 10:
        n = 0;
        break;
    case 11:
        n = 5;
        L[4] = L[3];
        L[3] = -L[2].z * L[3] + L[3].z * L[2];
        L[2] = -L[2].z * L[1] + L[1].z * L[2];
        break;
    case 12:
        n = 4;
        L[1] = -L[1].z * L[2] + L[2].z * L[1];
        L[0] = -L[0].z * L[3] + L[3].z * L[0];
        break;
    case 13:
        n = 5;
        L[4] = L[3];
        L[3] = L[2];
        L[2] = -L[1].z * L[2] + L[2].z * L[1];
        L[1] = -L[1].z * L[0] + L[0].z * L[1];
        break;
    case 14:
        n = 5;
        L[4] = -L[0].z * L[3] + L[3].z * L[0];
        L[0] = -L[0].z * L[1] + L[1].z * L[0];
        break;
    default:
        n = 4;
        break;
    }
    if (n == 3) L[3] = L[0];
    if (n == 4) L[4] = L[0];
    return n;
}

// The transformed-cosine integral of the quad: rotate the corner offsets into the tangent frame
// around the view direction, apply the inverse LTC transform, clip to the transformed upper
// hemisphere and sum the edge integrals.
float ltcEvaluateQuad(float3 n, float3 v, float3 p, float4 t1, float3 corners[4]) {
    const float3 N = normalize(n);
    const float3 V = normalize(v);
    const float3 rawTangent = V - N * dot(V, N);
    const float tangentLengthSquared = dot(rawTangent, rawTangent);
    const float3 fallbackAxis = abs(N.y) < 0.9 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0);
    const float3 tangent = tangentLengthSquared > 1e-8
        ? rawTangent * rsqrt(tangentLengthSquared)
        : normalize(cross(N, fallbackAxis));
    const float3 bitangent = cross(N, tangent);
    float3 L[5];
    [unroll] for (int i = 0; i < 4; ++i) {
        const float3 offset = corners[i] - p;
        const float3 local = float3(dot(tangent, offset), dot(bitangent, offset),
            dot(N, offset));
        L[i] = float3(t1.x * local.x + t1.z * local.z, local.y,
            t1.y * local.x + t1.w * local.z);
    }
    L[4] = L[0];
    const int count = ltcClipQuadToHorizon(L);
    if (count == 0) return 0.0;
    [unroll] for (int i = 0; i < 5; ++i) L[i] = normalize(L[i]);
    float sum = ltcIntegrateEdge(L[0], L[1]) + ltcIntegrateEdge(L[1], L[2])
        + ltcIntegrateEdge(L[2], L[3]);
    if (count >= 4) sum += ltcIntegrateEdge(L[3], L[4]);
    if (count == 5) sum += ltcIntegrateEdge(L[4], L[0]);
    // The edge-integral sign follows the light polygon's winding; `AreaLight` is two-sided, so
    // the emitted integral is the unsigned magnitude.
    return abs(sum);
}

#endif // LOTTE_LTC_QUAD_HLSL

