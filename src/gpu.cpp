#include "gpu.h"

static std::pair<const void*, size_t> Resource(const string& name) {
    HRSRC r = FindResourceW(nullptr, Widen(name).c_str(), RT_RCDATA);
    if (!r) { Log("missing shader %s", name.c_str()); return {nullptr, 0}; }
    return {LockResource(LoadResource(nullptr, r)), SizeofResource(nullptr, r)};
}

bool Gpu::Init() {
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT;
    D3D_FEATURE_LEVEL want[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, want, 2, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
    if (FAILED(hr)) { Log("no DirectX 11 GPU with video support: %08x", hr); return false; }
    ComPtr<ID3D11Multithread> mt;
    if (SUCCEEDED(ctx.As(&mt))) mt->SetMultithreadProtected(TRUE);      // the decoder works on its own threads
    ComPtr<IDXGIDevice1> dxgi;
    ComPtr<IDXGIAdapter> ad;
    DXGI_ADAPTER_DESC d{};
    dev.As(&dxgi);
    dxgi->SetMaximumFrameLatency(1);
    if (SUCCEEDED(dxgi->GetAdapter(&ad))) ad->GetDesc(&d);
    name = Narrow(d.Description);
    Log("GPU: %s", name.c_str());

    D3D11_BUFFER_DESC b{1024, D3D11_USAGE_DYNAMIC, D3D11_BIND_CONSTANT_BUFFER, D3D11_CPU_ACCESS_WRITE, 0, 0};
    dev->CreateBuffer(&b, nullptr, &cbuf);
    D3D11_SAMPLER_DESC s{};
    s.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
    s.AddressU = s.AddressV = s.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    s.MaxLOD = D3D11_FLOAT32_MAX;
    dev->CreateSamplerState(&s, &linear);
    ctx->CSSetSamplers(0, 1, linear.GetAddressOf());
    ctx->PSSetSamplers(0, 1, linear.GetAddressOf());
    for (auto& x : q) {
        D3D11_QUERY_DESC t{D3D11_QUERY_TIMESTAMP, 0}, j{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
        dev->CreateQuery(&j, &x.disjoint);
        dev->CreateQuery(&t, &x.a);
        dev->CreateQuery(&t, &x.b);
    }
    return true;
}

bool Gpu::Ensure(Tex& t, int w, int h, DXGI_FORMAT f, bool writable) {
    w = std::max(w, 1);
    h = std::max(h, 1);
    if (t.t && t.w == w && t.h == h && t.format == f) return false;
    t = {};
    D3D11_TEXTURE2D_DESC d{};
    d.Width = w;
    d.Height = h;
    d.MipLevels = d.ArraySize = 1;
    d.Format = f;
    d.SampleDesc.Count = 1;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE | (writable ? D3D11_BIND_UNORDERED_ACCESS : 0);
    HRESULT hr = dev->CreateTexture2D(&d, nullptr, &t.t);
    if (FAILED(hr)) { Log("texture %dx%d format %d failed: %08x", w, h, f, hr); return false; }
    dev->CreateShaderResourceView(t.t.Get(), nullptr, &t.srv);
    if (writable) dev->CreateUnorderedAccessView(t.t.Get(), nullptr, &t.uav);
    t.w = w;
    t.h = h;
    t.format = f;
    return true;
}

ID3D11ComputeShader* Gpu::Cs(const string& n) {
    auto& s = shaders[n];
    if (!s) {
        auto [p, size] = Resource(n);
        if (p) dev->CreateComputeShader(p, size, nullptr, &s);
    }
    return s.Get();
}
ComPtr<ID3D11VertexShader> Gpu::Vs(const string& n) {
    ComPtr<ID3D11VertexShader> s;
    auto [p, size] = Resource(n);
    if (p) dev->CreateVertexShader(p, size, nullptr, &s);
    return s;
}
ComPtr<ID3D11PixelShader> Gpu::Ps(const string& n) {
    ComPtr<ID3D11PixelShader> s;
    auto [p, size] = Resource(n);
    if (p) dev->CreatePixelShader(p, size, nullptr, &s);
    return s;
}

ID3D11Buffer* Gpu::Constants(const void* data, size_t size) {
    D3D11_MAPPED_SUBRESOURCE m;
    if (SUCCEEDED(ctx->Map(cbuf.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
        memcpy(m.pData, data, size);
        ctx->Unmap(cbuf.Get(), 0);
    }
    return cbuf.Get();
}

void Gpu::Run(const string& cs, const void* cb, size_t cbSize, std::initializer_list<ID3D11ShaderResourceView*> in,
              std::initializer_list<ID3D11UnorderedAccessView*> out, int w, int h, int group) {
    ID3D11Buffer* b = Constants(cb, cbSize);
    ctx->CSSetShader(Cs(cs), nullptr, 0);
    ctx->CSSetConstantBuffers(0, 1, &b);
    ctx->CSSetUnorderedAccessViews(0, (UINT)out.size(), out.begin(), nullptr);
    ctx->CSSetShaderResources(0, (UINT)in.size(), in.begin());
    ctx->Dispatch((w + group - 1) / group, (h + group - 1) / group, 1);
    static ID3D11ShaderResourceView* noIn[16]{};
    static ID3D11UnorderedAccessView* noOut[4]{};
    ctx->CSSetShaderResources(0, (UINT)in.size(), noIn);
    ctx->CSSetUnorderedAccessViews(0, (UINT)out.size(), noOut, nullptr);
}

bool Gpu::Read(ID3D11Texture2D* t, std::vector<uint8_t>& px, int& w, int& h) {
    D3D11_TEXTURE2D_DESC d;
    t->GetDesc(&d);
    d.Usage = D3D11_USAGE_STAGING;
    d.BindFlags = 0;
    d.MiscFlags = 0;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> s;
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(dev->CreateTexture2D(&d, nullptr, &s))) return false;
    ctx->CopyResource(s.Get(), t);
    if (FAILED(ctx->Map(s.Get(), 0, D3D11_MAP_READ, 0, &m))) return false;
    w = d.Width;
    h = d.Height;
    px.resize(size_t(w) * h * 4);
    for (int y = 0; y < h; y++) memcpy(&px[size_t(y) * w * 4], (char*)m.pData + size_t(y) * m.RowPitch, size_t(w) * 4);
    ctx->Unmap(s.Get(), 0);
    return true;
}

void Gpu::TimerBegin() {
    Query& x = q[qi];
    if (x.pending) {
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT j;
        UINT64 a, b;
        if (ctx->GetData(x.disjoint.Get(), &j, sizeof j, D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK && ctx->GetData(x.a.Get(), &a, 8, D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK &&
            ctx->GetData(x.b.Get(), &b, 8, D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK && !j.Disjoint && j.Frequency)
            gpuMs += (float((b - a) * 1000.0 / j.Frequency) - gpuMs) * 0.1f;
    }
    ctx->Begin(x.disjoint.Get());
    ctx->End(x.a.Get());
}
void Gpu::TimerEnd() {
    Query& x = q[qi];
    ctx->End(x.b.Get());
    ctx->End(x.disjoint.Get());
    x.pending = true;
    qi = (qi + 1) % ARRAYSIZE(q);
}
