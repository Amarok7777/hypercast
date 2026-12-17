// The picture engine: decode, generate frames, upscale, compose the stage, present.
#pragma once
#include "common.h"
#include "audio.h"
#include "decoder.h"
#include "gpu.h"
#include "phone.h"
#include "replay.h"
#include "recorder.h"
#include <d2d1_1.h>
#include <dwrite.h>

struct EngineStats {
    int videoW = 0, videoH = 0, canvasW = 0, canvasH = 0, multiplier = 1;
    float sourceFps = 0, outputFps = 0, delayMs = 0, decodeMs = 0, gpuMs = 0, mbit = 0, totalMs = 0;
    string reduced;              // what the automatic performance mode turned down, comma separated
    bool replaying = false, hidden = false;
    string vcam;                 // "", "on" or "busy" (OBS's own virtual camera is running)
    string gpu;
};

// What the chat game draws on the stage.
struct ChatView {
    bool on = false;
    int columns = 0, rows = 0;
    string status;
    std::vector<std::pair<string, int>> votes;
};

class Engine {
public:
    explicit Engine(AudioOut& a) : audio(a) {}
    bool Start(HWND output);
    void Stop();

    void PushVideo(Packet&& p);
    void PushAudio(int64_t pts, const int16_t* pcm, int frames);
    void SetTouches(const std::vector<TouchPoint>& t);
    void PointerTouch(float x, float y, bool down);   // a mouse touch, 0..1 of the picture as shown
    void PhoneGone();

    void PlayReplay();                                   // starts or stops an instant replay
    void SaveClip(std::function<void(wstring)> done);    // runs in the background
    void SaveShot(const wstring& path);
    void ToggleRecording(std::function<void(wstring)> done);   // starts or ends a stage recording
    double RecordingSeconds() const { return recorder.Seconds(); }
    double BufferMB() { return buffer.Bytes() / 1048576.0; }
    void SetChat(const ChatView& v);
    EngineStats Stats();
    // Point on the canvas (0..1) to video pixels; false when it is beside the phone.
    bool CanvasToVideo(float x, float y, int& vx, int& vy, int& vw, int& vh);
    int CanvasW() const { return canvasW; }
    int CanvasH() const { return canvasH; }
    std::function<void()> onCanvasSize;
    std::function<void(bool)> onReplay;                  // replay started (true) or ended (false); engine thread

    // Frame generation quality test on a recorded clip; returns a report.
    string Bench(const std::vector<std::shared_ptr<Packet>>& clip);

private:
    struct Frame { Tex rgb, luma[5]; int64_t pts = 0; double arrived = 0; bool pyramid = false; };
    struct Due { double at; float t; };                  // t = 1: the real frame, < 1 between, > 1 ahead
    struct Particle { float x, y, size, kind, r, g, b, a, dx, dy, pad0, pad1; };
    struct Live { Particle p; float vx, vy, life, span, grow; };
    struct View {                                        // how the phone sits on the canvas
        float canvasW = 1, canvasH = 1, phoneW = 1, phoneH = 1, cx = 0, cy = 0, dist = 1, rot[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
        int videoW = 0, videoH = 0;
        bool deep = false;
    };
    static constexpr int SOFT = 96, HEATN = 96, MAX_PARTICLES = 2048;

    void Loop();
    void ApplyPerf(Settings& s);
    void WatchPerf(double now);
    void Convert(Frame& f, const Picture& pic, bool pyramid);
    void NewFrame(const Picture& pic, double arrived, double speed);
    void Motion(Frame& a, Frame& b);
    ID3D11ShaderResourceView* Generate(Frame& a, Frame& b, float t);
    void Scale(ID3D11ShaderResourceView* src, int sw, int sh, int dw, int dh);
    void UpdateSoft(Frame& f);
    void Layout();
    void Render(float t, bool newPicture);
    void Touches(double now, float dt);
    void DrawOverlay();
    void InitStage();
    void SaveShots();
    void BeginReplay();
    void FeedReplay(double now);
    void EndReplay();
    bool EnsureSwapChain(int w, int h);
    void VcamFrame();
    void VcamClose();
    float ToCanvas(float u, float v, float& x, float& y) const;   // returns the size factor

