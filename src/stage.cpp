// Engine, part 2: everything the viewers see around and on top of the phone picture.
#include "engine.h"
#include <random>
#include <wincodec.h>

static float Rand(float a, float b) {
    static std::mt19937 r{std::random_device{}()};
    return std::uniform_real_distribution<float>(a, b)(r);
}

void Engine::InitStage() {
    fullVs = gpu.Vs("full_vs");
    stagePs = gpu.Ps("stage_ps");
    touchVs = gpu.Vs("touch_vs");
    touchPs = gpu.Ps("touch_ps");
    D3D11_BLEND_DESC b{};
    // Touch effects lie over the picture (premultiplied), instead of brightening it: on a white app an added light would not show.
    b.RenderTarget[0] = {TRUE, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, D3D11_COLOR_WRITE_ENABLE_ALL};
    gpu.dev->CreateBlendState(&b, &addBlend);
    D3D11_RASTERIZER_DESC r{D3D11_FILL_SOLID, D3D11_CULL_NONE};
    gpu.dev->CreateRasterizerState(&r, &noCull);
    D3D11_BUFFER_DESC pb{sizeof(Particle) * MAX_PARTICLES, D3D11_USAGE_DYNAMIC, D3D11_BIND_SHADER_RESOURCE, D3D11_CPU_ACCESS_WRITE, D3D11_RESOURCE_MISC_BUFFER_STRUCTURED, sizeof(Particle)};
    gpu.dev->CreateBuffer(&pb, nullptr, &particleBuf);
    gpu.dev->CreateShaderResourceView(particleBuf.Get(), nullptr, &particleSrv);

    ComPtr<ID2D1Factory1> f;
    ComPtr<ID2D1Device> d;
    ComPtr<IDXGIDevice> dx;
    D2D1CreateFactory(D2D1_FACTORY_TYPE_MULTI_THREADED, f.GetAddressOf());
    gpu.dev.As(&dx);
    if (f && SUCCEEDED(f->CreateDevice(dx.Get(), &d))) d->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &d2d);
    DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown**)dwrite.GetAddressOf());
}

void Engine::UpdateSoft(Frame& f) {
    bool fresh = false;
    for (auto& s : soft) fresh |= gpu.Ensure(s, SOFT, SOFT, DXGI_FORMAT_R8G8B8A8_UNORM);
    struct { int mode, n; float keep, pad; } c{0, SOFT, 0, 0};
    gpu.Run("blur", &c, sizeof c, {f.rgb.srv.Get()}, {soft[0].uav.Get()}, SOFT, SOFT);
    c.mode = 1;
    gpu.Run("blur", &c, sizeof c, {soft[0].srv.Get()}, {soft[1].uav.Get()}, SOFT, SOFT);
    gpu.ctx->CopyResource(soft[0].t.Get(), soft[2].t.Get());      // the last result, to fade colours gently
    c.mode = 2;
    c.keep = fresh || hide > 0 ? 0.f : 0.8f;
    gpu.Run("blur", &c, sizeof c, {soft[1].srv.Get(), soft[0].srv.Get()}, {soft[2].uav.Get()}, SOFT, SOFT);
}

// --- geometry ------------------------------------------------------------------------------
void Engine::Layout() {
    Frame& f = frames[cur];
    View v;
    v.videoW = f.rgb.w;
    v.videoH = f.rgb.h;
    const int sizes[6][2] = {{0, 0}, {2560, 1440}, {1920, 1080}, {3840, 2160}, {1080, 1920}, {1440, 2560}};
    int k = std::clamp(set.canvas, 0, 5), cw = sizes[k][0], ch = sizes[k][1];
    float aspect = v.videoW ? float(v.videoW) / v.videoH : 0.45f;
    if (!k) {                                                      // the canvas takes the phone's shape
        int longSide = std::max(std::max(v.videoW, v.videoH), 2560);
        cw = (aspect > 1 ? longSide : (int)std::lround(longSide * aspect)) & ~1;
        ch = (aspect > 1 ? (int)std::lround(longSide / aspect) : longSide) & ~1;
    }
    float fill = (set.frame == 0 ? 1.f : set.frame == 3 ? 0.80f : 0.90f) * std::clamp(set.zoom, 0.3f, 2.f);
    float ph = std::min(ch * fill, cw * fill / aspect), pw = ph * aspect;
    v.canvasW = (float)cw;
    v.canvasH = (float)ch;
    // whole pixels, so that nothing gets resampled a second time
    v.phoneW = std::max(16.f, std::round(pw / 2) * 2);
    v.phoneH = std::max(16.f, std::round(ph / 2) * 2);
    if (!k && set.frame == 0 && set.zoom == 1) { v.phoneW = (float)cw; v.phoneH = (float)ch; }
    v.cx = std::round(cw / 2.f);
    v.cy = std::round(ch / 2.f);
    if (set.align == 1 || set.align == 2) {
        // Top or bottom: as close to the edge as the frame and its shadow allow. A phone larger than
        // the canvas shows its top or bottom part.
        float body = set.frame >= 2 ? std::round(std::min(v.phoneW, v.phoneH) * 0.028f) : 0;
        float room = set.frame == 0 ? 0 : body + ch * (set.frame == 3 ? 0.05f : 0.025f);
        float spare = (ch - v.phoneH) / 2;
        float shift = spare >= 0 ? std::max(0.f, spare - room) : spare;
        v.cy = std::round(ch / 2.f + (set.align == 1 ? -shift : shift));
    }
    v.dist = std::max(cw, ch) * 1.5f;
    v.deep = set.frame == 3;
    if (v.deep) {
        float ca = cos(yaw), sa = sin(yaw), cb = cos(pitch), sb = sin(pitch), cc = cos(roll), sc = sin(roll);
        float m[3][3] = {{ca * cc, -ca * sc, sa},
                         {cb * sc + sb * sa * cc, cb * cc - sb * sa * sc, -sb * ca},
                         {sb * sc - cb * sa * cc, sb * cc + cb * sa * sc, cb * ca}};
        memcpy(v.rot, m, sizeof m);
    }
    std::lock_guard l(viewLock);
    view = v;
}

