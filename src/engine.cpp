// Engine, part 1: timing, decoding, frame generation, upscaling. Part 2 is stage.cpp.
#include "engine.h"
#include <avrt.h>

struct A4kPass { const char* shader; int in[7]; int inCount, out; };
#include "../shaders/gen/a4k.inc"

// --- start and stop --------------------------------------------------------------
bool Engine::Start(HWND output) {
    hwnd = output;
    if (!gpu.Init()) return false;
    stats.gpu = gpu.name;
    InitStage();
    wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (!timer) timer = CreateWaitableTimerW(nullptr, FALSE, nullptr);
    if (hwnd) {
        running = true;
        thread = std::thread([this] { Loop(); });
    }
    return true;
}

void Engine::Stop() {
    running = false;
    if (wake) SetEvent(wake);
    if (thread.joinable()) thread.join();
}

// --- input from other threads ------------------------------------------------------
void Engine::PushVideo(Packet&& p) {
    auto s = std::make_shared<Packet>(std::move(p));
    buffer.AddVideo(s);
    { std::lock_guard l(inLock); incoming.push_back(std::move(s)); }
    SetEvent(wake);
}
void Engine::PushAudio(int64_t pts, const int16_t* pcm, int frames) {
    audio.Push(pcm, frames);
    recorder.Sound(pcm, frames);
    buffer.AddAudio(pts, pcm, frames);
}
void Engine::SetTouches(const std::vector<TouchPoint>& t) {
    {
        std::lock_guard l(inLock);
        touchQueue.push_back({NowMs(), t});
        if (touchQueue.size() > 500) touchQueue.pop_front();
    }
    SetEvent(wake);                      // a still picture would otherwise start the effect up to 250 ms late
}
void Engine::PointerTouch(float x, float y, bool down) {
    {
        std::lock_guard l(inLock);
        TouchEvent e{NowMs(), {}, true};
        if (down) e.points.push_back({0, x, y});
        touchQueue.push_back(e);
        if (touchQueue.size() > 500) touchQueue.pop_front();
    }
    SetEvent(wake);
}
void Engine::PhoneGone() {
    buffer.Clear();
    {
        std::lock_guard l(inLock);
        gone = true;
        idle = true;
        touchQueue.push_back({NowMs(), {}});
    }
    SetEvent(wake);
}
void Engine::PlayReplay() { replayToggle = true; SetEvent(wake); }
void Engine::ToggleRecording(std::function<void(wstring)> done) { { std::lock_guard l(inLock); recordDone = done; } recordToggle = true; SetEvent(wake); }
void Engine::SetChat(const ChatView& v) { std::lock_guard l(inLock); chat = v; }
void Engine::SaveShot(const wstring& path) { { std::lock_guard l(inLock); shots.push_back(path); } SetEvent(wake); }
EngineStats Engine::Stats() { std::lock_guard l(statLock); EngineStats s = stats; s.replaying = replaying; return s; }

void Engine::SaveClip(std::function<void(wstring)> done) {
    auto c = std::make_shared<ReplayCut>(buffer.Cut(GetSettings().clipSeconds));
    std::thread([c, done] {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        done(ReplayBuffer::SaveMp4(*c));
        CoUninitialize();
    }).detach();
}

