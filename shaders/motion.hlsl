// Symmetric block matching, seen from the moment halfway between both frames:
// for every 8x8 block find v so that Prev(x - v/2) looks like Cur(x + v/2).
Texture2D<float> Prev : register(t0);
Texture2D<float> Cur : register(t1);
Texture2D<float4> Parent : register(t2);
RWTexture2D<float4> Out : register(u0);      // xy = motion in pixels of this level, z = mismatch, w = mismatch without motion
SamplerState Lin : register(s0);
cbuffer C : register(b0) { int2 Size, ParentGrid; int Radius, Refine; float Lambda, ZeroBonus; }

float Sad(int2 base, int2 v) {
    int2 a = v >> 1, b = v - a;
    float2 inv = 1.0 / Size;
    float s = 0;
    // a 12x12 window around the 8x8 block keeps neighbouring blocks consistent
    [unroll] for (int y = 0; y < 6; y++)
        [unroll] for (int x = 0; x < 6; x++) {
            int2 o = base + int2(x, y) * 2 - 1;
            s += dot(abs(Prev.GatherRed(Lin, (o - a) * inv) - Cur.GatherRed(Lin, (o + b) * inv)), 1);
        }
    return s / 144;
}

[numthreads(4, 4, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    int2 grid = (Size + 7) / 8;
    if (any((int2)id.xy >= grid)) return;
    int2 base = id.xy * 8;
    float zero = Sad(base, 0), best = zero - ZeroBonus;
    int2 bv = 0;
    float2 ref = 0;
    if (Radius > 0) {
        for (int y = -Radius; y <= Radius; y++)
            for (int x = -Radius; x <= Radius; x++) {
                float c = Sad(base, int2(x, y)) + Lambda * length(float2(x, y));
                if (c < best) { best = c; bv = int2(x, y); }
            }
    } else {
        int2 p = id.xy / 2, side = (id.xy & 1) * 2 - 1;
        ref = 2 * Parent[min(p, ParentGrid - 1)].xy;
        const int2 around[7] = {int2(0, 0), int2(side.x, 0), int2(0, side.y), side, int2(-side.x, 0), int2(0, -side.y), side * 2};
        [loop] for (int i = 0; i < 7; i++) {
            int2 v = round(2 * Parent[clamp(p + around[i], 0, ParentGrid - 1)].xy);
            float c = Sad(base, v) + Lambda * length(v - ref);
            if (c < best) { best = c; bv = v; }
        }
    }
    [loop] for (int r = 0; r < Refine; r++) {
        int2 from = bv;
        [loop] for (int i = 0; i < 9; i++) {
            if (i == 4) continue;
            int2 v = from + int2(i % 3, i / 3) - 1;
            float c = Sad(base, v) + Lambda * length(v - ref);
            if (c < best) { best = c; bv = v; }
        }
        if (all(from == bv)) break;
    }
    Out[id.xy] = float4(bv, Sad(base, bv), zero);
}
