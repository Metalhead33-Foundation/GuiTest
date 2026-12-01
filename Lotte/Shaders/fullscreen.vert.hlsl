// Fullscreen triangle: one oversized triangle covering the clip-space square, generated from
// SV_VertexID so a post-processing pass needs no vertex buffer and no uniform block.
//
// Positions are written in Lotte's canonical clip space (`+y` up). A y-down backend therefore
// receives the picture mirrored, and the fragment stage undoes that on the *texture coordinate*
// (`flipV`) instead of on the position - the triangle is symmetric, so only the sampling needs
// the correction.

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
