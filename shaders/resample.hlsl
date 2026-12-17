// High quality scaling to any size (Lanczos, widened when shrinking).
Texture2D<float4> In : register(t0);
RWTexture2D<unorm float4> Out : register(u0);
cbuffer C : register(b0) { float2 InSize, OutSize; }
float W(float x) {
    x = abs(x);
    if (x >= 2) return 0;
    if (x < 1e-4) return 1;
    x *= 3.14159265;
    return 2 * sin(x) * sin(x / 2) / (x * x);
}
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= (uint2)OutSize)) return;
    float2 ratio = InSize / OutSize, scale = max(ratio, 1), c = (id.xy + 0.5) * ratio - 0.5;
    int2 lo = ceil(c - 2 * scale), hi = floor(c + 2 * scale);
    hi = min(hi, lo + 15);
    float4 sum = 0, mn = 1, mx = 0;
    float total = 0;
    [loop] for (int y = lo.y; y <= hi.y; y++) {
        float wy = W((y - c.y) / scale.y);
        [loop] for (int x = lo.x; x <= hi.x; x++) {
            float w = wy * W((x - c.x) / scale.x);
            float4 s = In[clamp(int2(x, y), 0, (int2)InSize - 1)];
            sum += w * s;
            total += w;
            if (all(abs(float2(x, y) - c) <= scale)) { mn = min(mn, s); mx = max(mx, s); }
        }
    }
    Out[id.xy] = clamp(sum / total, mn, mx);      // no halos
}
