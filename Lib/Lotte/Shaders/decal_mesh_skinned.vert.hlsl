// Skinned mesh-decal vertex stage: matrix palette in the storage buffer (the default form).
//
// The four modules are the two switches `skin_common.hlsl` reads: payload form (matrix / dual
// quaternion) and device binding (storage buffer / RGBA32F texture). The stage lives in
// `decal_mesh_skinned_body.hlsl`; the other three are the sibling `decal_mesh_skinned_*`
// modules. The palette is the same joint palette the forward pass uploads.
#define LOTTE_SKIN_MATRIX
#define LOTTE_SKIN_STORAGE
#include "decal_mesh_skinned_body.hlsl"
