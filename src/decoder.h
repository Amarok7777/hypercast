// H.264 and H.265 decoding through Media Foundation, tuned for one frame in, one frame out.
// Uses the graphics card when the driver allows it, otherwise the processor.
#pragma once
#include "common.h"
#include <d3d11_4.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mftransform.h>

struct YuvInfo { bool bt709 = true, fullRange = false; int width = 0, height = 0; };   // visible size

// A decoded picture: either a GPU texture (slice of an array) or NV12 in main memory.
struct Picture {
    ID3D11Texture2D* tex = nullptr;
    UINT slice = 0;
    const uint8_t* mem = nullptr;
    int pitch = 0, memHeight = 0;     // rows of the luma plane in memory (the colour plane follows)
    YuvInfo info;
    int64_t pts = 0;
};

class Decoder {
public:
    using Output = std::function<void(const Picture&)>;
    bool Open(ID3D11Device* device, int width, int height, bool hevc);
    void Close();
    bool IsOpen(int w, int h, bool hevc) const { return mft && w == width && h == height && hevc == isHevc; }
    bool Decode(const Packet& p, const Output& out);
    bool OnGpu() const { return gpu; }
    static bool HevcAvailable();

private:
    bool PickOutput();
    ComPtr<IMFTransform> mft;
    ComPtr<IMFDXGIDeviceManager> manager;
    YuvInfo info;
    int width = 0, height = 0;
    bool isHevc = false, gpu = false, ownSamples = false;
    DWORD sampleSize = 0;
};