// --- main loop -----------------------------------------------------------------------
void Engine::Loop() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    DWORD task = 0;
    AvSetMmThreadCharacteristicsW(L"Games", &task);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    statFrom = lastTick = NowMs();
    while (running) {
        set = GetSettings();
        ApplyPerf(set);
        double now = NowMs();
        // Effects that move on their own need new pictures even when the phone sends none.
        bool moving = !particles.empty() || !fingers.empty() || set.glow > 0 || set.filter == 1 || set.filter == 3 ||
                      set.backdrop == 2 || set.backdrop == 5 || set.frame == 3 || hide > 0;
        double step = 1000.0 / std::clamp(set.targetFps, 60, 240);
        double next = std::max(now, lastPresent + (moving ? step : set.vcam ? 33 : 250));   // the camera needs a steady 30 fps
        if (!due.empty()) next = std::min(next, due.front().at);
        { std::lock_guard l(inLock); if (!waiting.empty()) next = std::min(next, waiting.front()->arrived + std::clamp(set.safeDelay, 0, 2000)); }
        if (replaying) next = std::min(next, now + 2);
        if (next > now) {
            LARGE_INTEGER t;
            t.QuadPart = -(LONGLONG)((next - now) * 10000);
            SetWaitableTimer(timer, &t, 0, nullptr, nullptr, FALSE);
            HANDLE h[] = {wake, timer};
            WaitForMultipleObjects(2, h, FALSE, 250);
        }
        if (!running) break;

        std::vector<std::shared_ptr<Packet>> in;
        bool lost = false;
        { std::lock_guard l(inLock); for (auto& p : incoming) waiting.push_back(p); incoming.clear(); std::swap(lost, gone); }
        if (lost) { decoder.Close(); due.clear(); havePair = false; waiting.clear(); }
        // Safety delay: pictures wait, so the privacy shield is always up before they are shown.
        double hold = std::clamp(set.safeDelay, 0, 2000);
        while (!waiting.empty() && waiting.front()->arrived + hold <= NowMs()) { in.push_back(waiting.front()); waiting.pop_front(); }
        for (auto& p : in) {
            statBytes += p->data.size();
            if (!decoder.IsOpen(p->width, p->height, p->hevc)) {
                if (!p->key || !decoder.Open(gpu.dev.Get(), p->width, p->height, p->hevc)) continue;
                havePair = false;
            }
            double t0 = NowMs(), arrived = p->arrived;
            decoder.Decode(*p, [&](const Picture& pic) {
                if (replaying) Convert(live, pic, false);
                else NewFrame(pic, arrived, 1);
            });
            std::lock_guard l(statLock);
            stats.decodeMs += (float(NowMs() - t0) - stats.decodeMs) * 0.05f;
        }
        if (replayToggle.exchange(false)) { if (replaying) EndReplay(); else BeginReplay(); }
        if (recordToggle.exchange(false)) {
            std::function<void(wstring)> done;
            { std::lock_guard l(inLock); done = recordDone; }
            if (recorder.On()) { wstring f = recorder.Stop(); if (done) done(f); }
            else if (canvasW > 0) {
                SYSTEMTIME st;
                GetLocalTime(&st);
                wchar_t name[96];
                swprintf_s(name, L"\\Hypercast Recording %04d-%02d-%02d %02d-%02d-%02d.mp4", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
                if (!recorder.Start(gpu.dev.Get(), canvasW, canvasH, ClipsDir() + name) && done) done(L"");
            }
        }
        if (replaying) FeedReplay(NowMs());

        now = NowMs();
        float dt = std::min(float(now - lastTick) / 1000, 0.1f);
        lastTick = now;
        Touches(now, dt);
        // privacy: hide at once, come back gently
        bool raw = set.shieldAuto && (g.keyboardOpen || g.locked || g.shadeOpen);
        // With a safety delay the pictures on screen are older than the check: keep the shield up that much longer.
        if (raw) hideUntil = now + std::clamp(set.safeDelay, 0, 2000);
        bool wantHide = g.panic || raw || now < hideUntil;
        hide = wantHide ? 1.f : std::max(0.f, hide - dt * 2.5f);
        bass += (g.bass - bass) * std::min(1.f, dt * (g.bass > bass ? 40 : 7));
        beat += dt * (0.5f + 1.6f * bass);

        bool draw = now >= lastPresent + (moving ? step - 0.2 : set.vcam ? 32 : 240) || wantHide != wasHidden;
        if (wantHide != wasHidden) { wasHidden = wantHide; std::lock_guard l(statLock); stats.hidden = wantHide; }
        while (!due.empty() && due.front().at <= now + 0.3) {
            shownT = due.front().t;
            due.erase(due.begin());
            pictureNew = draw = true;
        }
        if (draw) { Render(shownT, pictureNew); WatchPerf(NowMs()); }

        if (now - statFrom >= 1000) {
            std::lock_guard l(statLock);
            stats.outputFps = float(presents * 1000 / (now - statFrom));
            stats.mbit = float(statBytes * 8 / 1000 / (now - statFrom));
            stats.gpuMs = gpu.GpuMs();
            presents = 0;
            statBytes = 0;
            statFrom = now;
        }
    }
    decoder.Close();
    replayDecoder.Close();
    VcamClose();
    if (recorder.On()) { wstring f = recorder.Stop(); if (recordDone) recordDone(f); }
    CoUninitialize();
}

