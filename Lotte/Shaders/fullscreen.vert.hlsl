// Fullscreen triangle: one oversized triangle covering the clip-space square, generated from
// SV_VertexID so a post-processing pass needs no vertex buffer and no uniform block.
//
// Positions are written in Lotte's canonical clip space (`+y` up) and are never rewritten for the
// backend - the triangle is symmetric, so only the *sampling* needs the correction. The attribute
// uv therefore counts up from the bottom on a y-down backend and from the top on a y-up one.
//
// Each fullscreen pass compensates on the sampled v, and the flag that selects it is the pass's
// own: the image-space resolves (`fxaa`, `smaa`, `blur`, `wboit`, `dof`, `motion_blur`) and the
// three `bloom` passes always flip; the composite reads `flipV` and flips on a y-up backend
// (`LteColorGrading`); the passes that reconstruct world positions (`ssao`, `fog`,
// `transmission`, `taa`, `ssr`) first flip the attribute into a *top-left* uv when
// `texelSize.z` says the backend is y-down, and the skybox does the same through
// `skyParameters.y`. See `docs/graphics/SHADERS.md`.

struct VsOutput {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

VsOutput main(uint vertexId : SV_VertexID) {
    // (0,0) (2,0) (0,2): the triangle that clips to the full square.
    float2 uv = float2((vertexId << 1) & 2, vertexId & 2);
    VsOutput output;
    output.uv = uv;
    output.position = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 0.0, 1.0);
    return output;
}
