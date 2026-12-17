// Touch effects: one glowing quad per particle.
struct Particle { float2 pos; float size, kind; float4 color; float2 dir; float2 pad; };
StructuredBuffer<Particle> Items : register(t0);
cbuffer C : register(b0) { float2 Canvas, Pad; }
struct V { float4 pos : SV_Position; float2 q : Q; nointerpolation float kind : K; nointerpolation float4 color : COLOR; };
#ifdef VERTEX
V main(uint v : SV_VertexID, uint i : SV_InstanceID) {
    Particle a = Items[i];
    float2 q = float2(v & 1, v >> 1) * 2 - 1, o = q * a.size;
    if (a.kind == 2) o = a.dir * q.x * a.size + float2(-a.dir.y, a.dir.x) * q.y * a.size * 0.22;
    V r;
    float2 p = (a.pos + o) / Canvas;
    r.pos = float4(p.x * 2 - 1, 1 - p.y * 2, 0, 1);
    r.q = q;
    r.kind = a.kind;
    r.color = a.color;
    return r;
}
#else
float4 main(V i) : SV_Target {
    float r = length(i.q), a;
    if (i.kind == 1) a = smoothstep(0.16, 0, abs(r - 0.82)) + 0.12 * smoothstep(0.9, 0.2, r);   // ring
    else if (i.kind == 2) a = saturate(1 - abs(i.q.x)) * saturate(1 - abs(i.q.y)) * 1.6;         // streak
    else a = exp(-r * r * 5) * saturate((1 - r) * 4) + 0.9 * smoothstep(0.30, 0.18, r);          // soft dot
    a *= i.color.a;
    return float4(i.color.rgb * a, saturate(a * 0.8));
}
#endif
