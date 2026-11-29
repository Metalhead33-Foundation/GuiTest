// The vertex probe: positions read from an SSBO at set 0, binding 0.
@group(0) @binding(0) var<storage, read> positions: array<vec2<f32>>;

@vertex
fn main(@builtin(vertex_index) index: u32) -> @builtin(position) vec4<f32> {
    let position = positions[index];
    return vec4<f32>(position, 0.0, 1.0);
}
