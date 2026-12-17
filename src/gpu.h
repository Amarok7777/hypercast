// Thin helpers around Direct3D 11.
#pragma once
#include "common.h"
#include <d3d11_4.h>
#include <dxgi1_6.h>

struct Tex {
    ComPtr<ID3D11Texture2D> t;
    ComPtr<ID3D11ShaderResourceView> srv;
    ComPtr<ID3D11UnorderedAccessView> uav;
    int w = 0, h = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
};

class Gpu {
public:
    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    string name;

    bool Init();
    // Creates the texture, or recreates it when size or format changed. Returns true if it is new.
    bool Ensure(Tex& t, int w, int h, DXGI_FORMAT f, bool writable = true);
    ID3D11ComputeShader* Cs(const string& name);
    ComPtr<ID3D11VertexShader> Vs(const string& name);
    ComPtr<ID3D11PixelShader> Ps(const string& name);
    ID3D11Buffer* Constants(const void* data, size_t size);
    // Runs a compute shader over w x h items.
    void Run(const string& cs, const void* cb, size_t cbSize, std::initializer_list<ID3D11ShaderResourceView*> in,
             std::initializer_list<ID3D11UnorderedAccessView*> out, int w, int h, int group = 8);
    // Copies a texture back to main memory (slow, for tests and screenshots).
    bool Read(ID3D11Texture2D* t, std::vector<uint8_t>& rgba, int& w, int& h);

    void TimerBegin();
    void TimerEnd();
    float GpuMs() const { return gpuMs; }

private:
    std::map<string, ComPtr<ID3D11ComputeShader>> shaders;
    ComPtr<ID3D11Buffer> cbuf;
    ComPtr<ID3D11SamplerState> linear;
    struct Query { ComPtr<ID3D11Query> disjoint, a, b; bool pending = false; } q[6];
    int qi = 0;
    float gpuMs = 0;
};
