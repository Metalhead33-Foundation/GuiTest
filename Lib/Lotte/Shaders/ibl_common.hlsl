// Shared cubemap-direction/array-layer and sampling helpers for the IBL prefilter and the
// forward shader. The face mapping is the HLSL twin of the anonymous helpers in
// `Material/LteEnvironment.cpp`; the CPU reference and every GPU writer/reader must use the
// same `+X,-X,+Y,-Y,+Z,-Z` face order.
#ifndef LOTTE_IBL_COMMON_HLSL
#define LOTTE_IBL_COMMON_HLSL

static const float kIblPi = 3.141592653589793;

float3 iblFaceDirection(uint face, float2 uv) {
    const float sc = uv.x * 2.0 - 1.0;
    const float tc = uv.y * 2.0 - 1.0;
    float3 direction;
    switch (face % 6u) {
        case 0u: direction = float3(1.0, -tc, -sc); break;
        case 1u: direction = float3(-1.0, -tc, sc); break;
        case 2u: direction = float3(sc, 1.0, tc); break;
        case 3u: direction = float3(sc, -1.0, -tc); break;
        case 4u: direction = float3(sc, -tc, 1.0); break;
        default: direction = float3(-sc, -tc, -1.0); break;
    }
    return normalize(direction);
}

float2 iblCubeFaceUv(float3 direction, out uint face) {
    const float3 d = normalize(direction);
    const float3 absolute = abs(d);
    float major = 0.0;
    float sc = 0.0;
    float tc = 0.0;
    if (absolute.x >= absolute.y && absolute.x >= absolute.z) {
        major = absolute.x;
        if (d.x >= 0.0) {
            face = 0u; sc = -d.z; tc = -d.y;
        } else {
            face = 1u; sc = d.z; tc = -d.y;
        }
    } else if (absolute.y >= absolute.x && absolute.y >= absolute.z) {
        major = absolute.y;
        if (d.y >= 0.0) {
            face = 2u; sc = d.x; tc = d.z;
        } else {
            face = 3u; sc = d.x; tc = -d.z;
        }
    } else {
        major = absolute.z;
        if (d.z >= 0.0) {
            face = 4u; sc = d.x; tc = -d.y;
        } else {
            face = 5u; sc = -d.x; tc = -d.y;
        }
    }
    const float inverse = 1.0 / max(major, 1e-20);
    return float2((sc * inverse + 1.0) * 0.5, (tc * inverse + 1.0) * 0.5);
}

void iblBasisFromNormal(float3 normal, out float3 tangent, out float3 bitangent) {
    const float3 helper = abs(normal.y) < 0.999 ? float3(0.0, 1.0, 0.0)
                                                 : float3(1.0, 0.0, 0.0);
    tangent = normalize(cross(helper, normal));
    bitangent = cross(normal, tangent);
}

float iblRadicalInverse(uint index, uint base) {
    float result = 0.0;
    float fraction = 1.0 / float(base);
    uint value = index;
    while (value > 0u) {
        result += float(value % base) * fraction;
        value /= base;
        fraction /= float(base);
    }
    return result;
}

float2 iblHammersley(uint index, uint count) {
    const float u = (float(index) + 0.5) / float(max(count, 1u));
    return float2(u, iblRadicalInverse(index, 2u));
}

#endif // LOTTE_IBL_COMMON_HLSL
