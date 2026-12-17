#include "decoder.h"
#include <codecapi.h>
#include <strmif.h>
#include <mferror.h>
#include <wmcodecdsp.h>

// The H.265 decoder comes from Windows' HEVC extension, so it is looked up instead of named.
static ComPtr<IMFTransform> FindDecoder(const GUID& subtype) {
    MFT_REGISTER_TYPE_INFO in{MFMediaType_Video, subtype};
    IMFActivate** acts = nullptr;
    UINT32 n = 0;
    ComPtr<IMFTransform> t;
    if (SUCCEEDED(MFTEnumEx(MFT_CATEGORY_VIDEO_DECODER, MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_LOCALMFT | MFT_ENUM_FLAG_SORTANDFILTER, &in, nullptr, &acts, &n))) {
        for (UINT32 i = 0; i < n; i++) {
            if (!t) acts[i]->ActivateObject(IID_PPV_ARGS(&t));
            acts[i]->Release();
        }
        CoTaskMemFree(acts);
    }
    return t;
}

bool Decoder::HevcAvailable() {
    static const bool yes = [] { return FindDecoder(MFVideoFormat_HEVC) != nullptr; }();
    return yes;
}

bool Decoder::Open(ID3D11Device* device, int w, int h, bool hevc) {
    Close();
    HRESULT hr = S_OK;
    if (hevc) mft = FindDecoder(MFVideoFormat_HEVC);
    else hr = CoCreateInstance(CLSID_CMSH264DecoderMFT, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&mft));
    if (!mft) { Log("no %s decoder: %08x", hevc ? "H.265" : "H.264", hr); return false; }
    ComPtr<IMFAttributes> attr;
    mft->GetAttributes(&attr);
    if (attr) attr->SetUINT32(MF_LOW_LATENCY, TRUE);
    ComPtr<ICodecAPI> api;
    if (SUCCEEDED(mft.As(&api))) {
        VARIANT v;
        v.vt = VT_UI4;
        v.ulVal = 1;
        api->SetValue(&CODECAPI_AVLowLatencyMode, &v);
        api->SetValue(&CODECAPI_AVDecVideoAcceleration_H264, &v);
    }
    // The graphics card first; some drivers and virtual machines refuse, then the processor decodes.
    UINT32 aware = 0;
    if (!g.softDecode && attr) attr->GetUINT32(MF_SA_D3D11_AWARE, &aware);
    UINT token = 0;
    if (aware && SUCCEEDED(MFCreateDXGIDeviceManager(&token, &manager)) && SUCCEEDED(manager->ResetDevice(device, token)) &&
        SUCCEEDED(mft->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, (ULONG_PTR)manager.Get())))
        gpu = true;
    else { manager.Reset(); gpu = false; }

    ComPtr<IMFMediaType> in;
    MFCreateMediaType(&in);
    in->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    in->SetGUID(MF_MT_SUBTYPE, hevc ? MFVideoFormat_HEVC : MFVideoFormat_H264);
    in->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    MFSetAttributeSize(in.Get(), MF_MT_FRAME_SIZE, w, h);
    hr = mft->SetInputType(0, in.Get(), 0);
    if (FAILED(hr) || !PickOutput()) { Log("decoder setup failed: %08x", hr); Close(); return false; }
    mft->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    mft->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
    width = w;
    height = h;
    isHevc = hevc;
    Log("decoding %s %dx%d on the %s", hevc ? "H.265" : "H.264", w, h, gpu ? "graphics card" : "processor");
    return true;
}

void Decoder::Close() {
    if (mft && gpu) mft->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, 0);
    mft.Reset();
    manager.Reset();
    width = height = 0;
    gpu = false;
}

