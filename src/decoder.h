// H.264 hardware decoding through Media Foundation, tuned for one frame in, one frame out.
#pragma once
#include "common.h"
#include <d3d11_4.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mftransform.h>

struct YuvInfo { bool bt709 = true, fullRange = false; int width = 0, height = 0; };   // visible size

class Decoder {
public:
    using Output = std::function<void(ID3D11Texture2D* nv12, UINT slice, const YuvInfo&, int64_t pts)>;
    bool Open(ID3D11Device* device, int width, int height);
    void Close();
    bool IsOpen(int w, int h) const { return mft && w == width && h == height; }
    bool Decode(const Packet& p, const Output& out);

private:
    bool PickOutput();
    ComPtr<IMFTransform> mft;
    ComPtr<IMFDXGIDeviceManager> manager;
    YuvInfo info;
    int width = 0, height = 0;
};