// --- automatic performance: step down one setting at a time while the GPU can't keep up ------
// The steps, in order: lighter AI upscaling (down to FSR), 60 instead of more fps, no generated frames.
void Engine::ApplyPerf(Settings& s) {
    std::vector<string> done;
    for (int left = perfLevel; left > 0; left--) {
        if (s.upscaler >= 2) { s.upscaler--; if (done.empty() || done.back() != "upscaler") done.push_back("upscaler"); }
        else if (s.frameGen && s.targetFps > 60) { s.targetFps = 60; done.push_back("targetFps"); }
        else if (s.frameGen) { s.frameGen = 0; done.push_back("frameGen"); }
        else { perfLevel -= left; break; }               // nothing left to turn down
    }
    string r;
    for (auto& d : done) r += (r.empty() ? "" : ",") + d;
    std::lock_guard l(statLock);
    stats.reduced = r;
}

void Engine::WatchPerf(double now) {
    if (!GetSettings().autoPerf) { perfLevel = 0; return; }
    float budget = 1000.f / std::max(60, set.frameGen ? set.targetFps : 60), ms = gpu.GpuMs() * g.slowGpu;
    if (ms > budget * 0.8f) {
        underSince = 0;
        if (!overSince) overSince = now;
        else if (now - overSince > 1500) { perfLevel++; overSince = now; Log("graphics card busy (%.1f of %.1f ms): stepping down to level %d", ms, budget, perfLevel); }
    } else if (ms < budget * 0.35f && perfLevel > 0) {
        overSince = 0;
        if (!underSince) underSince = now;
        else if (now - underSince > 10000) { perfLevel--; underSince = now; Log("graphics card has room again: level %d", perfLevel); }
    } else overSince = underSince = 0;
}

// --- instant replay: the original stream again, slower, with generated frames in between ----
void Engine::BeginReplay() {
    cut = buffer.Cut(set.replaySeconds);
    if (cut.video.size() < 5 || !replayDecoder.Open(gpu.dev.Get(), cut.video[0]->width, cut.video[0]->height, cut.video[0]->hevc)) return;
    cutAt = 0;
    replaySpeedNow = std::clamp(set.replaySpeed, 0.1f, 1.f);
    replayStart = NowMs() + 60;
    replayEnd = replayStart + (cut.to - cut.from) / 1000.0 / replaySpeedNow;
    havePair = false;
    intervals.clear();
    clockOffset = 1e18;
    due.clear();
    audio.PlayReplay(cut.audio, (float)replaySpeedNow);
    replaying = true;
    if (onReplay) onReplay(true);
}

void Engine::FeedReplay(double now) {
    if (now > replayEnd) return EndReplay();
    while (cutAt < cut.video.size()) {
        auto& p = cut.video[cutAt];
        double at = replayStart + (p->pts - cut.from) / 1000.0 / replaySpeedNow;
        if (p->pts >= cut.from && at > now) break;
        cutAt++;
        // frames before the wanted range are only decoded, not shown
        replayDecoder.Decode(*p, [&](const Picture& pic) {
            if (pic.pts >= cut.from) NewFrame(pic, at, replaySpeedNow);
        });
    }
}

