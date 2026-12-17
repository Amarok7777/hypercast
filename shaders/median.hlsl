// Replaces stray motion vectors with the one that agrees best with its neighbours.
Texture2D<float4> In : register(t0);
RWTexture2D<float4> Out : register(u0);
cbuffer C : register(b0) { int2 Grid, Pad; }
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (any((int2)id.xy >= Grid)) return;
    float4 v[9];
    int i, j;
    for (i = 0; i < 9; i++) v[i] = In[clamp((int2)id.xy + int2(i % 3, i / 3) - 1, 0, Grid - 1)];
    float best = 1e9;
    int pick = 4;
    for (i = 0; i < 9; i++) {
        float d = i == 4 ? -2 : 0;
        for (j = 0; j < 9; j++) d += min(length(v[i].xy - v[j].xy), 24) / (1 + 60 * v[j].z);
        if (d < best) { best = d; pick = i; }
    }
    Out[id.xy] = float4(v[pick].xy, In[id.xy].zw);
}
