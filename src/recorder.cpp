#include "recorder.h"
#include <mfapi.h>

bool Recorder::Start(ID3D11Device* device, int w, int h, const wstring& path) {
    std::lock_guard l(lock);
    UINT token = 0;
    ComPtr<IMFAttributes> a;
    MFCreateAttributes(&a, 3);
    if (FAILED(MFCreateDXGIDeviceManager(&token, &manager)) || FAILED(manager->ResetDevice(device, token))) return false;
    a->SetUnknown(MF_SINK_WRITER_D3D_MANAGER, manager.Get());
    a->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
    HRESULT hr = MFCreateSinkWriterFromURL(path.c_str(), nullptr, a.Get(), &writer);

    auto videoType = [&](const GUID& sub) {
        ComPtr<IMFMediaType> t;
        MFCreateMediaType(&t);
        t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
        t->SetGUID(MF_MT_SUBTYPE, sub);
        t->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
        MFSetAttributeSize(t.Get(), MF_MT_FRAME_SIZE, w, h);
        MFSetAttributeRatio(t.Get(), MF_MT_FRAME_RATE, 60, 1);
        MFSetAttributeRatio(t.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
        return t;
    };
    auto out = videoType(MFVideoFormat_H264), in = videoType(MFVideoFormat_ARGB32);
    out->SetUINT32(MF_MT_AVG_BITRATE, std::clamp(UINT32(w * h * 60 * 0.05), 6000000u, 30000000u));
    if (SUCCEEDED(hr)) hr = writer->AddStream(out.Get(), &video);
    if (SUCCEEDED(hr)) hr = writer->SetInputMediaType(video, in.Get(), nullptr);

    ComPtr<IMFMediaType> aOut, aIn;
    for (IMFMediaType** m : {aOut.ReleaseAndGetAddressOf(), aIn.ReleaseAndGetAddressOf()}) {
        MFCreateMediaType(m);
        (*m)->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        (*m)->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        (*m)->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, 48000);
        (*m)->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
    }
    aOut->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
    aOut->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 24000);
    aIn->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
    aIn->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4);
    aIn->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 192000);
    if (SUCCEEDED(hr)) hr = writer->AddStream(aOut.Get(), &audio);
    if (SUCCEEDED(hr)) hr = writer->SetInputMediaType(audio, aIn.Get(), nullptr);
    if (SUCCEEDED(hr)) hr = writer->BeginWriting();

    D3D11_TEXTURE2D_DESC d{(UINT)w, (UINT)h, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET, 0, 0};
    for (auto& p : pool) if (SUCCEEDED(hr)) hr = device->CreateTexture2D(&d, nullptr, &p);
    if (FAILED(hr)) { Log("stage recording failed to start: %08x", hr); writer.Reset(); manager.Reset(); return false; }
    width = w;
    height = h;
    file = path;
    started = NowMs();
    soundFrames = 0;
    on = true;
    Log("recording the stage to %s", Narrow(path).c_str());
    return true;
}

void Recorder::Frame(ID3D11DeviceContext* ctx, ID3D11Texture2D* back) {
    if (!on) return;
    std::lock_guard l(lock);
    // Eight textures in turn: the writer holds back the caller before it falls further behind.
    ID3D11Texture2D* t = pool[next++ % 8].Get();
    ctx->CopyResource(t, back);
    ComPtr<IMFMediaBuffer> b;
    ComPtr<IMFSample> s;
    if (FAILED(MFCreateDXGISurfaceBuffer(__uuidof(ID3D11Texture2D), t, 0, FALSE, &b))) return;
    ComPtr<IMF2DBuffer> b2;
    DWORD len = 0;
    if (SUCCEEDED(b.As(&b2)) && SUCCEEDED(b2->GetContiguousLength(&len))) b->SetCurrentLength(len);
    MFCreateSample(&s);
    s->AddBuffer(b.Get());
    s->SetSampleTime(LONGLONG((NowMs() - started) * 10000));
    s->SetSampleDuration(166667);
    HRESULT hr = writer->WriteSample(video, s.Get());
    if (FAILED(hr)) Log("stage recording frame: %08x", hr);
}

void Recorder::Sound(const int16_t* pcm, int frames) {
    if (!on) return;
    std::lock_guard l(lock);
    if (!writer) return;
    // Sound is placed where the picture shows it: on arrival plus what the picture waits.
    LONGLONG at = LONGLONG((NowMs() - started + g.videoDelayMs) * 10000);
    if (at < 0) return;
    ComPtr<IMFMediaBuffer> b;
    ComPtr<IMFSample> s;
    BYTE* mem = nullptr;
    MFCreateMemoryBuffer(frames * 4, &b);
    b->Lock(&mem, nullptr, nullptr);
    memcpy(mem, pcm, frames * 4);
    b->Unlock();
    b->SetCurrentLength(frames * 4);
    MFCreateSample(&s);
    s->AddBuffer(b.Get());
    s->SetSampleTime(at);
    s->SetSampleDuration(LONGLONG(frames) * 10000000 / 48000);
    writer->WriteSample(audio, s.Get());
}

wstring Recorder::Stop() {
    if (!on) return L"";
    on = false;
    std::lock_guard l(lock);
    HRESULT hr = writer->Finalize();
    writer.Reset();
    manager.Reset();
    for (auto& p : pool) p.Reset();
    Log("stage recording ended: %08x", hr);
    return SUCCEEDED(hr) ? file : L"";
}
