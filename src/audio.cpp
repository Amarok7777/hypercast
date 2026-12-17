#include "audio.h"
#include <audioclient.h>
#include <avrt.h>
#include <mmdeviceapi.h>

void AudioOut::Start() { running = true; thread = std::thread([this] { Run(); }); }
void AudioOut::Stop() { running = false; if (thread.joinable()) thread.join(); }

void AudioOut::Push(const int16_t* pcm, int frames) {
    // Measure loudness here, so the effects also react when the volume is turned down.
    static float low = 0, env = 0, bassEnv = 0;
    for (int i = 0; i < frames; i++) {
        float m = (pcm[i * 2] + pcm[i * 2 + 1]) / 65536.f;
        low += (m - low) * 0.02f;                                    // about 150 Hz
        env = std::max(std::fabs(m), env * 0.9997f);
        bassEnv = std::max(std::fabs(low) * 2.2f, bassEnv * 0.9996f);
    }
    g.level = std::min(env, 1.f);
    g.bass = std::min(bassEnv, 1.f);
    std::lock_guard l(lock);
    for (int i = 0; i < frames * 2; i++) fifo.push_back(pcm[i] / 32768.f);
    while (fifo.size() > 48000 * 2) fifo.pop_front();
}

void AudioOut::PlayReplay(std::vector<int16_t> pcm, float speed) {
    std::lock_guard l(lock);
    replay = std::move(pcm);
    replayPos = 0;
    replaySpeed = speed;
}
void AudioOut::StopReplay() { std::lock_guard l(lock); replay.clear(); }

void AudioOut::Run() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    DWORD task = 0;
    AvSetMmThreadCharacteristicsW(L"Pro Audio", &task);
    while (running) {
        // Opened again whenever the output device changes or disappears.
        ComPtr<IMMDeviceEnumerator> en;
        ComPtr<IMMDevice> dev;
        ComPtr<IAudioClient> client;
        ComPtr<IAudioRenderClient> render;
        HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        WAVEFORMATEX f{WAVE_FORMAT_IEEE_FLOAT, 2, 48000, 48000 * 8, 8, 32, 0};
        UINT32 size = 0;
        bool ok = SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&en))) &&
                  SUCCEEDED(en->GetDefaultAudioEndpoint(eRender, eConsole, &dev)) &&
                  SUCCEEDED(dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)client.GetAddressOf())) &&
                  SUCCEEDED(client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY, 0, 0, &f, nullptr)) &&
                  SUCCEEDED(client->GetBufferSize(&size)) && SUCCEEDED(client->SetEventHandle(ev)) &&
                  SUCCEEDED(client->GetService(IID_PPV_ARGS(&render))) && SUCCEEDED(client->Start());
        if (!ok) { CloseHandle(ev); Sleep(1000); continue; }
        wchar_t* opened = nullptr;
        dev->GetId(&opened);
        double nextCheck = NowMs() + 2000, frac = 0;
        bool filling = true;
        float gain = 0;
        while (running) {
            WaitForSingleObject(ev, 100);
            UINT32 pad = 0;
            BYTE* mem = nullptr;
            if (FAILED(client->GetCurrentPadding(&pad))) break;
            UINT32 n = size - pad;
            if (!n) continue;
            if (FAILED(render->GetBuffer(n, &mem))) break;
            float* out = (float*)mem;
            Settings s = GetSettings();
            float want = (g.panic || g.muted) ? 0.f : s.volume;
            {
                std::lock_guard l(lock);
                double target = (s.audioBuffer + g.videoDelayMs) * 48.0, have = fifo.size() / 2.0;
                if (have > target + 48 * 150) { fifo.erase(fifo.begin(), fifo.begin() + (size_t)(have - target) * 2); have = target; }
                if (filling && have >= target) filling = false;
                // Phone and PC clocks never agree exactly: play up to 0.8 % faster or slower.
                double rate = 1 + std::clamp((have - target) / std::max(target, 480.0) * 0.01, -0.008, 0.008);
                bool rep = !replay.empty();
                for (UINT32 i = 0; i < n; i++) {
                    float L = 0, R = 0;
                    if (!filling) {
                        if (fifo.size() >= 4) {
                            L = float(fifo[0] + (fifo[2] - fifo[0]) * frac);
                            R = float(fifo[1] + (fifo[3] - fifo[1]) * frac);
                            for (frac += rate; frac >= 1 && fifo.size() >= 2; frac -= 1) { fifo.pop_front(); fifo.pop_front(); }
                        } else filling = true;
                    }
                    if (rep) {
                        size_t k = (size_t)replayPos * 2;
                        float a = float(replayPos - std::floor(replayPos)), rl = 0, rr = 0;
                        if (k + 3 < replay.size()) {
                            rl = (replay[k] * (1 - a) + replay[k + 2] * a) / 32768.f;
                            rr = (replay[k + 1] * (1 - a) + replay[k + 3] * a) / 32768.f;
                        }
                        replayPos += replaySpeed;
                        L = L * 0.15f + rl * 0.85f;
                        R = R * 0.15f + rr * 0.85f;
                    }
                    gain += (want - gain) * 0.004f;
                    out[i * 2] = L * gain;
                    out[i * 2 + 1] = R * gain;
                }
            }
            render->ReleaseBuffer(n, 0);
            if (NowMs() > nextCheck) {       // follow the default device
                nextCheck = NowMs() + 2000;
                ComPtr<IMMDevice> now;
                wchar_t* id = nullptr;
                bool same = SUCCEEDED(en->GetDefaultAudioEndpoint(eRender, eConsole, &now)) && SUCCEEDED(now->GetId(&id)) && opened && !wcscmp(id, opened);
                CoTaskMemFree(id);
                if (!same) break;
            }
        }
        client->Stop();
        CoTaskMemFree(opened);
        CloseHandle(ev);
    }
    CoUninitialize();
}