bool Decoder::PickOutput() {
    for (DWORD i = 0;; i++) {
        ComPtr<IMFMediaType> t;
        if (FAILED(mft->GetOutputAvailableType(0, i, &t))) return false;
        GUID sub{};
        t->GetGUID(MF_MT_SUBTYPE, &sub);
        if (sub != MFVideoFormat_NV12) continue;
        if (FAILED(mft->SetOutputType(0, t.Get(), 0))) return false;
        UINT32 w = 0, h = 0, matrix = 0, range = 0;
        MFGetAttributeSize(t.Get(), MF_MT_FRAME_SIZE, &w, &h);
        MFVideoArea area{};
        if (SUCCEEDED(t->GetBlob(MF_MT_MINIMUM_DISPLAY_APERTURE, (UINT8*)&area, sizeof area, nullptr)) && area.Area.cx > 0) {
            w = area.Area.cx;
            h = area.Area.cy;
        }
        t->GetUINT32(MF_MT_YUV_MATRIX, &matrix);
        t->GetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, &range);
        // Phones that say nothing about colours use BT.709 for pictures this large.
        info = {matrix != MFVideoTransferMatrix_BT601, range == MFNominalRange_0_255, (int)w, (int)h};
        MFT_OUTPUT_STREAM_INFO si{};
        mft->GetOutputStreamInfo(0, &si);
        ownSamples = !(si.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES));
        sampleSize = si.cbSize;
        return true;
    }
}

bool Decoder::Decode(const Packet& p, const Output& out) {
    if (!mft) return false;
    ComPtr<IMFMediaBuffer> buf;
    ComPtr<IMFSample> sample;
    BYTE* mem = nullptr;
    if (FAILED(MFCreateMemoryBuffer((DWORD)p.data.size(), &buf)) || FAILED(buf->Lock(&mem, nullptr, nullptr))) return false;
    memcpy(mem, p.data.data(), p.data.size());
    buf->Unlock();
    buf->SetCurrentLength((DWORD)p.data.size());
    MFCreateSample(&sample);
    sample->AddBuffer(buf.Get());
    sample->SetSampleTime(p.pts * 10);

    bool fed = false;
    for (int guard = 0; guard < 32; guard++) {
        if (!fed) {
            HRESULT hr = mft->ProcessInput(0, sample.Get(), 0);
            if (SUCCEEDED(hr)) fed = true;
            else if (hr != MF_E_NOTACCEPTING) { Log("decoder input error %08x", hr); return false; }
        }
        MFT_OUTPUT_DATA_BUFFER o{};
        ComPtr<IMFSample> mine;
        if (ownSamples) {                    // the processor path needs a sample from us
            ComPtr<IMFMediaBuffer> b;
            MFCreateMemoryBuffer(std::max<DWORD>(sampleSize, DWORD(width * height * 3 / 2)), &b);
            MFCreateSample(&mine);
            mine->AddBuffer(b.Get());
            o.pSample = mine.Get();
        }
        DWORD status = 0;
        HRESULT hr = mft->ProcessOutput(0, 1, &o, &status);
        ComPtr<IMFSample> got;
        if (ownSamples) got = mine;
        else got.Attach(o.pSample);
        if (o.pEvents) o.pEvents->Release();
        if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) { if (fed) return true; continue; }
        if (hr == MF_E_TRANSFORM_STREAM_CHANGE) { if (!PickOutput()) return false; continue; }
        if (FAILED(hr)) { Log("decoder output error %08x", hr); return false; }
        if (!got) continue;
        ComPtr<IMFMediaBuffer> b;
        LONGLONG time = 0;
        got->GetSampleTime(&time);
        if (FAILED(got->GetBufferByIndex(0, &b))) continue;
        Picture pic;
        pic.info = info;
        pic.pts = time / 10;
        ComPtr<IMFDXGIBuffer> dxgi;
        ComPtr<ID3D11Texture2D> tex;
        if (SUCCEEDED(b.As(&dxgi)) && SUCCEEDED(dxgi->GetResource(IID_PPV_ARGS(&tex)))) {
            dxgi->GetSubresourceIndex(&pic.slice);
            pic.tex = tex.Get();
            out(pic);
            continue;
        }
        // NV12 in main memory: luma rows, then the interleaved colour rows.
        ComPtr<IMF2DBuffer> two;
        BYTE* data = nullptr;
        LONG pitch = 0;
        DWORD len = 0;
        if (SUCCEEDED(b.As(&two)) && SUCCEEDED(two->Lock2D(&data, &pitch))) {
            pic.mem = data;
            pic.pitch = pitch;
            pic.memHeight = (height + 15) & ~15;
            out(pic);
            two->Unlock2D();
        } else if (SUCCEEDED(b->Lock(&data, nullptr, &len))) {
            pic.mem = data;
            pic.pitch = width;
            pic.memHeight = int(len / width * 2 / 3);
            out(pic);
            b->Unlock();
        }
    }
    return true;
}