void Engine::EndReplay() {
    replaying = false;
    if (onReplay) onReplay(false);
    audio.StopReplay();
    replayDecoder.Close();
    cut = {};
    due.clear();
    intervals.clear();
    clockOffset = 1e18;
    havePair = false;
    if (live.rgb.t) {       // show the live picture again right away
        cur ^= 1;
        std::swap(frames[cur], live);
        due.push_back({NowMs(), 1});
    }
}

// --- frames ---------------------------------------------------------------------------
void Engine::Convert(Frame& f, const Picture& pic, bool pyramid) {
    const YuvInfo& i = pic.info;
    ID3D11ShaderResourceView *lumaSrv, *colourSrv;
    float texW, texH;
    if (pic.tex) {
        D3D11_TEXTURE2D_DESC d;
        pic.tex->GetDesc(&d);
        // Shaders cannot read every driver's decoder textures, so take a copy.
        if (gpu.Ensure(nv12, d.Width, d.Height, DXGI_FORMAT_NV12, false)) {
            D3D11_SHADER_RESOURCE_VIEW_DESC v{};
            v.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            v.Texture2D.MipLevels = 1;
            v.Format = DXGI_FORMAT_R8_UNORM;
            gpu.dev->CreateShaderResourceView(nv12.t.Get(), &v, nv12.srv.ReleaseAndGetAddressOf());
            v.Format = DXGI_FORMAT_R8G8_UNORM;
            gpu.dev->CreateShaderResourceView(nv12.t.Get(), &v, nv12Colour.ReleaseAndGetAddressOf());
        }
        gpu.ctx->CopySubresourceRegion(nv12.t.Get(), 0, 0, 0, 0, pic.tex, pic.slice, nullptr);
        lumaSrv = nv12.srv.Get();
        colourSrv = nv12Colour.Get();
        texW = (float)d.Width;
        texH = (float)d.Height;
    } else {
        // decoded on the processor: upload both planes
        int w = (i.width + 1) & ~1, h = (i.height + 1) & ~1;
        gpu.Ensure(memLuma, w, h, DXGI_FORMAT_R8_UNORM, false);
        gpu.Ensure(memColour, w / 2, h / 2, DXGI_FORMAT_R8G8_UNORM, false);
        gpu.ctx->UpdateSubresource(memLuma.t.Get(), 0, nullptr, pic.mem, pic.pitch, 0);
        gpu.ctx->UpdateSubresource(memColour.t.Get(), 0, nullptr, pic.mem + size_t(pic.pitch) * pic.memHeight, pic.pitch, 0);
        lumaSrv = memLuma.srv.Get();
        colourSrv = memColour.srv.Get();
        texW = (float)w;
        texH = (float)h;
    }
    gpu.Ensure(f.rgb, i.width, i.height, DXGI_FORMAT_R8G8B8A8_UNORM);
    gpu.Ensure(f.luma[0], i.width, i.height, DXGI_FORMAT_R8_UNORM);
    struct { float size[2], tex[2]; int bt709, full; float pad[2]; } c{{(float)i.width, (float)i.height}, {texW, texH}, i.bt709, i.fullRange};
    gpu.Run("nv12", &c, sizeof c, {lumaSrv, colourSrv}, {f.rgb.uav.Get(), f.luma[0].uav.Get()}, i.width, i.height);
    for (int k = 1; pyramid && k < 5; k++) {
        gpu.Ensure(f.luma[k], (f.luma[k - 1].w + 1) / 2, (f.luma[k - 1].h + 1) / 2, DXGI_FORMAT_R8_UNORM);
        float s[4] = {(float)f.luma[k].w, (float)f.luma[k].h};
        gpu.Run("half", s, sizeof s, {f.luma[k - 1].srv.Get()}, {f.luma[k].uav.Get()}, f.luma[k].w, f.luma[k].h);
    }
}

