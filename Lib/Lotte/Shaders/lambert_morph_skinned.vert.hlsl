// Morphing, hard-skinned forward vertex stage: matrix palette in the storage buffer (the default form).
//
// The palette permutations are the two switches `skin_common.hlsl` reads: payload
// form (matrix / dual quaternion) and device binding (storage buffer / RGBA32F
// texture). The stage itself lives in `lambert_morph_skinned_body.hlsl`, shared by all four wrappers; the
// other three are the sibling `lambert_morph_skinned_*.vert` modules.
#define LOTTE_SKIN_MATRIX
#define LOTTE_SKIN_STORAGE
#include "lambert_morph_skinned_body.hlsl"