float Engine::ToCanvas(float u, float w, float& x, float& y) const {
    float lx = (u - 0.5f) * view.phoneW, ly = (w - 0.5f) * view.phoneH;
    float wx = view.rot[0][0] * lx + view.rot[0][1] * ly, wy = view.rot[1][0] * lx + view.rot[1][1] * ly, wz = view.rot[2][0] * lx + view.rot[2][1] * ly;
    float s = view.dist / (view.dist + wz);
    x = view.cx + wx * s;
    y = view.cy + wy * s;
    return s;
}

bool Engine::CanvasToVideo(float px, float py, int& x, int& y, int& w, int& h) {
    std::lock_guard l(viewLock);
    const View& v = view;
    float wx = px * v.canvasW - v.cx, wy = py * v.canvasH - v.cy, o[3], d[3];
    for (int i = 0; i < 3; i++) {                                  // the same ray the stage shader casts
        o[i] = -v.dist * v.rot[2][i];
        d[i] = v.rot[0][i] * wx + v.rot[1][i] * wy + v.rot[2][i] * v.dist;
    }
    float s = -o[2] / d[2], u = (o[0] + d[0] * s) / v.phoneW + 0.5f, t = (o[1] + d[1] * s) / v.phoneH + 0.5f;
    w = v.videoW;
    h = v.videoH;
    x = std::clamp(int(u * w), 0, std::max(w - 1, 0));
    y = std::clamp(int(t * h), 0, std::max(h - 1, 0));
    return w && u >= 0 && u <= 1 && t >= 0 && t <= 1;
}

bool Engine::EnsureSwapChain(int w, int h) {
    if (swap && canvasW == w && canvasH == h) return true;
    const DXGI_FORMAT rgba = DXGI_FORMAT_B8G8R8A8_UNORM;     // what video encoders take directly
    target.Reset();
    backSrv.Reset();                                   // a view on the back buffer would block resizing
    backFor = nullptr;
    gpu.ctx->OMSetRenderTargets(0, nullptr, nullptr);
    if (!swap) {
        ComPtr<IDXGIDevice> dx;
        ComPtr<IDXGIAdapter> ad;
        ComPtr<IDXGIFactory5> f;
        gpu.dev.As(&dx);
        dx->GetAdapter(&ad);
        if (FAILED(ad->GetParent(IID_PPV_ARGS(&f)))) return false;
        BOOL t = FALSE;
        f->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &t, sizeof t);
        tearing = t;
        DXGI_SWAP_CHAIN_DESC1 d{};
        d.Width = w;
        d.Height = h;
        d.Format = rgba;
        d.SampleDesc.Count = 1;
        d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT | DXGI_USAGE_SHADER_INPUT;   // the virtual camera reads it
        d.BufferCount = 2;
        d.Scaling = DXGI_SCALING_STRETCH;      // the canvas keeps its full size however small the window is; OBS records the canvas
        d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        d.Flags = tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
        HRESULT hr = f->CreateSwapChainForHwnd(gpu.dev.Get(), hwnd, &d, nullptr, nullptr, &swap);
        if (FAILED(hr)) { Log("swap chain failed: %08x", hr); return false; }
        f->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
    } else if (FAILED(swap->ResizeBuffers(2, w, h, rgba, tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0))) return false;
    ComPtr<ID3D11Texture2D> back;
    swap->GetBuffer(0, IID_PPV_ARGS(&back));
    gpu.dev->CreateRenderTargetView(back.Get(), nullptr, &target);
    canvasW = w;
    canvasH = h;
    Log("canvas %dx%d, tearing %d", w, h, tearing);
    if (onCanvasSize) onCanvasSize();
    return true;
}