void Engine::NewFrame(const Picture& pic, double arrived, double speed) {
    idle = false;
    const YuvInfo& i = pic.info;
    int64_t pts = pic.pts;
    Frame& old = frames[cur];
    cur ^= 1;
    Frame& f = frames[cur];
    bool gen = set.frameGen != 0 || replaying;      // slow motion always needs generated frames
    Convert(f, pic, gen);
    f.pts = pts;
    f.arrived = arrived;
    f.pyramid = gen;
    motionReady = false;
    double now = NowMs(), gap = havePair ? (pts - old.pts) / 1000.0 / speed : 0;
    bool sameSize = havePair && old.rgb.w == f.rgb.w && old.rgb.h == f.rgb.h;
    havePair = true;

    if (gap > 1 && gap < 400) {
        intervals.push_back(gap);
        if (intervals.size() > 5) intervals.pop_front();
    }
    std::vector<double> sorted(intervals.begin(), intervals.end());
    std::sort(sorted.begin(), sorted.end());
    double typical = sorted.empty() ? 16.7 : sorted[sorted.size() / 2];
    // Motion starting after a still picture: follow the new pace at once instead of waiting for the median.
    if (gap > 1 && gap < typical * 0.6) typical = gap;
    int m = std::clamp((int)std::lround(set.targetFps * typical / 1000), 1, 12);

    due.clear();
    float delay = 0;
    // A longer pause than usual means the phone had nothing new to show: no motion to fill in.
    // Below 25 fps the phone is only repeating a still picture; waiting for it would just add delay.
    bool moving = replaying || typical <= 40;
    if (gen && moving && old.pyramid && sameSize && m > 1 && gap > 1 && gap < std::max(typical * 2.2, 70 / speed)) {
        if (set.frameGen == 2 && !replaying) {
            for (int k = 0; k < m; k++) due.push_back({now + k * gap / m, 1 + float(k) / m});
        } else {
            // Follow the phone's clock instead of the arrival times, which jump around a little.
            double phone = pts / 1000.0 / speed, lag = now - phone;
            if (lag < clockOffset || lag > clockOffset + 100) clockOffset = lag;
            else clockOffset += (lag - clockOffset) * 0.02;
            jitter += (lag - clockOffset - jitter) * 0.05;
            double base = std::max(now, phone + clockOffset + std::min(jitter, 6.0));
            for (int k = 1; k <= m; k++) due.push_back({base + (k - 1) * gap / m, float(k) / m});
            delay = float(gap * (m - 1) / m);
        }
    } else due.push_back({now, 1});
    g.videoDelayMs = replaying ? 0 : delay + std::clamp(set.safeDelay, 0, 2000);   // sound waits as long as the picture
    std::lock_guard l(statLock);
    stats.sourceFps = float(1000 / typical / speed);
    stats.multiplier = (int)due.size();
    stats.videoW = i.width;
    stats.videoH = i.height;
}

void Engine::Motion(Frame& a, Frame& b) {
    for (int k = 4; k >= 0; k--) {
        Tex &pa = a.luma[k], &pb = b.luma[k];
        int gw = (pa.w + 7) / 8, gh = (pa.h + 7) / 8;
        gpu.Ensure(field[k], gw, gh, DXGI_FORMAT_R16G16B16A16_FLOAT);
        struct { int size[2], parent[2]; int radius, refine; float lambda, zeroBonus; } c{{pa.w, pa.h}, {1, 1}, k == 4 ? 16 : 0, k == 4 ? 0 : 2, g.tune.lambda, g.tune.zeroBonus};
        if (k < 4) { c.parent[0] = field[k + 1].w; c.parent[1] = field[k + 1].h; }
        gpu.Run("motion", &c, sizeof c, {pa.srv.Get(), pb.srv.Get(), k < 4 ? field[k + 1].srv.Get() : nullptr}, {field[k].uav.Get()}, gw, gh, 4);
    }
    gpu.Ensure(fieldClean, field[0].w, field[0].h, DXGI_FORMAT_R16G16B16A16_FLOAT);
    gpu.Ensure(stat, 1, 1, DXGI_FORMAT_R32G32_FLOAT);
    int grid[4] = {field[0].w, field[0].h};
    gpu.Run("median", grid, sizeof grid, {field[0].srv.Get()}, {fieldClean.uav.Get()}, grid[0], grid[1]);
    gpu.Run("stat", grid, sizeof grid, {fieldClean.srv.Get()}, {stat.uav.Get()}, 1, 1, 1);
}

