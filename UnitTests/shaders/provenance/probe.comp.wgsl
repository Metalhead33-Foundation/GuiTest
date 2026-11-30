// The compute probe: one SSBO at set 0, binding 0, incremented in place.
// Identical program to `probe.comp.hlsl`, in WGSL. Compiled by `naga` with
// `--keep-coordinate-space --spirv-version 1.0`, the same flags `ShaderGen` passes.
@group(0) @binding(0) var<storage, read_write> values: array<f32>;

@compute @workgroup_size(64)
fn main(@builtin(global_invocation_id) id: vec3<u32>) {
    values[id.x] = values[id.x] + 1.0;
}