// --- drawing ---------------------------------------------------------------------------------
void Engine::Render(float t, bool newPicture) {
    Frame& f = frames[cur];
    Layout();
    if (!EnsureSwapChain((int)view.canvasW, (int)view.canvasH)) return;
    auto* x = gpu.ctx.Get();
    gpu.TimerBegin();
    bool have = f.rgb.t != nullptr;
    int pw = (int)view.phoneW, ph = (int)view.phoneH;
    if (!have) {                                                   // nothing received yet: a dark screen
        const float z[4]{0.02f, 0.02f, 0.04f, 1};
        if (gpu.Ensure(scaled, pw, ph, DXGI_FORMAT_R8G8B8A8_UNORM)) x->ClearUnorderedAccessViewFloat(scaled.uav.Get(), z);
        for (auto& s : soft) if (gpu.Ensure(s, SOFT, SOFT, DXGI_FORMAT_R8G8B8A8_UNORM)) x->ClearUnorderedAccessViewFloat(s.uav.Get(), z);
    } else if (newPicture || pw != scaled.w || ph != scaled.h || set.upscaler != usedUpscaler || set.sharpness != usedSharpness) {
        Frame& before = frames[cur ^ 1];
        bool make = t != 1 && f.pyramid && before.pyramid && before.rgb.w == f.rgb.w && before.rgb.h == f.rgb.h;
        Scale(make ? Generate(before, f, t) : f.rgb.srv.Get(), f.rgb.w, f.rgb.h, pw, ph);
        UpdateSoft(f);
        usedUpscaler = set.upscaler;
        usedSharpness = set.sharpness;
        pictureNew = false;
    }
    if (set.heatmap) {
        gpu.Ensure(heatTex, HEATN, HEATN, DXGI_FORMAT_R8_UNORM, false);
        uint8_t px[HEATN * HEATN];
        for (size_t i = 0; i < std::size(px); i++) px[i] = (uint8_t)std::min(255.f, 255 * std::pow(heat[i] / heatMax, 0.6f));
        x->UpdateSubresource(heatTex.t.Get(), 0, nullptr, px, HEATN, 0);
    }
    DrawOverlay();

    struct {
        float canvas[2], phone[2], center[2], time, corner, r0[4], r1[4], r2[4], back[4];
        float vibrance, contrast, brightness, glow, bass, level, hide, heat;
        int backdrop, style, filter, overlay;
        float pip[4], bezel, beat, pad[2];
    } c{};
    float unit = std::min(view.phoneW, view.phoneH);
    c.canvas[0] = view.canvasW; c.canvas[1] = view.canvasH;
    c.phone[0] = view.phoneW; c.phone[1] = view.phoneH;
    c.center[0] = view.cx; c.center[1] = view.cy;
    c.time = float(std::fmod(NowMs() / 1000, 3600));
    c.corner = set.frame == 0 ? 0 : unit * 0.075f;
    for (int i = 0; i < 3; i++) { c.r0[i] = view.rot[0][i]; c.r1[i] = view.rot[1][i]; c.r2[i] = view.rot[2][i]; }
    c.r0[3] = view.dist;
    c.r1[3] = unit * 0.085f;
    c.r2[3] = view.deep ? 1.f : 0.f;
    for (int i = 0; i < 3; i++) c.back[i] = (set.backdropColor >> (16 - 8 * i) & 255) / 255.f;
    c.back[3] = 1;
    c.vibrance = set.vibrance; c.contrast = set.contrast; c.brightness = set.brightness; c.glow = set.glow;
    c.bass = bass; c.level = g.level; c.hide = hide; c.heat = set.heatmap ? 1.f : 0.f;
    c.backdrop = set.backdrop; c.style = set.frame; c.filter = set.filter; c.overlay = overlayOn;
    c.bezel = set.frame >= 2 ? std::round(unit * 0.028f) : 0;
    c.beat = beat;
    if (replaying && set.replayPip && live.rgb.t) {
        float a = float(live.rgb.w) / live.rgb.h, w = view.canvasW * (a > 1 ? 0.24f : 0.11f);
        c.pip[0] = view.canvasW - w - view.canvasW * 0.02f;
        c.pip[1] = view.canvasH * 0.035f;
        c.pip[2] = w;
        c.pip[3] = w / a;
    }
    ID3D11Buffer* cb = gpu.Constants(&c, sizeof c);
    D3D11_VIEWPORT vp{0, 0, view.canvasW, view.canvasH, 0, 1};
    x->OMSetRenderTargets(1, target.GetAddressOf(), nullptr);
    x->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    x->RSSetViewports(1, &vp);
    x->RSSetState(noCull.Get());
    x->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    x->VSSetShader(fullVs.Get(), nullptr, 0);
    x->PSSetShader(stagePs.Get(), nullptr, 0);
    x->PSSetConstantBuffers(0, 1, &cb);
    ID3D11ShaderResourceView* srv[5] = {scaled.srv.Get(), soft[2].srv.Get(), heatTex.srv.Get(), overlay.srv.Get(), live.rgb.srv.Get()};
    x->PSSetShaderResources(0, 5, srv);
    x->Draw(3, 0);
    if (!particles.empty() && hide <= 0) {
        D3D11_MAPPED_SUBRESOURCE m;
        UINT n = 0;
        if (SUCCEEDED(x->Map(particleBuf.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
            for (auto& p : particles) if (n < MAX_PARTICLES) ((Particle*)m.pData)[n++] = p.p;
            x->Unmap(particleBuf.Get(), 0);
        }
        float tc[4] = {view.canvasW, view.canvasH};
        cb = gpu.Constants(tc, sizeof tc);
        x->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        x->VSSetShader(touchVs.Get(), nullptr, 0);
        x->PSSetShader(touchPs.Get(), nullptr, 0);
        x->VSSetConstantBuffers(0, 1, &cb);
        x->VSSetShaderResources(0, 1, particleSrv.GetAddressOf());
        x->OMSetBlendState(addBlend.Get(), nullptr, 0xffffffff);
        x->DrawInstanced(4, n, 0, 0);
    }
    ID3D11ShaderResourceView* none[5]{};
    x->PSSetShaderResources(0, 5, none);
    gpu.TimerEnd();
    SaveShots();
    if (set.vcam) VcamFrame();
    else if (vcamMap) VcamClose();
    if (recorder.On()) {
        // A new canvas size needs a new file; the next part starts at once.
        if (recorder.Width() != canvasW || recorder.Height() != canvasH) { recordToggle = true; recorder.Stop(); }
        else { ComPtr<ID3D11Texture2D> back; swap->GetBuffer(0, IID_PPV_ARGS(&back)); recorder.Frame(gpu.ctx.Get(), back.Get()); }
    }

    HRESULT hr = swap->Present(0, tearing ? DXGI_PRESENT_ALLOW_TEARING : 0);
    if (FAILED(hr)) Log("present failed: %08x", hr);
    double now = NowMs();
    presents++;
    lastPresent = now;
    std::lock_guard l(statLock);
    stats.canvasW = (int)view.canvasW;
    stats.canvasH = (int)view.canvasH;
    if (newPicture && t == 1 && have && !replaying) {
        stats.delayMs += (float(now - f.arrived) - stats.delayMs) * 0.1f;
        double off = g.clockOffset;                     // capture on the phone to output here
        if (!std::isnan(off)) {
            float total = float(now - (f.pts / 1000.0 - off));
            if (total > 0 && total < 2000) stats.totalMs = stats.totalMs ? stats.totalMs + (total - stats.totalMs) * 0.1f : total;
        }
    }
}

void Engine::SaveShots() {
    std::vector<wstring> save;
    { std::lock_guard l(inLock); save.swap(shots); }
    for (auto& path : save) {
        ComPtr<ID3D11Texture2D> back;
        std::vector<uint8_t> px;
        int w, h;
        swap->GetBuffer(0, IID_PPV_ARGS(&back));
        if (!gpu.Read(back.Get(), px, w, h)) continue;
        std::thread([path, w, h, px = std::move(px)]() mutable {
            CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            {
                ComPtr<IWICImagingFactory> f;
                ComPtr<IWICStream> s;
                ComPtr<IWICBitmapEncoder> e;
                ComPtr<IWICBitmapFrameEncode> fr;
                WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
                if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f))) && SUCCEEDED(f->CreateStream(&s)) &&
                    SUCCEEDED(s->InitializeFromFilename(path.c_str(), GENERIC_WRITE)) && SUCCEEDED(f->CreateEncoder(GUID_ContainerFormatPng, nullptr, &e))) {
                    e->Initialize(s.Get(), WICBitmapEncoderNoCache);
                    e->CreateNewFrame(&fr, nullptr);
                    fr->Initialize(nullptr);
                    fr->SetSize(w, h);
                    fr->SetPixelFormat(&fmt);
                    fr->WritePixels(h, w * 4, (UINT)px.size(), px.data());
                    fr->Commit();
                    e->Commit();
                    Log("picture saved: %s", Narrow(path).c_str());
                }
            }
            CoUninitialize();
        }).detach();
    }
}

