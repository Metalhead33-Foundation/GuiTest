// Early-Z opaque variant of lambert.frag: no SV_Depth write and no discard, enabling
// hardware EarlyFragmentTests against the depth prepass for solid non-parallax opaques.
#define LOTTE_LAMBERT_OPAQUE_EARLYZ 1
#include "lambert.frag.hlsl"
