// The compute probe: one SSBO at set 0, binding 0, incremented in place.
// Identical program to `probe.comp.hlsl`, in the language glslang compiles
// natively. `glslang -V --target-env vulkan1.0 -S comp` is the measured command.
#version 450
layout(local_size_x = 64) in;
layout(set = 0, binding = 0) buffer Data { float values[]; };
void main() { values[gl_GlobalInvocationID.x] += 1.0; }