// --- virtual camera: OBS's camera driver reads frames from shared memory ---------------------------
// Layout as in obs-studio plugins/win-dshow/shared-memory-queue.c: a header, then three frames.
namespace {
struct QueueHeader {
    volatile uint32_t writeIdx, readIdx, state;
    uint32_t offsets[3], type, cx, cy;
    uint64_t interval;
    uint32_t reserved[8];
};
const int FRAME_HEAD = 32;
}

void Engine::VcamFrame() {
    static const int sizes[3][2] = {{1920, 1080}, {1280, 720}, {1080, 1920}};
    int k = std::clamp(set.vcamSize, 0, 2), CAM_W = sizes[k][0], CAM_H = sizes[k][1];
    if (vcamMem && (CAM_W != vcamW || CAM_H != vcamH)) VcamClose();      // a new size needs a new queue
    if (!vcamMem) {
        if (NowMs() < vcamRetry) return;
        vcamRetry = NowMs() + 2000;
        HANDLE other = OpenFileMappingW(FILE_MAP_READ, FALSE, L"OBSVirtualCamVideo");
        if (other) { CloseHandle(other); std::lock_guard l(statLock); stats.vcam = "busy"; return; }   // OBS's own camera is on
        uint32_t frame = CAM_W * CAM_H * 3 / 2, off[3], size = (sizeof(QueueHeader) + 31) & ~31u;
        for (auto& o : off) { o = size; size = (size + frame + FRAME_HEAD + 31) & ~31u; }
        vcamMap = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, size, L"OBSVirtualCamVideo");
        vcamMem = vcamMap ? (uint8_t*)MapViewOfFile(vcamMap, FILE_MAP_ALL_ACCESS, 0, 0, 0) : nullptr;
        if (!vcamMem) { VcamClose(); return; }
        QueueHeader h{};
        h.state = 1;                                         // starting
        h.cx = CAM_W;
        h.cy = CAM_H;
        h.interval = 10000000 / 60;
        memcpy(h.offsets, off, sizeof off);
        memcpy(vcamMem, &h, sizeof h);
        vcamCount = 0;
        vcamW = CAM_W;
        vcamH = CAM_H;
        for (auto& st : vcamStage) st.Reset();
        std::lock_guard l(statLock);
        stats.vcam = "on";
        Log("virtual camera on");
    }
    // The back buffer is still the drawing target; while it is, shaders would read zeros from it.
    gpu.ctx->OMSetRenderTargets(0, nullptr, nullptr);
    ComPtr<ID3D11Texture2D> back;
    swap->GetBuffer(0, IID_PPV_ARGS(&back));
    if (back.Get() != backFor) {
        backSrv.Reset();
        gpu.dev->CreateShaderResourceView(back.Get(), nullptr, &backSrv);
        backFor = back.Get();
    }
    gpu.Ensure(vcamTex, CAM_W, CAM_H * 3 / 2, DXGI_FORMAT_R8_UNORM);
    float cw = view.canvasW, ch = view.canvasH, f = std::min(CAM_W / cw, CAM_H / ch);
    struct { float scale[2], offset[2], src[2]; int chroma, height, width; float pad[3]; } c{{f, f}, {(CAM_W - cw * f) / 2, (CAM_H - ch * f) / 2}, {cw, ch}, 0, CAM_H, CAM_W};
    gpu.Run("vcam", &c, sizeof c, {backSrv.Get()}, {vcamTex.uav.Get()}, CAM_W, CAM_H);
    c.chroma = 1;
    gpu.Run("vcam", &c, sizeof c, {backSrv.Get()}, {vcamTex.uav.Get()}, CAM_W / 2, CAM_H / 2);
    auto& stage = vcamStage[vcamCount % 3];
    if (!stage) {
        D3D11_TEXTURE2D_DESC d{(UINT)CAM_W, (UINT)CAM_H * 3 / 2, 1, 1, DXGI_FORMAT_R8_UNORM, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0};
        gpu.dev->CreateTexture2D(&d, nullptr, &stage);
    }
    gpu.ctx->CopyResource(stage.Get(), vcamTex.t.Get());
    // Read the copy made two frames ago, so the CPU never waits for the GPU.
    if (vcamCount >= 2) {
        auto& old = vcamStage[(vcamCount - 2) % 3];
        D3D11_MAPPED_SUBRESOURCE m;
        if (old && SUCCEEDED(gpu.ctx->Map(old.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &m))) {
            auto* h = (QueueHeader*)vcamMem;
            uint32_t inc = ++h->writeIdx, idx = inc % 3;
            uint8_t* f = vcamMem + h->offsets[idx];
            LARGE_INTEGER t;
            QueryPerformanceCounter(&t);
            *(uint64_t*)f = (uint64_t)t.QuadPart;
            for (int y = 0; y < CAM_H * 3 / 2; y++) memcpy(f + FRAME_HEAD + size_t(y) * CAM_W, (uint8_t*)m.pData + size_t(y) * m.RowPitch, CAM_W);
            gpu.ctx->Unmap(old.Get(), 0);
            h->readIdx = inc;
            h->state = 2;                                    // ready
        }
    }
    vcamCount++;
}