    AudioOut& audio;
    Gpu gpu;
    HWND hwnd = nullptr;
    std::thread thread;
    std::atomic<bool> running{false};
    HANDLE wake = nullptr, timer = nullptr;

    // input
    std::mutex inLock;
    std::vector<std::shared_ptr<Packet>> incoming;
    std::deque<std::shared_ptr<Packet>> waiting;          // held back by the safety delay
    double hideUntil = 0;
    bool gone = false;
    struct TouchEvent { double at; std::vector<TouchPoint> points; bool pointer = false; };
    std::deque<TouchEvent> touchQueue;
    ChatView chat;
    std::vector<wstring> shots;
    ReplayBuffer buffer;

    // pictures
    Decoder decoder, replayDecoder;
    Frame frames[2], live;
    int cur = 0;
    bool havePair = false, motionReady = false, pictureNew = false;
    Tex nv12, field[5], fieldClean, stat, between, scaled, easu, net[11], net2x, soft[3], heatTex;
    ComPtr<ID3D11ShaderResourceView> nv12Colour;
    Tex memLuma, memColour;               // pictures the processor decoded, uploaded
    int usedUpscaler = -1;
    float usedSharpness = -1;
    std::vector<Due> due;
    float shownT = 1;
    std::deque<double> intervals;
    double clockOffset = 1e18, jitter = 0;

    // replay
    ReplayCut cut;
    size_t cutAt = 0;
    double replayStart = 0, replayEnd = 0, replaySpeedNow = 1;
    std::atomic<bool> replaying{false}, replayToggle{false};

    // stage
    ComPtr<IDXGISwapChain1> swap;
    ComPtr<ID3D11RenderTargetView> target;
    std::atomic<int> canvasW{0}, canvasH{0};
    bool tearing = false;
    ComPtr<ID3D11VertexShader> fullVs, touchVs;
    ComPtr<ID3D11PixelShader> stagePs, touchPs;
    ComPtr<ID3D11BlendState> addBlend;
    ComPtr<ID3D11RasterizerState> noCull;
    ComPtr<ID3D11Buffer> particleBuf;
    ComPtr<ID3D11ShaderResourceView> particleSrv;
    View view;
    std::mutex viewLock;
    float yaw = 0, pitch = 0, roll = 0, vYaw = 0, vPitch = 0, hide = 0, beat = 0, bass = 0;
    Settings set;

    // touch effects
    std::vector<Live> particles;
    std::map<int, std::pair<float, float>> fingers;      // in display orientation, 0..1
    std::map<int, std::pair<float, float>> fingerSet[2]; // the same, from the phone's panel and from the mouse
    std::vector<float> heat = std::vector<float>(HEATN * HEATN);
    float heatMax = 1;
    bool heatUsed = false;

    // overlay
    Tex overlay;
    ComPtr<ID2D1DeviceContext> d2d;
    ComPtr<ID2D1Bitmap1> overlayTarget;
    ComPtr<IDWriteFactory> dwrite;
    string overlayKey;
    bool overlayOn = false, wasHidden = false;

    std::atomic<bool> idle{true};                         // no picture yet, or the phone went away

    // stage recording
    Recorder recorder;
    std::atomic<bool> recordToggle{false};
    std::function<void(wstring)> recordDone;

    // virtual camera
    HANDLE vcamMap = nullptr;
    uint8_t* vcamMem = nullptr;
    Tex vcamTex;
    ComPtr<ID3D11Texture2D> vcamStage[3];
    ComPtr<ID3D11ShaderResourceView> backSrv;
    ID3D11Texture2D* backFor = nullptr;
    uint64_t vcamCount = 0;
    double vcamRetry = 0;
    int vcamW = 0, vcamH = 0;

    // automatic performance
    int perfLevel = 0;
    double overSince = 0, underSince = 0;

    // numbers
    std::mutex statLock;
    EngineStats stats;
    double lastPresent = 0, statFrom = 0, lastTick = 0;
    int presents = 0;
    size_t statBytes = 0;
};
