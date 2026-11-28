// Triangle vertex stage: positions in clip space, colour passed to the fragment
// stage. `UnitTests.pro` compiles this file to SPIR-V with `naga-cli` at build
// time, and the same source is a legal runtime input for
// `Lotte::Gfx::compileShaderProgram()`.
//
// The attribute locations are the Kaldi vertex-descriptor indices: GL and Vulkan
// address attributes by location, so `@location(0)` is the first attribute of
// `Kld::VertexDescriptor::descriptors`.
struct VsOutput {
    @builtin(position) position: vec4<f32>,
    @location(0) colour: vec3<f32>,
};

@vertex
fn main(@location(0) position: vec3<f32>, @location(1) colour: vec3<f32>) -> VsOutput {
    var output: VsOutput;
    output.position = vec4<f32>(position, 1.0);
    output.colour = colour;
    return output;
}