void Engine::VcamClose() {
    if (vcamMem) { ((QueueHeader*)vcamMem)->state = 3; UnmapViewOfFile(vcamMem); vcamMem = nullptr; Log("virtual camera off"); }
    if (vcamMap) { CloseHandle(vcamMap); vcamMap = nullptr; }
    std::lock_guard l(statLock);
    stats.vcam.clear();
}

// --- touch effects and the movement of the 3D phone --------------------------------------------
static void Hue(float h, float& r, float& g, float& b) {
    auto c = [&](float o) { return std::clamp(std::fabs(std::fmod(h + o, 1.f) * 6 - 3) - 1, 0.f, 1.f) * 0.85f + 0.15f; };
    r = c(1);
    g = c(0.6667f);
    b = c(0.3333f);
}

void Engine::Touches(double now, float dt) {
    // Finger data overtakes the picture on its way here. Let the picture catch up.
    double wait = 45 + g.videoDelayMs;
    std::vector<TouchEvent> ready;
    {
        std::lock_guard l(inLock);
        while (!touchQueue.empty() && touchQueue.front().at + wait <= now) { ready.push_back(std::move(touchQueue.front())); touchQueue.pop_front(); }
    }
    float unit = std::min(view.phoneW, view.phoneH);
    bool land = view.videoW > view.videoH;
    int rot = g.rotation;
    if (land != bool(rot & 1)) rot = land ? 1 : 0;        // the picture turned before the status arrived
    auto add = [&](float x, float y, float size, float kind, float hue, float alpha, float vx, float vy, float life, float grow) {
        if (particles.size() >= MAX_PARTICLES) return;
        Live l{};
        l.p.x = x; l.p.y = y; l.p.size = size; l.p.kind = kind; l.p.a = alpha;
        Hue(hue, l.p.r, l.p.g, l.p.b);
        l.vx = vx; l.vy = vy; l.life = l.span = life; l.grow = grow;
        particles.push_back(l);
    };
    size_t before0 = particles.size();
    bool fromPanel = false;
    for (auto& e : ready) {
        fromPanel |= !e.pointer && !e.points.empty();
        std::map<int, std::pair<float, float>> down;
        auto& before = fingerSet[e.pointer ? 1 : 0];
        for (auto& t : e.points) {
            float x = t.x, y = t.y;                    // the phone's panel reports the upright phone; the mouse the picture as shown
            if (!e.pointer && rot == 1) { x = t.y; y = 1 - t.x; }
            else if (!e.pointer && rot == 2) { x = 1 - t.x; y = 1 - t.y; }
            else if (!e.pointer && rot == 3) { x = 1 - t.y; y = t.x; }
            down[t.id] = {x, y};
            float cx, cy, s = ToCanvas(x, y, cx, cy), ox = cx, oy = cy;
            auto old = before.find(t.id);
            bool pressed = old == before.end();
            if (!pressed) ToCanvas(old->second.first, old->second.second, ox, oy);
            float dx = cx - ox, dy = cy - oy, dist = std::hypot(dx, dy), hue = float(std::fmod(now / 4000 + t.id * 0.23, 1));
            if (set.touchFx == 1) {
                if (pressed) {
                    add(cx, cy, unit * 0.03f * s, 1, hue, 1, 0, 0, 0.55f, unit * 0.22f);
                    add(cx, cy, unit * 0.02f * s, 1, hue + 0.1f, 0.6f, 0, 0, 0.8f, unit * 0.14f);
                } else if (dist > unit * 0.01f) add(cx, cy, unit * 0.035f * s, 0, hue, 0.35f, 0, 0, 0.25f, 0);
            } else if (set.touchFx == 2) {
                int n = std::clamp(int(dist / (unit * 0.008f)), 1, 40);
                for (int i = 1; i <= n; i++)
                    add(ox + dx * i / n, oy + dy * i / n, unit * 0.045f * s, 0, hue, 0.5f, Rand(-1, 1) * unit * 0.02f, Rand(-1, 1) * unit * 0.02f, 0.45f, -unit * 0.07f);
                if (pressed) add(cx, cy, unit * 0.04f, 1, hue, 1, 0, 0, 0.4f, unit * 0.2f);
            } else if (set.touchFx == 3) {
                int n = pressed ? 34 : std::clamp(int(dist / (unit * 0.016f)), 0, 12);
                for (int i = 0; i < n; i++) {
                    float a = Rand(0, 6.283f), v = unit * Rand(0.2f, pressed ? 1.5f : 0.7f);
                    add(cx, cy, unit * Rand(0.016f, 0.038f) * s, 2, 0.06f + Rand(0, 0.09f) + (Rand(0, 1) > 0.85f ? 0.5f : 0), 1, cos(a) * v, sin(a) * v, Rand(0.25f, 0.7f), 0);
                }
                if (pressed) add(cx, cy, unit * 0.12f, 0, 0.1f, 0.7f, 0, 0, 0.18f, unit * 0.2f);
            }
            if (set.heatmap) {
                for (int j = -5; j <= 5; j++)
                    for (int i = -5; i <= 5; i++) {
                        int hx = int(x * HEATN) + i, hy = int(y * HEATN) + j;
                        float ax = i * (land ? 1.f : 0.45f), ay = j * (land ? 0.45f : 1.f);     // round on screen
                        if (hx >= 0 && hy >= 0 && hx < HEATN && hy < HEATN) heat[hy * HEATN + hx] += (pressed ? 1.f : 0.12f) * std::exp(-(ax * ax + ay * ay) / 3);
                    }
                heatUsed = true;
            }
        }
        before.swap(down);
        fingers.clear();
        for (auto& [id, p] : fingerSet[0]) fingers[id] = p;
        for (auto& [id, p] : fingerSet[1]) fingers[1000 + id] = p;
    }
    static bool told = false;
    if (!told && fromPanel && particles.size() > before0) { told = true; Log("first touch effect from the phone's panel"); }
    if (heatUsed) {
        float keep = std::exp(-dt / 25);
        heatMax = 1.5f;
        for (float& v : heat) { v *= keep; heatMax = std::max(heatMax, v); }
        if (!set.heatmap) { std::fill(heat.begin(), heat.end(), 0.f); heatUsed = false; }
    }
    for (size_t i = 0; i < particles.size();) {
        Live& l = particles[i];
        l.life -= dt;
        if (l.life <= 0) { l = particles.back(); particles.pop_back(); continue; }
        float k = l.life / l.span;
        l.p.x += l.vx * dt;
        l.p.y += l.vy * dt;
        if (l.p.kind == 2) {                               // sparks fall and point where they fly
            l.vy += unit * 1.6f * dt;
            l.vx *= 1 - 1.5f * dt;
            float n = std::max(std::hypot(l.vx, l.vy), 1.f);
            l.p.dx = l.vx / n;
            l.p.dy = l.vy / n;
        }
        l.p.size = std::max(0.5f, l.p.size + l.grow * dt * (l.grow > 0 ? k * 2 : 1));
        l.p.a = std::min(l.p.a, k * 1.4f);
        i++;
    }
    // The 3D phone sways a little and gives way where a finger presses.
    float wantYaw = 0.20f * (float)sin(now * 0.00047), wantPitch = 0.07f * (float)sin(now * 0.00061 + 1);
    if (!fingers.empty()) {
        float ax = 0, ay = 0;
        for (auto& [k, p] : fingers) { ax += p.first - 0.5f; ay += p.second - 0.5f; }
        wantYaw -= ax / fingers.size() * 0.55f;
        wantPitch += ay / fingers.size() * 0.45f;
    }
    float h = std::min(dt, 0.03f);
    vYaw += ((wantYaw - yaw) * 70 - vYaw * 9) * h;
    vPitch += ((wantPitch - pitch) * 70 - vPitch * 9) * h;
    yaw += vYaw * h;
    pitch += vPitch * h;
    roll = yaw * 0.10f;
}

