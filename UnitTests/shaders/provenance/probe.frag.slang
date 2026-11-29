// The fragment probe in Slang: a constant colour, no descriptors.
struct FsOut { float4 colour : SV_Target0; };
[shader("fragment")]
FsOut main() { FsOut o; o.colour = float4(1.0, 0.5, 0.25, 1.0); return o; }
