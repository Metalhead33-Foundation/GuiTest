// Immediate 3D debug-draw line fragment stage (`Gfx::DebugDrawPass`).
//
// Outputs the interpolated vertex colour directly; debug lines are unlit overlays.
struct FsInput {
    [[vk::location(0)]] float4 colour : COLOR0;
};

float4 main(FsInput input) : SV_Target {
    return input.colour;
}