ID3D11ShaderResourceView* Engine::Generate(Frame& a, Frame& b, float t) {
    if (!motionReady) { Motion(a, b); motionReady = true; }
    gpu.Ensure(between, b.rgb.w, b.rgb.h, DXGI_FORMAT_R8G8B8A8_UNORM);
    struct { float size[2], t; int ahead; int grid[2]; float cutAt, k, damp, still, pad[2]; } c{
        {(float)b.rgb.w, (float)b.rgb.h}, t > 1 ? t - 1 : t, t > 1, {fieldClean.w, fieldClean.h}, g.tune.cutAt, g.tune.k, g.tune.damp, g.tune.still};
    gpu.Run("interp", &c, sizeof c, {a.rgb.srv.Get(), b.rgb.srv.Get(), a.luma[0].srv.Get(), b.luma[0].srv.Get(), fieldClean.srv.Get(), stat.srv.Get()}, {between.uav.Get()}, b.rgb.w, b.rgb.h);
    return between.srv.Get();
}

// --- upscaling --------------------------------------------------------------------------
void Engine::Scale(ID3D11ShaderResourceView* src, int sw, int sh, int dw, int dh) {
    const DXGI_FORMAT rgba = DXGI_FORMAT_R8G8B8A8_UNORM;
    if (set.upscaler >= 2 && dw > sw * 1.15f) {                   // neural network: always doubles, then fit
        const A4kPass* pass = set.upscaler == 2 ? a4kS : set.upscaler == 3 ? a4kM : a4kL;
        int n = (int)(set.upscaler == 2 ? std::size(a4kS) : set.upscaler == 3 ? std::size(a4kM) : std::size(a4kL));
        int c[4] = {sw, sh};
        for (int i = 0; i < n; i++) {
            bool last = pass[i].out < 0;
            int grow = last ? 2 : 1;
            Tex& out = last ? net2x : net[pass[i].out];
            gpu.Ensure(out, sw * grow, sh * grow, last ? rgba : DXGI_FORMAT_R16G16B16A16_FLOAT);
            ID3D11ShaderResourceView* in[7]{};
            for (int k = 0; k < pass[i].inCount; k++) in[k] = pass[i].in[k] ? net[pass[i].in[k]].srv.Get() : src;
            gpu.Run(pass[i].shader, c, sizeof c, {in[0], in[1], in[2], in[3], in[4], in[5], in[6]}, {out.uav.Get()}, out.w, out.h);
        }
        src = net2x.srv.Get();
        sw *= 2;
        sh *= 2;
    }
    bool sharpen = set.upscaler >= 1 && set.sharpness > 0.01f;
    gpu.Ensure(scaled, dw, dh, rgba);
    if (sharpen) gpu.Ensure(easu, dw, dh, rgba);
    Tex& first = sharpen ? easu : scaled;
    if (set.upscaler == 1 && dw > sw) {
        struct { float con[4][4]; int size[4]; } c{{{float(sw) / dw, float(sh) / dh, 0.5f * sw / dw - 0.5f, 0.5f * sh / dh - 0.5f},
                                                    {1.f / sw, 1.f / sh, 1.f / sw, -1.f / sh}, {-1.f / sw, 2.f / sh, 1.f / sw, 2.f / sh}, {0, 4.f / sh, 0, 0}}, {dw, dh}};
        gpu.Run("easu", &c, sizeof c, {src}, {first.uav.Get()}, dw, dh);
    } else {
        float c[4] = {(float)sw, (float)sh, (float)dw, (float)dh};
        gpu.Run("resample", c, sizeof c, {src}, {first.uav.Get()}, dw, dh);
    }
    if (sharpen) {
        struct { float con[4][4]; int size[4]; } c{};
        c.con[0][0] = std::exp2(-2.5f * (1 - std::min(set.sharpness, 1.f)));
        c.size[0] = dw;
        c.size[1] = dh;
        gpu.Run("rcas", &c, sizeof c, {easu.srv.Get()}, {scaled.uav.Get()}, dw, dh);
    }
}

