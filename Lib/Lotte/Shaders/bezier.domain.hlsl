// Bezier domain (tess-evaluation) stage: evaluates the bicubic patch with the same Bernstein
// basis as `Gfx::evaluateBezierPatch` and writes world position, normal and (u, v).
[[vk::binding(0, 2)]] cbuffer BezierConstants : register(b0) {
    column_major float4x4 viewProjection;
    float4 tessellation;
};

struct HsPoint {
    float3 position : POSITION;
};

struct PatchConstants {
    float edges[4] : SV_TessFactor;
    float inside[2] : SV_InsideTessFactor;
};

struct DsOutput {
    float4 position : SV_Position;
    float3 world : POSITION;
    float3 normal : NORMAL;
    float2 uv : TEXCOORD0;
};

float4 bernstein(float t) {
    const float u = 1.0 - t;
    return float4(u * u * u, 3.0 * u * u * t, 3.0 * u * t * t, t * t * t);
}

float4 bernsteinDerivative(float t) {
    const float u = 1.0 - t;
    return float4(-3.0 * u * u, 3.0 * u * u - 6.0 * u * t, 6.0 * u * t - 3.0 * t * t, 3.0 * t * t);
}

[domain("quad")]
DsOutput main(PatchConstants constants, float2 uv : SV_DomainLocation,
        const OutputPatch<HsPoint, 16> patch) {
    const float4 bu = bernstein(uv.x);
    const float4 bv = bernstein(uv.y);
    const float4 dbu = bernsteinDerivative(uv.x);
    const float4 dbv = bernsteinDerivative(uv.y);
    float3 world = float3(0.0, 0.0, 0.0);
    float3 du = float3(0.0, 0.0, 0.0);
    float3 dv = float3(0.0, 0.0, 0.0);
    for (uint row = 0u; row < 4u; ++row) {
        for (uint column = 0u; column < 4u; ++column) {
            const float3 cp = patch[row * 4u + column].position;
            world += cp * (bu[column] * bv[row]);
            du += cp * (dbu[column] * bv[row]);
            dv += cp * (bu[column] * dbv[row]);
        }
    }
    const float3 crossValue = cross(du, dv);
    const float lengthSquared = dot(crossValue, crossValue);
    DsOutput output;
    output.world = world;
    output.position = mul(viewProjection, float4(world, 1.0));
    output.normal = lengthSquared > 1e-12 ? crossValue * rsqrt(lengthSquared) : float3(0.0, 1.0, 0.0);
    output.uv = uv;
    return output;
}
