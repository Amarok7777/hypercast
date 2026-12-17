// Half-size brightness image.
Texture2D<float> In : register(t0);
RWTexture2D<unorm float> Out : register(u0);
SamplerState Lin : register(s0);
cbuffer C : register(b0) { float2 OutSize, Pad; }
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= (uint2)OutSize)) return;
    Out[id.xy] = In.SampleLevel(Lin, (id.xy + 0.5) / OutSize, 0);
}
