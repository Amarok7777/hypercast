#include "replay.h"
#include <codecapi.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>

void ReplayBuffer::AddVideo(const std::shared_ptr<Packet>& p) {
    Settings s = GetSettings();
    int64_t keep = int64_t(std::max(s.clipSeconds, s.replaySeconds) + 5) * 1000000;
    std::lock_guard l(lock);
    if (!video.empty() && (video.back()->width != p->width || video.back()->height != p->height)) { video.clear(); bytes = 0; }
    video.push_back(p);
    bytes += p->data.size();
    while (video.size() > 1 && (p->pts - video.front()->pts > keep || bytes > (400u << 20))) { bytes -= video.front()->data.size(); video.pop_front(); }
    while (!audio.empty() && p->pts - audio.front().pts > keep) audio.pop_front();
}

void ReplayBuffer::AddAudio(int64_t pts, const int16_t* pcm, int frames) {
    std::lock_guard l(lock);
    audio.push_back({pts, std::vector<int16_t>(pcm, pcm + frames * 2)});
}

void ReplayBuffer::Clear() { std::lock_guard l(lock); video.clear(); audio.clear(); bytes = 0; }

ReplayCut ReplayBuffer::Cut(double seconds) {
    ReplayCut c;
    std::lock_guard l(lock);
    if (video.empty()) return c;
    c.to = video.back()->pts;
    c.from = c.to - int64_t(seconds * 1e6);
    size_t start = video.size();
    for (size_t i = 0; i < video.size(); i++)
        if (video[i]->key && (start == video.size() || video[i]->pts <= c.from)) start = i;
    c.video.assign(video.begin() + start, video.end());
    if (c.video.empty()) return c;
    c.from = std::max(c.from, c.video.front()->pts);
    // Lay the sound out on the same time line; gaps stay silent.
    c.audio.assign(size_t((c.to - c.from) * 48 / 1000) * 2, 0);
    for (auto& a : audio) {
        int64_t at = (a.pts - c.from) * 48 / 1000;
        for (size_t i = 0; i + 1 < a.pcm.size(); i += 2, at++)
            if (at >= 0 && size_t(at) * 2 + 1 < c.audio.size()) { c.audio[at * 2] = a.pcm[i]; c.audio[at * 2 + 1] = a.pcm[i + 1]; }
    }
    return c;
}

static ComPtr<IMFSample> Sample(const void* data, size_t size, LONGLONG time, LONGLONG duration) {
    ComPtr<IMFMediaBuffer> b;
    ComPtr<IMFSample> s;
    BYTE* mem = nullptr;
    MFCreateMemoryBuffer((DWORD)size, &b);
    b->Lock(&mem, nullptr, nullptr);
    memcpy(mem, data, size);
    b->Unlock();
    b->SetCurrentLength((DWORD)size);
    MFCreateSample(&s);
    s->AddBuffer(b.Get());
    s->SetSampleTime(time);
    s->SetSampleDuration(duration);
    return s;
}

wstring ReplayBuffer::SaveMp4(const ReplayCut& cut) {
    if (cut.video.size() < 2) return L"";
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t file[128];
    swprintf_s(file, L"\\Hypercast %04d-%02d-%02d %02d-%02d-%02d.mp4", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    wstring path = ClipsDir() + file;
    const Packet& first = *cut.video.front();
    int64_t base = first.pts;     // a clip has to begin with a key frame

    ComPtr<IMFSinkWriter> w;
    ComPtr<IMFMediaType> v, aOut, aIn;
    DWORD vi = 0, ai = 0;
    HRESULT hr = MFCreateSinkWriterFromURL(path.c_str(), nullptr, nullptr, &w);
    if (FAILED(hr)) { Log("clip: cannot create file %08x", hr); return L""; }

    // The SPS and PPS at the start of the first key frame describe the stream.
    // H.264: the first slice is NAL type 5; H.265: types below 32 are picture data.
    size_t headEnd = 0;
    for (size_t i = 0; i + 4 < first.data.size(); i++)
        if (!first.data[i] && !first.data[i + 1] && first.data[i + 2] == 1 &&
            (first.hevc ? ((first.data[i + 3] >> 1) & 63) < 32 : (first.data[i + 3] & 31) == 5)) { headEnd = i && !first.data[i - 1] ? i - 1 : i; break; }
    MFCreateMediaType(&v);
    v->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    v->SetGUID(MF_MT_SUBTYPE, first.hevc ? MFVideoFormat_HEVC : MFVideoFormat_H264);
    v->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    v->SetUINT32(MF_MT_AVG_BITRATE, 40000000);
    MFSetAttributeSize(v.Get(), MF_MT_FRAME_SIZE, first.width, first.height);
    MFSetAttributeRatio(v.Get(), MF_MT_FRAME_RATE, 60, 1);
    MFSetAttributeRatio(v.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    if (headEnd) v->SetBlob(MF_MT_MPEG_SEQUENCE_HEADER, first.data.data(), (UINT32)headEnd);
    hr = w->AddStream(v.Get(), &vi);
    if (SUCCEEDED(hr)) hr = w->SetInputMediaType(vi, v.Get(), nullptr);

    bool sound = false;
    for (int16_t x : cut.audio) if (x) { sound = true; break; }
    if (SUCCEEDED(hr) && sound) {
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
        hr = w->AddStream(aOut.Get(), &ai);
        if (SUCCEEDED(hr)) hr = w->SetInputMediaType(ai, aIn.Get(), nullptr);
    }
    if (SUCCEEDED(hr)) hr = w->BeginWriting();
    size_t a = 0;
    for (size_t i = 0; SUCCEEDED(hr) && i < cut.video.size(); i++) {
        const Packet& p = *cut.video[i];
        int64_t next = i + 1 < cut.video.size() ? cut.video[i + 1]->pts : p.pts + 16667;
        auto s = Sample(p.data.data(), p.data.size(), (p.pts - base) * 10, (next - p.pts) * 10);
        if (p.key) s->SetUINT32(MFSampleExtension_CleanPoint, TRUE);
        hr = w->WriteSample(vi, s.Get());
        // keep both streams interleaved
        for (; sound && SUCCEEDED(hr) && a < cut.audio.size() && int64_t(a / 2) * 1000 / 48 + (cut.from - base) <= next - base;) {
            size_t n = std::min<size_t>(2048, cut.audio.size() - a);
            hr = w->WriteSample(ai, Sample(&cut.audio[a], n * 2, (int64_t(a / 2) * 1000 / 48 + (cut.from - base)) * 10, int64_t(n / 2) * 10000 / 48).Get());
            a += n;
        }
    }
    if (SUCCEEDED(hr)) hr = w->Finalize();
    if (FAILED(hr)) { Log("clip failed: %08x", hr); w.Reset(); DeleteFileW(path.c_str()); return L""; }
    Log("clip saved: %s", Narrow(path).c_str());
    return path;
}
