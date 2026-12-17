// Tiny, very soft copy of the picture: backdrop, glow colours and the privacy shield use it.
Texture2D<float4> In : register(t0);
Texture2D<float4> Old : register(t1);
RWTexture2D<unorm float4> Out : register(u0);
SamplerState Lin : register(s0);
cbuffer C : register(b0) { int Mode, N; float Keep, Pad; }
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (any((int2)id.xy >= N)) return;
    float4 s = 0;
    float total = 0;
    int i;
    if (Mode == 0) {
        for (i = 0; i < 36; i++) s += In.SampleLevel(Lin, (id.xy + (float2(i % 6, i / 6) + 0.5) / 6) / N, 0);
        Out[id.xy] = s / 36;
        return;
    }
    for (i = -14; i <= 14; i++) {
        float w = exp(-i * i / 70.0);
        s += w * In.SampleLevel(Lin, (id.xy + 0.5 + (Mode == 1 ? float2(i, 0) : float2(0, i))) / N, 0);
        total += w;
    }
    s /= total;
    Out[id.xy] = Mode == 2 ? lerp(s, Old[id.xy], Keep) : s;
}
