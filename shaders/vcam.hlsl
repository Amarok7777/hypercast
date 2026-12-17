// The finished stage, letterboxed into the camera size as NV12 for OBS's virtual camera (BT.709, limited range).
Texture2D<float4> Src : register(t0);
RWTexture2D<unorm float> Out : register(u0);
SamplerState Lin : register(s0);
cbuffer C : register(b0) { float2 Scale, Offset, SrcSize; int Chroma, Height, Width; float3 Pad; }

float3 At(float2 p) {
    float2 q = (p - Offset) / Scale;
    if (any(q < 0) || any(q > SrcSize)) return 0;
    return Src.SampleLevel(Lin, q / SrcSize, 0).rgb;
}

[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (!Chroma) {
        if (id.x >= (uint)Width || id.y >= (uint)Height) return;
        Out[id.xy] = 16.0 / 255 + dot(At(id.xy + 0.5), float3(0.1826, 0.6142, 0.0620));
        return;
    }
    if (id.x >= (uint)Width / 2 || id.y >= (uint)Height / 2) return;
    float2 p = id.xy * 2;
    float3 c = (At(p + float2(0.5, 0.5)) + At(p + float2(1.5, 0.5)) + At(p + float2(0.5, 1.5)) + At(p + 1.5)) / 4;
    Out[uint2(id.x * 2, Height + id.y)] = 128.0 / 255 + dot(c, float3(-0.1006, -0.3386, 0.4392));
    Out[uint2(id.x * 2 + 1, Height + id.y)] = 128.0 / 255 + dot(c, float3(0.4392, -0.3989, -0.0403));
}
