// The fragment probe: a constant colour, no descriptors at all.
// `float4` rather than `vec4` is deliberate: the first version of this probe in
// `SHADER_PROVENANCE.md` §8 used the GLSL spelling, and `dxc` rejects it with
// "use of undeclared identifier 'vec4'". Turning the study into tests found that.
struct FsOut { float4 colour : SV_Target0; };
FsOut main() { FsOut o; o.colour = float4(1.0, 0.5, 0.25, 1.0); return o; }
