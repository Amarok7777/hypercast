// Builds a frame between (or, in instant mode, shortly after) two real frames.
Texture2D<float4> PrevC : register(t0);
Texture2D<float4> CurC : register(t1);
Texture2D<float> PrevL : register(t2);
Texture2D<float> CurL : register(t3);
Texture2D<float4> Field : register(t4);
Texture2D<float2> Stat : register(t5);
RWTexture2D<unorm float4> Out : register(u0);
SamplerState Lin : register(s0);
cbuffer C : register(b0) { float2 Size; float T; int Ahead; int2 Grid; float CutAt, K, Damp, Still; float2 Pad; }

static const float2 Tap[5] = {float2(0, 0), float2(-1.5, -0.5), float2(0.5, -1.5), float2(1.5, 0.5), float2(-0.5, 1.5)};

float4 Vec(int2 g) { return Field[clamp(g, 0, Grid - 1)]; }
float2 VecSmooth(float2 p) {
    float2 g = p / 8 - 0.5, f = frac(g);
    int2 b = floor(g);
    return lerp(lerp(Vec(b).xy, Vec(b + int2(1, 0)).xy, f.x), lerp(Vec(b + int2(0, 1)).xy, Vec(b + 1).xy, f.x), f.y);
}
float Mismatch(float2 p, float2 v) {
    float2 a = (p - T * v) / Size, b = (p + (1 - T) * v) / Size;
    float s = 0;
    [unroll] for (int i = 0; i < 5; i++) s += abs(PrevL.SampleLevel(Lin, a + Tap[i] / Size, 0) - CurL.SampleLevel(Lin, b + Tap[i] / Size, 0));
    // looking outside the picture proves nothing
    float2 o = max(max(-a, a - 1), max(-b, b - 1));
    return s / 5 + 0.15 * step(0, max(o.x, o.y));
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= (uint2)Size)) return;
    float2 p = id.xy + 0.5, uv = p / Size;
    float4 prev = PrevC[id.xy], cur = CurC[id.xy];
    if (Stat[int2(0, 0)].x > CutAt) { Out[id.xy] = !Ahead && T < 0.5 ? prev : cur; return; }

    if (Ahead) {
        // Follow the motion onward. The field describes the middle of the pair, so look back for it.
        float still = abs(PrevL[id.xy] - CurL[id.xy]);
        float2 v = VecSmooth(p);
        [unroll] for (int i = 0; i < 3; i++) v = VecSmooth(p - (T + 0.5) * v);
        float2 m = p - (T + 0.5) * v;
        float trust = saturate(1.4 - Vec(m / 8).z * 14);
        float2 at = p - T * Damp * v * trust;
        // keep fixed overlays such as scores and buttons where they are
        if (still < 0.006 && abs(PrevL.SampleLevel(Lin, at / Size, 0) - CurL.SampleLevel(Lin, at / Size, 0)) < 0.02) at = p;
        Out[id.xy] = CurC.SampleLevel(Lin, at / Size, 0);
        return;
    }

    float m0 = Mismatch(p, 0);
    if (m0 < Still) { Out[id.xy] = lerp(prev, cur, T); return; }
    float2 g = p / 8 - 0.5, f = frac(g);
    int2 b = floor(g);
    float4 sum = 0;
    float total = 1e-6, sure = 0;
    [loop] for (int i = 0; i < 6; i++) {
        float2 v = 0;
        float w = 0.10, m = m0;
        if (i < 4) {
            int2 o = int2(i & 1, i >> 1);
            v = Vec(b + o).xy;
            w = (o.x ? f.x : 1 - f.x) * (o.y ? f.y : 1 - f.y) + 0.08;
            m = Mismatch(p, v);
        } else if (i == 4) {
            v = VecSmooth(p);
            w = 0.35;
            m = Mismatch(p, v);
        }
        float fit = exp(-m * K);
        w *= fit;
        sure = max(sure, fit);
        float4 a = PrevC.SampleLevel(Lin, (p - T * v) / Size, 0), c = CurC.SampleLevel(Lin, (p + (1 - T) * v) / Size, 0);
        sum += w * lerp(a, c, T);
        total += w;
    }
    Out[id.xy] = sum / total;
}
