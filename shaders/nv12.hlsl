// Decoded video (NV12) to RGB plus a separate brightness image for motion search.
Texture2D<float> Y : register(t0);
Texture2D<float2> UV : register(t1);
RWTexture2D<unorm float4> Rgb : register(u0);
RWTexture2D<unorm float> Luma : register(u1);
SamplerState Lin : register(s0);
cbuffer C : register(b0) { float2 Size, TexSize; int Bt709, FullRange; float2 Pad; }
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID) {
    if (any(id.xy >= (uint2)Size)) return;
    float y = Y[id.xy];
    // chroma samples sit on the left edge of each pixel pair
    float2 c = UV.SampleLevel(Lin, (id.xy + float2(1.0, 0.5)) / TexSize, 0) - 128.0 / 255.0;
    float l = y;
    if (!FullRange) { y = (y - 16.0 / 255.0) * (255.0 / 219.0); c *= 255.0 / 224.0; }
    float3 rgb = Bt709 ? float3(y + 1.5748 * c.y, y - 0.1873 * c.x - 0.4681 * c.y, y + 1.8556 * c.x)
                       : float3(y + 1.402 * c.y, y - 0.3441 * c.x - 0.7141 * c.y, y + 1.772 * c.x);
    Rgb[id.xy] = float4(saturate(rgb), 1);
    Luma[id.xy] = l;
}
