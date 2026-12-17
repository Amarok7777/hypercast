// Shared helpers and settings for Hypercast.
#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using Microsoft::WRL::ComPtr;
using std::string;
using std::wstring;

#define APP_NAME L"Hypercast"
#ifndef APP_VERSION
#define APP_VERSION "1.1.0"
#endif
#define WIDE_(x) L##x
#define WIDE(x) WIDE_(x)
#define APP_VERSION_W WIDE(APP_VERSION)
#ifndef UPDATE_REPO
#define UPDATE_REPO ""        // "owner/name" on GitHub; empty = no update check
#endif

// --- time, log, text ---------------------------------------------------------
double NowMs();                       // high resolution, monotonic
void Log(const char* fmt, ...);       // goes to %LOCALAPPDATA%\Hypercast\log.txt
wstring Widen(const string& s);
string Narrow(const wstring& s);
string Format(const char* fmt, ...);
string JsonText(const string& s);     // quoted and escaped
wstring ExeDir();
wstring DataDir();                    // %LOCALAPPDATA%\Hypercast
wstring ClipsDir();                   // Videos\Hypercast
std::vector<string> Split(const string& s, char sep);
string Trim(const string& s);
// Secrets in the settings file are encrypted for the current Windows user (DPAPI).
string ProtectSecret(const string& plain);
string UnprotectSecret(const string& stored);

// --- processes ---------------------------------------------------------------
// Runs a program hidden and returns everything it printed.
string RunHidden(const wstring& cmd, int timeoutMs, int* exitCode = nullptr);

// A hidden program that keeps running and whose output is read as a stream.
struct PipeProcess {
    HANDLE process = nullptr, out = nullptr, in = nullptr;
    bool Start(const wstring& cmd, bool input = false);
    int Read(void* buf, int size);    // blocks; <= 0 when the program ended
    bool Write(const string& text);   // only if started with input
    void Stop();
    ~PipeProcess() { Stop(); }
};

// --- settings ----------------------------------------------------------------
// X(type, name, default). The same names are used in the settings file and the control panel.
#define SETTINGS(X)                                                                         \
    /* phone */                                                                             \
    X(int, phoneRes, 0)        /* longest side in pixels, 0 = native */                      \
    X(int, bitrate, 40)        /* Mbit/s */                                                  \
    X(int, phoneFps, 60)                                                                    \
    X(int, codec, 0)           /* 0 H.264, 1 H.265 */                                         \
    X(bool, audio, true)                                                                    \
    X(int, audioBuffer, 40)    /* ms */                                                      \
    X(float, volume, 1.0f)                                                                  \
    X(bool, control, true)                                                                  \
    /* picture */                                                                           \
    X(int, upscaler, 1)        /* 0 plain, 1 FSR, 2 AI fast, 3 AI balanced, 4 AI best */      \
    X(float, sharpness, 0.35f)                                                              \
    X(int, frameGen, 0)        /* 0 off, 1 smooth, 2 instant */                              \
    X(int, targetFps, 60)                                                                   \
    X(float, vibrance, 0.0f)                                                                \
    X(float, contrast, 0.0f)                                                                \
    X(float, brightness, 0.0f)                                                              \
    X(int, filter, 0)          /* 0 none, 1 CRT, 2 handheld, 3 VHS, 4 comic, 5 ASCII, 6 thermal */ \
    /* stage */                                                                             \
    X(int, canvas, 1)          /* 0 phone shape, 1 1440p, 2 1080p, 3 4K, 4 vertical 1080, 5 vertical 1440 */ \
    X(int, backdrop, 1)        /* 0 black, 1 blur, 2 aurora, 3 transparent, 4 colour, 5 synthwave */ \
    X(int, backdropColor, 0x00ff00)                                                         \
    X(int, frame, 0)           /* 0 none, 1 rounded, 2 phone, 3 3D phone */                  \
    X(float, zoom, 1.0f)                                                                    \
    X(float, glow, 0.0f)                                                                    \
    X(int, touchFx, 0)         /* 0 off, 1 ripples, 2 comets, 3 sparks */                    \
    X(bool, heatmap, false)                                                                 \
    X(bool, hud, false)                                                                     \
    /* privacy */                                                                           \
    X(bool, shieldAuto, false) /* hide when keyboard, lock screen or notification shade is open */ \
    X(bool, dnd, false)                                                                     \
    X(bool, noBanners, true)   /* pop-up notification banners off while connected */          \
    X(int, safeDelay, 0)       /* ms the picture waits, so the shield is always in time */     \
    X(string, bannersBefore, "") /* the phone's banner setting before Hypercast changed it */  \
    /* replay */                                                                            \
    X(int, clipSeconds, 30)                                                                 \
    X(int, replaySeconds, 6)                                                                \
    X(float, replaySpeed, 0.35f)                                                            \
    X(bool, replayPip, true)                                                                \
    X(bool, autoClip, false)                                                                \
    /* chat */                                                                              \
    X(string, chatChannel, "")                                                              \
    X(int, chatMode, 0)        /* 0 first come, 1 vote */                                    \
    X(int, chatSeconds, 4)                                                                  \
    X(bool, chatSwipe, true)                                                                \
    /* window */                                                                            \
    X(bool, onTop, false)                                                                   \
    X(string, lang, "")                                                                     \
    /* automatic and connections */                                                         \
    X(bool, autoPerf, true)    /* lighter settings when the graphics card can't keep up */   \
    X(bool, gamepad, true)     /* pass Xbox-style controllers to the phone */                \
    X(bool, vcam, false)       /* feed OBS's virtual camera */                               \
    X(int, vcamSize, 0)        /* 0 1920x1080, 1 1280x720, 2 1080x1920 */                     \
    X(string, phoneSerial, "") /* the phone to use when several are connected */             \
    X(int, chatWho, 0)         /* 0 everyone, 1 subscribers and up, 2 moderators and VIPs */   \
    X(int, chatCooldown, 3)    /* seconds between two commands of one viewer */              \
    X(string, obsReplayScene, "")                                                           \
    X(string, obsPassword, "")                                                              \
    X(string, dockToken, "")                                                                \
    X(string, wifiAddr, "")    /* last wireless address, reconnected on start */             \
    X(bool, updateCheck, true)                                                              \
    X(bool, winNotify, true)   /* Windows notifications while the panel is in the background */ \
    X(bool, welcomed, false)   /* the welcome page was seen */                                \
    X(string, panelPos, "")    /* left,top,right,bottom,maximised */                          \
    X(string, outputPos, "")                                                                \
    X(int, keyHide, 1656)      /* modifiers << 8 | virtual key; 0 = off. Ctrl+Shift+F9 */      \
    X(int, keyClip, 1657)                                                                   \
    X(int, keyReplay, 1658)                                                                 \
    X(int, keyShot, 1655)                                                                   \
    X(int, keyRecord, 1654)                                                                 \
    X(int, keyFull, 1653)      /* Ctrl+Shift+F6 */                                           \
    X(int, cursor, 1)          /* over the output window: 0 Windows arrow, 1 touch circle, 2 none */ \
    X(int, fullMonitor, 0)     /* fullscreen on: 0 the window's screen, n the n-th screen */ \
    X(int, align, 0)           /* the phone on the canvas: 0 middle, 1 top, 2 bottom */

