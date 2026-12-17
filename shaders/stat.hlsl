// One number per frame pair: how badly the motion search explains the new frame. Detects scene cuts.
Texture2D<float4> Field : register(t0);
RWTexture2D<float2> Out : register(u0);
cbuffer C : register(b0) { int2 Grid, Pad; }
[numthreads(1, 1, 1)]
void main() {
    float2 s = 0;
    [loop] for (int i = 0; i < 1024; i++) s += Field[(int2(i % 32, i / 32) * 2 + 1) * Grid / 64].zw;
    Out[int2(0, 0)] = s / 1024;
}
