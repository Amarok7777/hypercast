// Records the finished stage (what OBS sees) to an MP4, encoded on the graphics card.
#pragma once
#include "common.h"
#include <d3d11_4.h>
#include <mfidl.h>
#include <mfreadwrite.h>

class Recorder {
public:
    bool Start(ID3D11Device* device, int w, int h, const wstring& path);
    void Frame(ID3D11DeviceContext* ctx, ID3D11Texture2D* backBuffer);   // engine thread
    void Sound(const int16_t* pcm, int frames);                           // any thread
    wstring Stop();                                                        // returns the file
    bool On() const { return on; }
    int Width() const { return width; }
    int Height() const { return height; }
    double Seconds() const { return on ? (NowMs() - started) / 1000 : 0; }

private:
    std::mutex lock;
    ComPtr<IMFSinkWriter> writer;
    ComPtr<IMFDXGIDeviceManager> manager;
    ComPtr<ID3D11Texture2D> pool[8];
    int next = 0, width = 0, height = 0;
    DWORD video = 0, audio = 0;
    double started = 0;
    int64_t soundFrames = 0;
    std::atomic<bool> on{false};
    wstring file;
};