struct Settings {
#define X(type, name, def) type name = def;
    SETTINGS(X)
#undef X
    bool Set(const string& key, const string& value);
    string Get(const string& key) const;
    string ToJson() const;
    void Load();
    void Save() const;
};

// Thread-safe access: take a copy, use the copy.
Settings GetSettings();
string UiLanguage();                         // the chosen language, or Windows' when none is chosen: de en es fr pt tr
bool SetSetting(const string& key, const string& value);
void ReplaceSettings(const Settings& s);

// --- live values shared between threads ---------------------------------------
struct Packet {
    std::vector<uint8_t> data;
    int64_t pts = 0;        // microseconds, phone clock
    bool key = false;
    double arrived = 0;     // NowMs
    int width = 0, height = 0;
    bool hevc = false;
};

struct Shared {
    // sound analysis, 0..1
    std::atomic<float> level{0}, bass{0};
    std::atomic<bool> muted{false};
    // phone status
    std::atomic<int> battery{-1}, batteryTemp{-1};       // percent, tenths of a degree
    std::atomic<bool> keyboardOpen{false}, locked{false}, shadeOpen{false};
    std::atomic<int> rotation{0};                         // 0..3
    // privacy
    std::atomic<bool> panic{false};
    // sound has to wait as long as the picture does
    std::atomic<float> videoDelayMs{0};
    // phone clock (milliseconds) minus PC clock (NowMs); NaN while unknown
    std::atomic<double> clockOffset{NAN};
    // test mode: pretends the graphics card is this many times slower
    std::atomic<float> slowGpu{1};
    std::atomic<bool> softDecode{false};   // test mode: decode on the processor
    std::atomic<double> loudAt{0};          // last sudden loud moment in the phone's sound
    std::atomic<float> updateProgress{-1};  // 0..1 while an update downloads
    // frame generation parameters; test mode can change them with --tune name=value
    // tuned on recorded Pokémon footage: smoother motion fields and a firmer choice between candidates (+1.5 dB on moving frames)
    struct { float lambda = 0.007f, zeroBonus = 0.0015f, k = 20, cutAt = 0.075f, damp = 1, still = 0.004f; } tune;
};
extern Shared g;
