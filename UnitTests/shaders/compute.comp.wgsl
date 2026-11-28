// Compute stage: writes one value per invocation into a storage buffer.
//
// Group 3 is Kaldi's storage-buffer set (`BindStorageBuffer`), again with the
// portable slot number as the binding.
@group(3) @binding(0) var<storage, read_write> output: array<vec4<f32>>;

@compute @workgroup_size(64, 1, 1)
fn main(@builtin(global_invocation_id) id: vec3<u32>) {
    output[id.x] = vec4<f32>(f32(id.x), 0.0, 0.0, 1.0);
}
