// Generated from Anime4K_Upscale_CNN_x2_S.glsl, pass 5. MIT licence, see third_party/anime4k.
Texture2D<float4> T_MAIN : register(t0);
Texture2D<float4> T_conv2d_last_tf : register(t1);
RWTexture2D<unorm float4> Out : register(u0);
SamplerState Lin : register(s0);
cbuffer C : register(b0) { int2 InSize, Pad; }
static int2 P;
#define MAIN_texOff(v) T_MAIN[clamp(P + (int2)(v), 0, InSize - 1)]
#define conv2d_last_tf_texOff(v) T_conv2d_last_tf[clamp(P + (int2)(v), 0, InSize - 1)]
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (any((int2)id.xy >= InSize * 2)) return;
    int2 q = id.xy / 2;
    int k = (id.y & 1) * 2 + (id.x & 1);
    float3 c = T_conv2d_last_tf[q][k].xxx + T_MAIN.SampleLevel(Lin, (id.xy + 0.5) / (InSize * 2), 0).rgb;
    Out[id.xy] = float4(saturate(c), 1);
}
