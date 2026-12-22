// Shared depth-reprojection helpers for the screen-space passes. The temporal-AA resolve and
// the motion-blur velocity producer unproject depth through the same canonical
// inverse view-projection, so the maths lives here once (roadmap §10, row "HDR, tonemap, bloom,
// AA"). The CPU twins are `Lotte::Gfx::velocityOf` and `Lotte::Gfx::screenVelocity`
// (`GFX/LteScreenSpace.hpp`).

// Top-left-origin uv -> the uv a texture is sampled with on this backend. `yUp` is the pass's
// y-up flag (1 on an OpenGL-style y-up target, 0 on a y-down one).
float2 reprojectionSampleUv(float2 topLeftUv, float yUp) {
    return yUp > 0.5 ? float2(topLeftUv.x, 1.0 - topLeftUv.y) : topLeftUv;
}

// Unprojects a top-left-origin uv + depth into world space. `inverseViewProjection` is the
// (un-mirrored) canonical view-projection (`Gfx::Camera::canonicalViewProjection`): a
// backend-mirrored matrix would flip the reconstruction on a y-down backend.
float3 reprojectionWorldAt(float2 topLeftUv, float depth, float4x4 inverseViewProjection) {
    const float2 ndc = float2(topLeftUv.x * 2.0 - 1.0, 1.0 - topLeftUv.y * 2.0);
    const float4 clip = float4(ndc, depth, 1.0);
    const float4 world = mul(inverseViewProjection, clip);
    return world.xyz / max(world.w, 1e-6);
}