// --- texts on the stage -------------------------------------------------------------------------
// Texts the viewers see, in the streamer's language.
static wstring Words(const string& lang, const string& key) {
    static const std::map<string, std::map<string, const wchar_t*>> t = {
        {"brb", {{"en", L"Be right back"}, {"de", L"Gleich zurück"}, {"es", L"Vuelvo enseguida"}, {"fr", L"Je reviens tout de suite"}, {"pt", L"Já volto"}, {"tr", L"Hemen dönüyorum"}}},
        {"hidden", {{"en", L"The screen is hidden for a moment"}, {"de", L"Der Bildschirm ist gerade ausgeblendet"}, {"es", L"La pantalla está oculta un momento"},
                    {"fr", L"L'écran est masqué un instant"}, {"pt", L"A tela está oculta por um momento"}, {"tr", L"Ekran kısa süreliğine gizlendi"}}},
        {"waiting", {{"en", L"Waiting for the phone"}, {"de", L"Warte auf das Handy"}, {"es", L"Esperando el móvil"}, {"fr", L"En attente du téléphone"}, {"pt", L"Aguardando o celular"}, {"tr", L"Telefon bekleniyor"}}},
        {"replay", {{"en", L"REPLAY"}, {"de", L"REPLAY"}, {"es", L"REPETICIÓN"}, {"fr", L"RALENTI"}, {"pt", L"REPLAY"}, {"tr", L"TEKRAR"}}},
        {"ready", {{"en", L"Chat plays! Type a cell like b3"}, {"de", L"Chat spielt mit! Schreib ein Feld wie b3"}, {"es", L"¡El chat juega! Escribe una casilla como b3"},
                   {"fr", L"Le chat joue ! Écris une case comme b3"}, {"pt", L"O chat joga! Digite um campo como b3"}, {"tr", L"Sohbet oynuyor! b3 gibi bir alan yaz"}}},
        {"connecting", {{"en", L"Connecting to #"}, {"de", L"Verbinde mit #"}, {"es", L"Conectando con #"}, {"fr", L"Connexion à #"}, {"pt", L"Conectando a #"}, {"tr", L"Bağlanılıyor: #"}}},
        {"unreachable", {{"en", L"Chat server not reachable"}, {"de", L"Chat-Server nicht erreichbar"}, {"es", L"Servidor del chat no disponible"},
                         {"fr", L"Serveur du chat injoignable"}, {"pt", L"Servidor do chat indisponível"}, {"tr", L"Sohbet sunucusuna ulaşılamıyor"}}},
        {"lost", {{"en", L"Chat connection lost, trying again"}, {"de", L"Chat-Verbindung verloren, neuer Versuch"}, {"es", L"Conexión del chat perdida, reintentando"},
                  {"fr", L"Connexion au chat perdue, nouvel essai"}, {"pt", L"Conexão do chat perdida, tentando de novo"}, {"tr", L"Sohbet bağlantısı koptu, yeniden deneniyor"}}},
        {"modpause", {{"en", L"Paused by a moderator"}, {"de", L"Von einem Mod pausiert"}, {"es", L"Pausado por un moderador"}, {"fr", L"En pause par un modérateur"},
                      {"pt", L"Pausado por um moderador"}, {"tr", L"Bir moderatör duraklattı"}}},
        {"otherapp", {{"en", L"Paused: another app is open"}, {"de", L"Pausiert: eine andere App ist offen"}, {"es", L"En pausa: hay otra app abierta"},
                      {"fr", L"En pause : une autre app est ouverte"}, {"pt", L"Pausado: outro app está aberto"}, {"tr", L"Duraklatıldı: başka bir uygulama açık"}}},
    };
    string k = key.substr(0, key.find(':'));
    auto i = t.find(k);
    if (i == t.end()) return Widen(key);
    auto j = i->second.find(lang);
    wstring s = j != i->second.end() ? j->second : i->second.at("en");
    if (k == "connecting") s += Widen(key.substr(key.find(':') + 1));
    return s;
}

