// Sandbox offline-shader smoke: `Sandbox.pro` compiles this file to SPIR-V with
// `naga-cli` during the build, and `main.cpp` reads the blob back at startup.
// It is the build-time half of the Naga experiment (the runtime half is Lotte's
// GUI/text pipelines, which go through `libnaga_bridge`), and it deliberately
// repeats a shape the engine also compiles at run time so the two paths can be
// compared byte for byte.
//
// Nothing here is a shipped asset: it is a smoke test in the one module whose
// README says hardcoded, work-in-progress code is allowed.
@vertex
fn main(@location(0) position: vec2<f32>) -> @builtin(position) vec4<f32> {
    return vec4<f32>(position, 0.0, 1.0);
}
