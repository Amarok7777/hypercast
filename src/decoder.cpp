#include "decoder.h"
#include <codecapi.h>
#include <strmif.h>
#include <mferror.h>
#include <wmcodecdsp.h>

bool Decoder::Open(ID3D11Device* device, int w, int h) {
    Close();
    UINT token = 0;
    if (FAILED(MFCreateDXGIDeviceManager(&token, &manager)) || FAILED(manager->ResetDevice(device, token))) return false;
    HRESULT hr = CoCreateInstance(CLSID_CMSH264DecoderMFT, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&mft));
    if (FAILED(hr)) { Log("no H.264 decoder: %08x", hr); return false; }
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
    hr = mft->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, (ULONG_PTR)manager.Get());
    if (FAILED(hr)) { Log("decoder does not accept the GPU: %08x", hr); Close(); return false; }

    ComPtr<IMFMediaType> in;
    MFCreateMediaType(&in);
    in->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    in->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
    in->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    MFSetAttributeSize(in.Get(), MF_MT_FRAME_SIZE, w, h);
    hr = mft->SetInputType(0, in.Get(), 0);
    if (FAILED(hr) || !PickOutput()) { Log("decoder setup failed: %08x", hr); Close(); return false; }
    mft->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    mft->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
    width = w;
    height = h;
    return true;
}

void Decoder::Close() {
    if (mft) mft->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, 0);
    mft.Reset();
    manager.Reset();
    width = height = 0;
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
        DWORD status = 0;
        HRESULT hr = mft->ProcessOutput(0, 1, &o, &status);
        ComPtr<IMFSample> got;
        got.Attach(o.pSample);
        if (o.pEvents) o.pEvents->Release();
        if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) { if (fed) return true; continue; }
        if (hr == MF_E_TRANSFORM_STREAM_CHANGE) { if (!PickOutput()) return false; continue; }
        if (FAILED(hr)) { Log("decoder output error %08x", hr); return false; }
        ComPtr<IMFMediaBuffer> b;
        ComPtr<IMFDXGIBuffer> dxgi;
        ComPtr<ID3D11Texture2D> tex;
        UINT slice = 0;
        LONGLONG time = 0;
        if (got && SUCCEEDED(got->GetBufferByIndex(0, &b)) && SUCCEEDED(b.As(&dxgi)) && SUCCEEDED(dxgi->GetResource(IID_PPV_ARGS(&tex)))) {
            dxgi->GetSubresourceIndex(&slice);
            got->GetSampleTime(&time);
            out(tex.Get(), slice, info, time / 10);
        }
    }
    return true;
}