void Engine::DrawOverlay() {
    ChatView cv;
    { std::lock_guard l(inLock); cv = chat; }
    EngineStats st = Stats();
    int cw = (int)view.canvasW, ch = (int)view.canvasH;
    string lang = UiLanguage();
    bool blink = int(NowMs() / 500) & 1, waiting = idle && !replaying;
    string key;                                            // everything the texts depend on
    if (hide >= 1) key += "hide;";
    if (waiting && hide < 1) key += Format("wait%.0f %.0f %.0f %.0f;", view.cx, view.cy, view.phoneW, view.phoneH);
    if (replaying) key += Format("rep%d;", blink);
    if (set.hud) key += Format("hud%.0f %.0f %.0f %d;", st.sourceFps, st.outputFps, st.delayMs, (int)g.battery);
    if (cv.on) {
        key += Format("chat%d %d %.0f %.0f %s;", cv.columns, cv.rows, view.phoneW, view.phoneH, cv.status.c_str());
        for (auto& v : cv.votes) key += v.first + std::to_string(v.second) + ",";
    }
    overlayOn = !key.empty() && d2d && dwrite;
    if (!overlayOn) { overlayKey.clear(); return; }
    key += Format("%dx%d %s %.0f %.0f %.0f %.0f", cw, ch, lang.c_str(), view.cx, view.cy, view.phoneW, view.phoneH);
    if (key == overlayKey) return;
    overlayKey = key;

    if (!overlay.t || overlay.w != cw || overlay.h != ch) {
        overlay = {};
        overlayTarget.Reset();
        D3D11_TEXTURE2D_DESC d{(UINT)cw, (UINT)ch, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET, 0, 0};
        if (FAILED(gpu.dev->CreateTexture2D(&d, nullptr, &overlay.t))) { overlayOn = false; return; }
        gpu.dev->CreateShaderResourceView(overlay.t.Get(), nullptr, &overlay.srv);
        overlay.w = cw;
        overlay.h = ch;
        ComPtr<IDXGISurface> s;
        overlay.t.As(&s);
        auto p = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        d2d->CreateBitmapFromDxgiSurface(s.Get(), &p, &overlayTarget);
    }
    float u = std::min(cw, ch) / 100.f;
    ComPtr<ID2D1SolidColorBrush> brush;
    d2d->SetTarget(overlayTarget.Get());
    d2d->BeginDraw();
    d2d->Clear(D2D1::ColorF(0, 0));
    d2d->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    d2d->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &brush);
    auto text = [&](const wstring& s, float x, float y, float w, float h, float size, D2D1_COLOR_F col, bool center, DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_SEMI_BOLD) {
        ComPtr<IDWriteTextFormat> f;
        dwrite->CreateTextFormat(L"Segoe UI", nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"", &f);
        if (!f) return;
        f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        f->SetTextAlignment(center ? DWRITE_TEXT_ALIGNMENT_CENTER : DWRITE_TEXT_ALIGNMENT_LEADING);
        f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        brush->SetColor(col);
        d2d->DrawText(s.c_str(), (UINT32)s.size(), f.Get(), D2D1::RectF(x, y, x + w, y + h), brush.Get());
    };
    // How wide a text is at a given size, so it can be made to fit.
    auto measure = [&](const wstring& s, float size, DWRITE_FONT_WEIGHT weight) {
        ComPtr<IDWriteTextFormat> f;
        ComPtr<IDWriteTextLayout> l;
        DWRITE_TEXT_METRICS m{};
        dwrite->CreateTextFormat(L"Segoe UI", nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"", &f);
        if (f && SUCCEEDED(dwrite->CreateTextLayout(s.c_str(), (UINT32)s.size(), f.Get(), 1e5f, 1e4f, &l)) && SUCCEEDED(l->GetMetrics(&m))) return m.widthIncludingTrailingWhitespace;
        return size * 0.55f * s.size();
    };
    auto fit = [&](const wstring& s, float size, float room, DWRITE_FONT_WEIGHT weight) { return std::min(size, size * room / std::max(1.f, measure(s, size, weight))); };
    auto pill = [&](float x, float y, float w, float h, D2D1_COLOR_F col) {
        brush->SetColor(col);
        d2d->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x, y, x + w, y + h), h / 2, h / 2), brush.Get());
    };
    const auto white = D2D1::ColorF(1, 1, 1, 1), dark = D2D1::ColorF(0.03f, 0.03f, 0.05f, 0.72f);

    if (cv.on && hide < 1) {
        if (!view.deep) {                                  // the grid viewers aim with
            float x0 = view.cx - view.phoneW / 2, y0 = view.cy - view.phoneH / 2, gw = view.phoneW / cv.columns, gh = view.phoneH / cv.rows, fs = std::min(gw, gh) * 0.24f;
            brush->SetColor(D2D1::ColorF(1, 1, 1, 0.16f));
            for (int i = 1; i < cv.columns; i++) d2d->DrawLine({x0 + i * gw, y0}, {x0 + i * gw, y0 + view.phoneH}, brush.Get(), u * 0.12f);
            for (int i = 1; i < cv.rows; i++) d2d->DrawLine({x0, y0 + i * gh}, {x0 + view.phoneW, y0 + i * gh}, brush.Get(), u * 0.12f);
            for (int r = 0; r < cv.rows; r++)
                for (int c = 0; c < cv.columns; c++) {
                    wstring s = wstring(1, wchar_t(L'A' + c)) + std::to_wstring(r + 1);
                    float x = x0 + c * gw + fs * 0.25f, y = y0 + r * gh + fs * 0.1f;
                    text(s, x + u * 0.1f, y + u * 0.1f, gw, fs * 1.3f, fs, D2D1::ColorF(0, 0, 0, 0.5f), false);
                    text(s, x, y, gw, fs * 1.3f, fs, D2D1::ColorF(1, 1, 1, 0.6f), false);
                }
        }
        float h = u * 4.6f, w = u * 40, x = u * 3, y = ch - h * (1.6f + cv.votes.size() * 1.1f);
        pill(x, y, w, h, dark);
        text(Words(lang, cv.status), x + h * 0.5f, y, w - h, h, h * 0.5f, white, false);
        int most = 1;
        for (auto& v : cv.votes) most = std::max(most, v.second);
        for (auto& v : cv.votes) {
            y += h * 1.1f;
            pill(x, y, w, h, dark);
            pill(x, y, std::max(h, w * v.second / most), h, D2D1::ColorF(1, 1, 1, 0.24f));
            text(Widen(v.first), x + h * 0.5f, y, w, h, h * 0.52f, white, false);
            text(std::to_wstring(v.second), x + w - h * 1.4f, y, h, h, h * 0.52f, white, true);
        }
    }
    if (replaying && hide < 1) {
        wstring label = Words(lang, "replay") + Widen(Format("  %.2gx", replaySpeedNow));
        float h = u * 5.4f, w = measure(label, h * 0.5f, DWRITE_FONT_WEIGHT_BOLD) + h * 1.5f, x = u * 4, y = u * 4;     // as wide as its text
        pill(x, y, w, h, dark);
        if (blink) { brush->SetColor(D2D1::ColorF(1, 0.25f, 0.3f)); d2d->FillEllipse(D2D1::Ellipse({x + h * 0.62f, y + h / 2}, h * 0.17f, h * 0.17f), brush.Get()); }
        text(label, x + h * 1.05f, y, w, h, h * 0.5f, white, false, DWRITE_FONT_WEIGHT_BOLD);
    }
    if (set.hud && hide < 1) {
        string s = Format("%.0f \xE2\x86\x92 %.0f fps    %.0f ms", st.sourceFps, st.outputFps, st.delayMs);
        if (g.battery >= 0) s += Format("    %d%%", (int)g.battery);
        float h = u * 3.4f, w = h * 0.29f * s.size() + h;
        pill(cw - w - u * 2, ch - h - u * 2, w, h, dark);
        text(Widen(s), cw - w - u * 2, ch - h - u * 2, w, h, h * 0.5f, white, true);
    }
    if (hide >= 1) {                                       // on the phone, wherever it stands, and never wider than it
        wstring title = Words(lang, "brb"), line = Words(lang, "hidden");
        float big = fit(title, std::min(u * 8, view.phoneW * 0.13f), view.phoneW * 0.86f, DWRITE_FONT_WEIGHT_BOLD);
        float subSize = fit(line, std::min(u * 3, view.phoneW * 0.05f), view.phoneW * 0.86f, DWRITE_FONT_WEIGHT_NORMAL), x = view.cx - cw;
        text(title, x, view.cy - big * 1.05f, cw * 2.f, big * 1.3f, big, white, true, DWRITE_FONT_WEIGHT_BOLD);
        text(line, x, view.cy + big * 0.3f, cw * 2.f, subSize * 1.6f, subSize, D2D1::ColorF(1, 1, 1, 0.65f), true, DWRITE_FONT_WEIGHT_NORMAL);
    } else if (waiting) {                                  // nothing to show yet, or the phone went away
        wstring s = Words(lang, "waiting");
        float h = std::min(u * 4.4f, view.phoneW * 0.09f), size = fit(s, h * 0.46f, view.phoneW * 0.8f, DWRITE_FONT_WEIGHT_NORMAL);
        h = size / 0.46f;
        float w = measure(s, size, DWRITE_FONT_WEIGHT_NORMAL) + h * 1.4f;
        pill(view.cx - w / 2, view.cy - h / 2, w, h, dark);
        text(s, view.cx - w / 2, view.cy - h / 2, w, h, size, D2D1::ColorF(1, 1, 1, 0.8f), true, DWRITE_FONT_WEIGHT_NORMAL);
    }
    d2d->EndDraw();
    d2d->SetTarget(nullptr);
}
