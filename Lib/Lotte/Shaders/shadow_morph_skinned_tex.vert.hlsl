// Morphing, hard-skinned directional shadow caster: matrix palette in the RGBA32F texture (the no-SSBO fallback).
//
// The palette permutations are the two switches `skin_common.hlsl` reads: payload
// form (matrix / dual quaternion) and device binding (storage buffer / RGBA32F
// texture). The stage itself lives in `shadow_morph_skinned_body.hlsl`, shared by all four wrappers; the
// other three are the sibling `shadow_morph_skinned_*.vert` modules.
#define LOTTE_SKIN_MATRIX
#define LOTTE_SKIN_TEXTURE
#include "shadow_morph_skinned_body.hlsl"
