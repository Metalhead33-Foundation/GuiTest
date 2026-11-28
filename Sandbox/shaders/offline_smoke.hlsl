// Sandbox offline-shader smoke: `Sandbox.pro` compiles this file to SPIR-V with
// `dxc` during the build, and `main.cpp` reads the blob back at startup. It is the
// smallest possible proof that the offline pipeline (external `dxc`, no vendored
// compiler) really ran, which a README claim is not.
//
// HLSL is the tree's primary authoring language; Lotte's own modules come from the
// same compiler through the `ShaderGen` subproject. Nothing here is a shipped asset:
// it is a smoke test in the one module whose README says hardcoded, work-in-progress
// code is allowed.
struct VsOutput {
    float4 position : SV_Position;
};

VsOutput main(float2 position : POSITION) {
    VsOutput output;
    output.position = float4(position, 0.0, 1.0);
    return output;
}