// --- quality test -------------------------------------------------------------------------
static double Psnr(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
    double e = 0;
    for (size_t i = 0; i < a.size(); i += 4)
        for (int k = 0; k < 3; k++) { double d = double(a[i + k]) - b[i + k]; e += d * d; }
    e /= a.size() * 0.75;
    return e < 1e-6 ? 99 : 10 * std::log10(255 * 255 / e);
}

// Leaves out every second frame, generates it again and compares it with the original.
string Engine::Bench(const std::vector<std::shared_ptr<Packet>>& clip) {
    set = GetSettings();
    Decoder d;
    if (clip.empty() || !d.Open(gpu.dev.Get(), clip[0]->width, clip[0]->height, false)) return "cannot decode\n";
    Frame f[3];
    int n = 0, count = 0, w = 0, h = 0;
    double smooth = 0, blend = 0, repeat = 0, instant = 0, hold = 0, mSmooth = 0, mBlend = 0, mRepeat = 0, mInstant = 0, mHold = 0;
    int moving = 0;
    std::vector<uint8_t> truth, made, prev, next, mix;
    for (auto& p : clip) d.Decode(*p, [&](const Picture& pic) {
        int k = n++ % 2 ? 1 : 2;                     // odd frames are the hidden truth
        if (k == 2) std::swap(f[0], f[2]);
        Convert(f[k], pic, true);
        if (k != 2 || n < 4) return;
        gpu.Read(f[0].rgb.t.Get(), prev, w, h);
        gpu.Read(f[1].rgb.t.Get(), truth, w, h);
        gpu.Read(f[2].rgb.t.Get(), next, w, h);
        motionReady = false;
        Generate(f[0], f[2], 0.5f);
        gpu.Read(between.t.Get(), made, w, h);
        mix = prev;
        for (size_t x = 0; x < mix.size(); x++) mix[x] = uint8_t((prev[x] + next[x] + 1) / 2);
        double a = Psnr(made, truth), b = Psnr(mix, truth), r = Psnr(prev, truth);
        smooth += a;
        blend += b;
        repeat += r;
        bool busy = r < 34;                          // only frames with real motion show differences
        if (busy) { mSmooth += a; mBlend += b; mRepeat += r; moving++; }
        motionReady = false;                         // instant mode: guess the third frame from the first two
        Generate(f[0], f[1], 2.0f);
        gpu.Read(between.t.Get(), made, w, h);
        double ia = Psnr(made, next), ih = Psnr(truth, next);
        instant += ia;
        hold += ih;
        if (busy) { mInstant += ia; mHold += ih; }
        count++;
    });
    if (!count) return "no frames\n";
    int m = std::max(moving, 1);
    return Format("%d frames %dx%d | between: generated %.2f dB, blended %.2f, repeated %.2f | ahead: generated %.2f dB, repeated %.2f\n"
                  "%d moving frames | between: generated %.2f dB, blended %.2f, repeated %.2f | ahead: generated %.2f dB, repeated %.2f\n",
                  count, w, h, smooth / count, blend / count, repeat / count, instant / count, hold / count,
                  moving, mSmooth / m, mBlend / m, mRepeat / m, mInstant / m, mHold / m);
}
