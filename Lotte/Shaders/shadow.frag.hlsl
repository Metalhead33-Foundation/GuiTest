// The shadow pass writes depth only. The colour attachment is a required Kaldi render-target
// member, so this stage writes an opaque black value rather than leaving the target undefined.
struct VsOutput {
    float4 position : SV_Position;
};

float4 main(VsOutput input) : SV_Target {
    (void)input;
    return float4(0.0, 0.0, 0.0, 1.0);
}
