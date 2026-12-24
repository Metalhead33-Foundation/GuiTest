// Morphing, hard-skinned forward vertex stage: dual-quaternion palette in the RGBA32F texture.
//
// The palette permutations are the two switches `skin_common.hlsl` reads: payload
// form (matrix / dual quaternion) and device binding (storage buffer / RGBA32F
// texture). The stage itself lives in `lambert_morph_skinned_body.hlsl`, shared by all four wrappers; the
// other three are the sibling `lambert_morph_skinned_*.vert` modules.
#define LOTTE_SKIN_DUAL_QUATERNION
#define LOTTE_SKIN_TEXTURE
#include "lambert_morph_skinned_body.hlsl"
