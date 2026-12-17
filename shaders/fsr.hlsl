// AMD FidelityFX Super Resolution 1 (MIT licence, see third_party/fsr1).
// EASU scales up along edges, RCAS sharpens.
#define A_GPU 1
#define A_HLSL 1
#include "../third_party/fsr1/ffx_a.h"
Texture2D<float4> In : register(t0);
RWTexture2D<unorm float4> Out : register(u0);
SamplerState Lin : register(s0);
cbuffer C : register(b0) { uint4 Con0, Con1, Con2, Con3; uint2 OutSize, Pad; }
#ifdef EASU
#define FSR_EASU_F 1
AF4 FsrEasuRF(AF2 p) { return In.GatherRed(Lin, p); }
AF4 FsrEasuGF(AF2 p) { return In.GatherGreen(Lin, p); }
AF4 FsrEasuBF(AF2 p) { return In.GatherBlue(Lin, p); }
#else
#define FSR_RCAS_F 1
AF4 FsrRcasLoadF(ASU2 p) { return In.Load(int3(clamp(p, 0, (int2)OutSize - 1), 0)); }
void FsrRcasInputF(inout AF1 r, inout AF1 g, inout AF1 b) {}
#endif
#include "../third_party/fsr1/ffx_fsr1.h"
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= OutSize)) return;
    AF3 c;
#ifdef EASU
    FsrEasuF(c, id.xy, Con0, Con1, Con2, Con3);
#else
    FsrRcasF(c.r, c.g, c.b, id.xy, Con0);
#endif
    Out[id.xy] = float4(c, 1);
}
