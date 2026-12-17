// Hypercast: the windows, the control panel, hotkeys and the wiring between the parts.
#include "common.h"
#include "chat.h"
#include "gamepad.h"
#include "net.h"
#include <WebView2.h>
#include <bcrypt.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <fstream>
#include <knownfolders.h>
#include <mfapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <windowsx.h>
#include <wrl.h>
using Microsoft::WRL::Callback;

static AudioOut audio;
static Engine engine(audio);
static Phone phone;
static ChatPlays chat(phone, engine);
static Gamepads gamepads;
static DockServer dock;
static HWND outWnd, canvasWnd, panelWnd;
static ComPtr<ICoreWebView2Controller> webCtl;
static ComPtr<ICoreWebView2> web;
static bool fullscreen, hotkeysOk, pressed, navigated;
static WINDOWPLACEMENT placement{sizeof placement};
static std::mutex toastLock, extraLock;
static string toastText, toastFile, obsScenes = "[]";
static int toastId;
static double saveAt, lastAutoClip, loudSince;
static wstring panelScript;                  // test mode: runs in the panel once it has loaded
static UpdateInfo update;
static std::atomic<bool> updateReady{false}, busy{false};
static const UINT WM_CANVAS = WM_APP + 1, WM_REMOTE = WM_APP + 2;
enum { HK_HIDE = 1, HK_CLIP, HK_REPLAY, HK_SHOT };

// --- small helpers ------------------------------------------------------------------------------
static void Toast(const string& text, const wstring& file = L"") {
    std::lock_guard l(toastLock);
    toastText = text;
    toastFile = Narrow(file);
    toastId++;
}

static wstring Stamp(const wchar_t* ext) {
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t s[96];
    swprintf_s(s, L"\\Hypercast %04d-%02d-%02d %02d-%02d-%02d.%s", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, ext);
    return ClipsDir() + s;
}

// Runs slow work (network, adb) without freezing the windows.
static void Background(std::function<void()> f) {
    std::thread([f] { CoInitializeEx(nullptr, COINIT_MULTITHREADED); f(); CoUninitialize(); }).detach();
}

static void SaveClip() {
    Toast("clip-saving");
    engine.SaveClip([](wstring path) { Toast(path.empty() ? "clip-failed" : "clip-saved", path); });
}

static void ApplyOnTop() {
    SetWindowPos(outWnd, GetSettings().onTop ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

// --- profiles: some apps get their own picture settings ---------------------------------------
static const char* PROFILE_KEYS[] = {"upscaler", "sharpness", "frameGen", "targetFps", "vibrance", "contrast", "brightness", "filter", "canvas",
                                     "backdrop", "backdropColor", "frame", "zoom", "glow", "touchFx", "heatmap", "hud"};
static string profileApp, lastApp;
static Settings profileBase;                 // the settings as they were before the profile took over

static bool ProfileKey(const string& k) { for (auto* p : PROFILE_KEYS) if (k == p) return true; return false; }
static wstring ProfilePath(const string& app) {
    wstring safe;
    for (char c : app) safe += isalnum((unsigned char)c) || c == '.' || c == '_' ? wchar_t(c) : L'_';
    CreateDirectoryW((DataDir() + L"\\profiles").c_str(), nullptr);
    return DataDir() + L"\\profiles\\" + safe + L".txt";
}
static void SaveProfile(const string& app) {
    Settings s = GetSettings();
    std::ofstream f(ProfilePath(app), std::ios::trunc);
    for (auto* k : PROFILE_KEYS) f << k << " = " << s.Get(k) << "\n";
}
static bool LoadProfile(const string& app, std::vector<std::pair<string, string>>& out) {
    std::ifstream f(ProfilePath(app));
    for (string line; std::getline(f, line);) {
        size_t eq = line.find('=');
        if (eq != string::npos && ProfileKey(Trim(line.substr(0, eq)))) out.push_back({Trim(line.substr(0, eq)), Trim(line.substr(eq + 1))});
    }
    return !out.empty();
}
static void RestoreBase() {
    for (auto* k : PROFILE_KEYS) SetSetting(k, profileBase.Get(k));
    profileApp.clear();
}
// The settings file always keeps the values without a profile.
static void SaveSettingsFile() {
    Settings s = GetSettings();
    if (!profileApp.empty()) for (auto* k : PROFILE_KEYS) s.Set(k, profileBase.Get(k));
    s.Save();
}
static void AppChanged(const string& app) {
    if (!profileApp.empty() && profileApp != app) RestoreBase();
    std::vector<std::pair<string, string>> values;
    if (app.empty() || profileApp == app || !LoadProfile(app, values)) return;
    profileBase = GetSettings();
    for (auto& [k, v] : values) SetSetting(k, v);
    profileApp = app;
    Log("profile for %s", app.c_str());
}

// --- windows ------------------------------------------------------------------------------------
// The picture keeps the canvas shape inside the output window; the rest stays black.
static void FitCanvas() {
    RECT r;
    GetClientRect(outWnd, &r);
    int w = r.right, h = r.bottom, cw = std::max(1, engine.CanvasW()), ch = std::max(1, engine.CanvasH());
    int fw = w, fh = MulDiv(w, ch, cw);
    if (fh > h) { fh = h; fw = MulDiv(h, cw, ch); }
    SetWindowPos(canvasWnd, nullptr, (w - fw) / 2, (h - fh) / 2, std::max(fw, 1), std::max(fh, 1), SWP_NOZORDER | SWP_NOACTIVATE);
}

static void ToggleFullscreen() {
    DWORD style = GetWindowLong(outWnd, GWL_STYLE);
    if (!fullscreen) {
        MONITORINFO m{sizeof m};
        GetWindowPlacement(outWnd, &placement);
        GetMonitorInfo(MonitorFromWindow(outWnd, MONITOR_DEFAULTTONEAREST), &m);
        SetWindowLong(outWnd, GWL_STYLE, style & ~WS_OVERLAPPEDWINDOW);
        SetWindowPos(outWnd, HWND_TOP, m.rcMonitor.left, m.rcMonitor.top, m.rcMonitor.right - m.rcMonitor.left, m.rcMonitor.bottom - m.rcMonitor.top, SWP_FRAMECHANGED);
    } else {
        SetWindowLong(outWnd, GWL_STYLE, style | WS_OVERLAPPEDWINDOW);
        SetWindowPlacement(outWnd, &placement);
        SetWindowPos(outWnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
    }
    fullscreen = !fullscreen;
    FitCanvas();
}

static void CopyText(const string& s) {
    wstring w = Widen(s);
    if (!OpenClipboard(panelWnd)) return;
    EmptyClipboard();
    HGLOBAL m = GlobalAlloc(GMEM_MOVEABLE, (w.size() + 1) * 2);
    memcpy(GlobalLock(m), w.c_str(), (w.size() + 1) * 2);
    GlobalUnlock(m);
    SetClipboardData(CF_UNICODETEXT, m);
    CloseClipboard();
}

// --- commands from the control panel or the OBS dock ----------------------------------------------
static void Command(const string& msg) {
    auto f = Split(msg, '\t');
    if (f.empty()) return;
    const string& c = f[0];
    if (c == "set" && f.size() >= 3) {
        if (f[1] == "dockToken" || !SetSetting(f[1], f[2])) return;
        if (!profileApp.empty() && ProfileKey(f[1])) SaveProfile(profileApp);
        else saveAt = NowMs() + 800;
        static const char* reconnect[] = {"phoneRes", "bitrate", "phoneFps", "audio", "control"};
        for (auto* k : reconnect) if (f[1] == k) phone.Restart();
        if (f[1] == "onTop") ApplyOnTop();
    } else if (c == "reset") {
        Settings def, old = GetSettings();
        def.lang = old.lang;                 // keep language, chat channel, OBS and dock details
        def.chatChannel = old.chatChannel;
        def.obsPassword = old.obsPassword;
        def.dockToken = old.dockToken;
        def.wifiAddr = old.wifiAddr;
        if (!profileApp.empty()) { DeleteFileW(ProfilePath(profileApp).c_str()); profileApp.clear(); }
        ReplaceSettings(def);
        saveAt = NowMs() + 200;
        phone.Restart();
    } else if (c == "profile") {
        string app = phone.FocusedApp();
        if (app.empty()) return;
        if (profileApp == app) { DeleteFileW(ProfilePath(app).c_str()); RestoreBase(); Toast("profile-off"); }
        else { profileBase = GetSettings(); SaveProfile(app); profileApp = app; Toast("profile-on"); }
        saveAt = NowMs() + 200;
    } else if (c == "clip") SaveClip();
    else if (c == "replay") engine.PlayReplay();
    else if (c == "shot") { wstring p = Stamp(L"png"); engine.SaveShot(p); Toast("shot-saved", p); }
    else if (c == "panic") g.panic = !g.panic;
    else if (c == "reconnect") phone.Restart();
    else if (c == "openclips") ShellExecuteW(nullptr, L"open", ClipsDir().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    else if (c == "showfile") {
        std::lock_guard l(toastLock);
        wstring arg = L"/select,\"" + Widen(toastFile) + L"\"";
        if (!toastFile.empty()) ShellExecuteW(nullptr, L"open", L"explorer.exe", arg.c_str(), nullptr, SW_SHOWNORMAL);
    } else if (c == "output") { ShowWindow(outWnd, IsIconic(outWnd) ? SW_RESTORE : SW_SHOW); SetForegroundWindow(outWnd); }
    else if (c == "fullscreen") ToggleFullscreen();
    else if (c == "chat") { if (chat.On()) chat.Stop(); else if (!GetSettings().chatChannel.empty()) chat.Start(GetSettings().chatChannel); }
    else if (c == "key" && f.size() >= 2) {
        int k = atoi(f[1].c_str());
        if (k == 3 || k == 4 || k == 187 || k == 24 || k == 25 || k == 26) phone.Key(k);     // home, back, apps, volume, power
    } else if (c == "screen" && f.size() >= 2) phone.ScreenPower(f[1] == "1");
    else if (c == "wifi") {
        if (busy.exchange(true)) return;
        bool off = phone.Wireless() || !GetSettings().wifiAddr.empty();
        Toast(off ? "wifi-ending" : "wifi-starting");
        Background([off] {
            if (off) { phone.EndWireless(); Toast("wifi-ended"); }
            else { string r = phone.GoWireless(); Toast(r.empty() ? "wifi-ready" : r); }
            saveAt = NowMs() + 200;
            busy = false;
        });
    } else if (c == "obsadd") {
        Background([] { Toast(Obs::AddSource(engine.CanvasW(), engine.CanvasH())); });
    } else if (c == "obsscenes") {
        Background([] {
            std::vector<string> names;
            string r = Obs::Scenes(names);
            if (!r.empty()) { Toast(r); return; }
            string j = "[";
            for (auto& n : names) j += (j.size() > 1 ? "," : "") + JsonText(n);
            std::lock_guard l(extraLock);
            obsScenes = j + "]";
        });
    } else if (c == "copydock") { CopyText(dock.Url()); Toast("dock-copied"); }
    else if (c == "testpad") {               // test mode: a controller appears on the phone for five seconds
        Background([] {
            static const std::vector<uint8_t> desc = {0x05, 0x01, 0x09, 0x05, 0xA1, 0x01, 0x05, 0x09, 0x19, 0x01, 0x29, 0x10, 0x15, 0x00, 0x25, 0x01, 0x95, 0x10, 0x75, 0x01, 0x81, 0x02, 0xC0};
            uint8_t none[2]{};
            phone.UhidCreate(10, 0x045e, 0x028e, "Hypercast Test Pad", desc);
            Sleep(500);
            phone.UhidInput(10, none, 2);
            Sleep(4500);
            phone.UhidDestroy(10);
        });
    }
    else if (c == "update" && updateReady) {
        Toast("update-loading");
        Background([] {
            string r = InstallUpdate(update);
            if (r.empty()) PostMessageW(panelWnd, WM_CLOSE, 0, 0);       // the installer takes over
            else Toast(r);
        });
    } else if (c == "help") ShellExecuteW(nullptr, L"open", L"https://developer.android.com/studio/debug/dev-options#enable", nullptr, nullptr, SW_SHOWNORMAL);
}

static const char* StateName(PhoneState s) {
    switch (s) {
        case PhoneState::Starting: return "starting";
        case PhoneState::NoPhone: return "nophone";
        case PhoneState::NoDebugging: return "nodebug";
        case PhoneState::Unauthorized: return "unauthorized";
        case PhoneState::Offline: return "offline";
        case PhoneState::Connecting: return "connecting";
        case PhoneState::Live: return "live";
        default: return "failed";
    }
}

static string StateJson(bool dockView) {
    static const string uiLang = [] {
        wchar_t n[LOCALE_NAME_MAX_LENGTH * 4]{};
        ULONG count = 0, size = ARRAYSIZE(n);
        return GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, n, &size) ? Narrow(wstring(n).substr(0, 2)) : string("en");
    }();
    EngineStats st = engine.Stats();
    Settings s = GetSettings();
    s.obsPassword = s.obsPassword.empty() ? "" : "set";          // never sent to the page
    s.dockToken.clear();
    string toast, scenes, app = phone.FocusedApp();
    {
        std::lock_guard l(toastLock);
        toast = Format("{\"id\":%d,\"text\":%s,\"file\":%s}", toastId, JsonText(toastText).c_str(), JsonText(toastFile).c_str());
    }
    { std::lock_guard l(extraLock); scenes = obsScenes; }
    double off = g.clockOffset;
    return Format("{\"version\":\"%s\",\"uiLang\":\"%s\",\"dock\":%s,\"settings\":%s,\"phone\":{\"state\":\"%s\",\"name\":%s,\"problem\":%s,\"app\":%s,\"link\":\"%s\"},"
                  "\"profile\":%s,\"stats\":{\"source\":%.1f,\"output\":%.1f,\"delay\":%.1f,\"total\":%.1f,\"decode\":%.2f,\"gpu\":%.2f,\"mbit\":%.1f,"
                  "\"video\":\"%dx%d\",\"canvas\":\"%dx%d\",\"multiplier\":%d,\"replaying\":%s,\"hidden\":%s,\"reduced\":%s,\"vcam\":%s},"
                  "\"gpu\":%s,\"battery\":%d,\"temp\":%.1f,\"panic\":%s,\"chat\":%s,\"chatOn\":%s,\"hotkeys\":%s,\"gamepads\":%d,"
                  "\"obsScenes\":%s,\"dockUrl\":%s,\"update\":%s,\"busy\":%s,\"toast\":%s}",
                  APP_VERSION, uiLang.c_str(), dockView ? "true" : "false", s.ToJson().c_str(), StateName(phone.State()), JsonText(phone.Name()).c_str(),
                  JsonText(phone.Problem()).c_str(), JsonText(app).c_str(), phone.Wireless() ? "wifi" : "usb",
                  !app.empty() && profileApp == app ? "true" : "false", st.sourceFps, st.outputFps, st.delayMs, std::isnan(off) ? 0.f : st.totalMs,
                  st.decodeMs, st.gpuMs, st.mbit, st.videoW, st.videoH, st.canvasW, st.canvasH, st.multiplier, st.replaying ? "true" : "false",
                  st.hidden ? "true" : "false", JsonText(st.reduced).c_str(), JsonText(st.vcam).c_str(), JsonText(st.gpu).c_str(), (int)g.battery,
                  g.batteryTemp / 10.0, g.panic ? "true" : "false", JsonText(chat.Status()).c_str(), chat.On() ? "true" : "false",
                  hotkeysOk ? "true" : "false", gamepads.Connected(), scenes.c_str(), JsonText(dockView ? "" : dock.Url()).c_str(),
                  updateReady ? JsonText(update.version).c_str() : "null", busy ? "true" : "false", toast.c_str());
}

static void Tick() {
    if (web) web->PostWebMessageAsJson(Widen(StateJson(false)).c_str());
    double now = NowMs();
    if (saveAt && now > saveAt) { saveAt = 0; SaveSettingsFile(); }
    string app = phone.FocusedApp();
    if (app != lastApp) { lastApp = app; AppChanged(app); }
    // Auto clips: a loud moment after a quieter stretch saves the seconds before it.
    if (GetSettings().autoClip && phone.State() == PhoneState::Live) {
        float level = g.level;
        if (level < 0.35f) { if (!loudSince) loudSince = now; }
        else if (level > 0.85f && loudSince && now - loudSince > 3000 && now - lastAutoClip > 30000) {
            lastAutoClip = now;
            loudSince = 0;
            SaveClip();
        }
    }
}

// OBS shows another scene during a replay, then the one it showed before.
static void ReplayChanged(bool started) {
    string scene = GetSettings().obsReplayScene;
    if (scene.empty()) return;
    static string before;
    Background([started, scene] {
        if (started) { if (Obs::Current(before).empty() && before != scene) Obs::Show(scene); else before.clear(); }
        else if (!before.empty()) { Obs::Show(before); before.clear(); }
    });
}

// --- windows ----------------------------------------------------------------------------------------
static LRESULT CALLBACK CanvasProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    auto touch = [&](Phone::Action a) {
        RECT r;
        GetClientRect(h, &r);
        int x, y, vw, vh;
        bool on = engine.CanvasToVideo(GET_X_LPARAM(l) / float(std::max(1L, r.right)), GET_Y_LPARAM(l) / float(std::max(1L, r.bottom)), x, y, vw, vh);
        if (vw && (on || a != Phone::Down) && GetSettings().control) phone.Touch(a, -2, x, y, vw, vh);
        return on;
    };
    switch (m) {
        case WM_LBUTTONDOWN: SetFocus(h); if (touch(Phone::Down)) { pressed = true; SetCapture(h); } return 0;
        case WM_MOUSEMOVE: if (pressed) touch(Phone::Move); return 0;
        case WM_LBUTTONUP: if (pressed) { touch(Phone::Up); pressed = false; ReleaseCapture(); } return 0;
        case WM_RBUTTONDOWN: phone.BackOrWake(); return 0;
        case WM_MBUTTONDOWN: phone.Key(3); return 0;
        case WM_MOUSEWHEEL: {
            POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
            ScreenToClient(h, &p);
            RECT r;
            GetClientRect(h, &r);
            int x, y, vw, vh;
            if (engine.CanvasToVideo(p.x / float(std::max(1L, r.right)), p.y / float(std::max(1L, r.bottom)), x, y, vw, vh))
                phone.Scroll(x, y, vw, vh, GET_WHEEL_DELTA_WPARAM(w) / 120.f);
            return 0;
        }
        case WM_KEYDOWN: {
            if (w == VK_F11) { ToggleFullscreen(); return 0; }
            if (!GetSettings().control) return 0;
            static const std::map<WPARAM, int> keys = {{VK_RETURN, 66}, {VK_BACK, 67}, {VK_DELETE, 112}, {VK_LEFT, 21}, {VK_RIGHT, 22}, {VK_UP, 19},
                                                       {VK_DOWN, 20}, {VK_TAB, 61}, {VK_ESCAPE, 4}, {VK_HOME, 3}, {VK_PRIOR, 92}, {VK_NEXT, 93}};
            auto k = keys.find(w);
            if (k != keys.end()) phone.Key(k->second);
            return 0;
        }
        case WM_CHAR:
            if (w >= 32 && GetSettings().control) { wchar_t s[2] = {(wchar_t)w, 0}; phone.Text(Narrow(s)); }
            return 0;
        case WM_SETCURSOR: SetCursor(LoadCursor(nullptr, IDC_ARROW)); return TRUE;
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: ValidateRect(h, nullptr); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static LRESULT CALLBACK OutputProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
        case WM_SIZE: if (canvasWnd) FitCanvas(); return 0;
        case WM_CANVAS:                                  // the canvas changed shape: follow it with the window
            if (!fullscreen && !IsZoomed(h) && !IsIconic(h)) {
                RECT r, c;
                GetWindowRect(h, &r);
                GetClientRect(h, &c);
                int frameW = (r.right - r.left) - c.right, frameH = (r.bottom - r.top) - c.bottom;
                int ch = c.bottom, cw = MulDiv(ch, engine.CanvasW(), std::max(1, engine.CanvasH()));
                MONITORINFO mi{sizeof mi};
                GetMonitorInfo(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &mi);
                int maxW = mi.rcWork.right - mi.rcWork.left - frameW;
                if (cw > maxW) { cw = maxW; ch = MulDiv(cw, engine.CanvasH(), std::max(1, engine.CanvasW())); }
                SetWindowPos(h, nullptr, 0, 0, cw + frameW, ch + frameH, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            }
            FitCanvas();
            return 0;
        case WM_SETFOCUS: SetFocus(canvasWnd); return 0;
        case WM_KEYDOWN: if (w == VK_F11) ToggleFullscreen(); return 0;
        case WM_ERASEBKGND: { RECT r; GetClientRect(h, &r); FillRect((HDC)w, &r, (HBRUSH)GetStockObject(BLACK_BRUSH)); return 1; }
        case WM_CLOSE: DestroyWindow(panelWnd); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static LRESULT CALLBACK PanelProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
        case WM_SIZE: if (webCtl) { RECT r; GetClientRect(h, &r); webCtl->put_Bounds(r); } return 0;
        case WM_TIMER: Tick(); return 0;
        case WM_REMOTE: { std::unique_ptr<string> s((string*)l); Command(*s); return 0; }    // from the OBS dock
        case WM_HOTKEY:
            if (w == HK_HIDE) g.panic = !g.panic;
            else if (w == HK_CLIP) SaveClip();
            else if (w == HK_REPLAY) engine.PlayReplay();
            else if (w == HK_SHOT) Command("shot");
            return 0;
        case WM_DPICHANGED: {
            RECT* r = (RECT*)l;
            SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static string PanelHtml() {
    HRSRC r = FindResourceW(nullptr, L"PANEL", RT_RCDATA);
    return string((const char*)LockResource(LoadResource(nullptr, r)), SizeofResource(nullptr, r));
}

static void NoPanel(HRESULT hr) {
    Log("control panel unavailable: %08x", hr);
    if (MessageBoxW(panelWnd, L"The control panel needs Microsoft Edge WebView2, which is missing on this PC.\n\n"
                              L"The mirror still works, and the hotkeys too. Open the download page for WebView2 now?",
                    APP_NAME, MB_YESNO | MB_ICONINFORMATION) == IDYES)
        ShellExecuteW(nullptr, L"open", L"https://developer.microsoft.com/microsoft-edge/webview2/", nullptr, nullptr, SW_SHOWNORMAL);
}

static void StartPanel() {
    string html = PanelHtml();
    HRESULT hr = CreateCoreWebView2EnvironmentWithOptions(nullptr, (DataDir() + L"\\WebView2").c_str(), nullptr,
        Callback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler>([html](HRESULT hr, ICoreWebView2Environment* env) -> HRESULT {
            if (FAILED(hr) || !env) { NoPanel(hr); return S_OK; }
            return env->CreateCoreWebView2Controller(panelWnd, Callback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler>(
                [html](HRESULT hr, ICoreWebView2Controller* c) -> HRESULT {
                    if (FAILED(hr) || !c) { NoPanel(hr); return S_OK; }
                    webCtl = c;
                    webCtl->get_CoreWebView2(&web);
                    ComPtr<ICoreWebView2Controller2> c2;
                    if (SUCCEEDED(webCtl.As(&c2))) c2->put_DefaultBackgroundColor({255, 32, 32, 32});
                    ComPtr<ICoreWebView2Settings> s;
                    web->get_Settings(&s);
                    s->put_AreDevToolsEnabled(FALSE);
                    s->put_AreDefaultContextMenusEnabled(FALSE);
                    s->put_IsStatusBarEnabled(FALSE);
                    s->put_IsZoomControlEnabled(FALSE);
                    RECT r;
                    GetClientRect(panelWnd, &r);
                    webCtl->put_Bounds(r);
                    EventRegistrationToken t;
                    web->add_WebMessageReceived(Callback<ICoreWebView2WebMessageReceivedEventHandler>([](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* a) -> HRESULT {
                        LPWSTR m = nullptr;
                        if (SUCCEEDED(a->TryGetWebMessageAsString(&m)) && m) { Command(Narrow(m)); CoTaskMemFree(m); }
                        return S_OK;
                    }).Get(), &t);
                    // The panel is our own page: it never goes anywhere else, and opens no windows.
                    web->add_NavigationStarting(Callback<ICoreWebView2NavigationStartingEventHandler>([](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* a) -> HRESULT {
                        if (navigated) a->put_Cancel(TRUE);
                        navigated = true;
                        return S_OK;
                    }).Get(), &t);
                    web->add_NewWindowRequested(Callback<ICoreWebView2NewWindowRequestedEventHandler>([](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* a) -> HRESULT {
                        a->put_Handled(TRUE);
                        return S_OK;
                    }).Get(), &t);
                    web->add_NavigationCompleted(Callback<ICoreWebView2NavigationCompletedEventHandler>([](ICoreWebView2* w, ICoreWebView2NavigationCompletedEventArgs*) -> HRESULT {
                        if (!panelScript.empty()) w->ExecuteScript(panelScript.c_str(), nullptr);
                        return S_OK;
                    }).Get(), &t);
                    web->NavigateToString(Widen(html).c_str());
                    return S_OK;
                }).Get());
        }).Get());
    if (FAILED(hr)) NoPanel(hr);
}

// --- uninstall (from Apps & features) ---------------------------------------------------------------------
static int Uninstall() {
    bool de = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_GERMAN;
    wstring dir = ExeDir();
    PWSTR p = nullptr;
    wstring programs;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_UserProgramFiles, 0, nullptr, &p))) programs = p;
    CoTaskMemFree(p);
    // Only ever removes the folder the installer made.
    if (programs.empty() || _wcsicmp(dir.c_str(), (programs + L"\\Hypercast").c_str())) {
        MessageBoxW(nullptr, de ? L"Diese Kopie wurde nicht installiert. Lösch einfach ihren Ordner." : L"This copy was not installed. Just delete its folder.", APP_NAME, MB_ICONINFORMATION);
        return 1;
    }
    TASKDIALOGCONFIG c{sizeof c};
    TASKDIALOG_BUTTON b[] = {{IDOK, de ? L"Deinstallieren" : L"Uninstall"}};
    BOOL wipe = FALSE;
    int r = 0;
    c.pszWindowTitle = APP_NAME;
    c.pszMainInstruction = de ? L"Hypercast deinstallieren?" : L"Uninstall Hypercast?";
    c.pszContent = de ? L"Deine Clips im Ordner Videos bleiben erhalten." : L"Your clips in the Videos folder stay where they are.";
    c.pszVerificationText = de ? L"Auch Einstellungen und Profile löschen" : L"Also delete settings and profiles";
    c.cButtons = 1;
    c.pButtons = b;
    c.dwCommonButtons = TDCBF_CANCEL_BUTTON;
    if (FAILED(TaskDialogIndirect(&c, &r, nullptr, &wipe)) || r != IDOK) return 1;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Programs, 0, nullptr, &p))) { DeleteFileW((wstring(p) + L"\\Hypercast.lnk").c_str()); CoTaskMemFree(p); }
    RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Hypercast");
    wstring cmd = L"cmd.exe /c ping -n 3 127.0.0.1 >nul & rmdir /s /q \"" + dir + L"\"";
    if (wipe) cmd += L" & rmdir /s /q \"" + DataDir() + L"\"";
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) { CloseHandle(pi.hProcess); CloseHandle(pi.hThread); }
    return 0;
}

// --- test modes (used during development, also handy for bug reports) ---------------------------------
struct Options {
    wstring file, bench, shot, statsFile, report;
    int w = 0, h = 0, fps = 60;
    double shotAfter = 6, quitAfter = 0;
    string irc;
};

static std::vector<std::shared_ptr<Packet>> ReadClip(const wstring& path, int w, int h, int fps) {
    std::ifstream f(path, std::ios::binary);
    std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), {});
    std::vector<std::shared_ptr<Packet>> out;
    size_t start = 0;
    auto push = [&](size_t end) {
        if (end <= start) return;
        auto p = std::make_shared<Packet>();
        p->data.assign(d.begin() + start, d.begin() + end);
        for (size_t i = 0; i + 3 < p->data.size(); i++)
            if (!p->data[i] && !p->data[i + 1] && p->data[i + 2] == 1 && (p->data[i + 3] & 31) == 5) { p->key = true; break; }
        p->pts = int64_t(out.size()) * 1000000 / fps;
        p->width = w;
        p->height = h;
        out.push_back(p);
    };
    // access units are separated by delimiter NAL units (type 9)
    for (size_t i = 0; i + 4 < d.size(); i++)
        if (!d[i] && !d[i + 1] && !d[i + 2] && d[i + 3] == 1 && (d[i + 4] & 31) == 9 && i > start) { push(i); start = i; }
    push(d.size());
    return out;
}

static void FeedFile(const Options& o) {
    auto clip = ReadClip(o.file, o.w, o.h, o.fps);
    Log("test clip: %zu frames", clip.size());
    if (clip.empty()) return;
    std::thread([clip, fps = o.fps] {
        double t0 = NowMs();
        int64_t n = 0;
        for (;;) {
            for (auto& p : clip) {
                double at = t0 + n * 1000.0 / fps;
                while (NowMs() < at) Sleep(1);
                Packet q = *p;
                q.pts = n * 1000000 / fps;
                q.arrived = NowMs();
                engine.PushVideo(std::move(q));
                n++;
            }
        }
    }).detach();
}

// --- start --------------------------------------------------------------------------------------------
int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    Options o;
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool uninstall = false;
    for (int i = 1; i < argc; i++) {
        wstring a = argv[i], v = i + 1 < argc ? argv[i + 1] : L"";
        auto num = [&] { i++; return _wtof(v.c_str()); };
        if (a == L"--uninstall") uninstall = true;
        else if (a == L"--file") { o.file = v; i++; }
        else if (a == L"--bench") { o.bench = v; i++; }
        else if (a == L"--size") { swscanf_s(v.c_str(), L"%dx%d", &o.w, &o.h); i++; }
        else if (a == L"--fps") o.fps = (int)num();
        else if (a == L"--shot") { o.shot = v; i++; }
        else if (a == L"--shot-after") o.shotAfter = num();
        else if (a == L"--quit-after") o.quitAfter = num();
        else if (a == L"--stats") { o.statsFile = v; i++; }
        else if (a == L"--report") { o.report = v; i++; }
        else if (a == L"--irc") { o.irc = Narrow(v); i++; }
        else if (a == L"--panel-js") { panelScript = v; i++; }
        else if (a == L"--slow-gpu") g.slowGpu = (float)num();
        else if (a == L"--tune") {
            string s = Narrow(v);
            size_t e = s.find('=');
            float x = e == string::npos ? 0 : (float)atof(s.c_str() + e + 1);
            string k = s.substr(0, e);
            if (k == "lambda") g.tune.lambda = x; else if (k == "zero") g.tune.zeroBonus = x; else if (k == "k") g.tune.k = x;
            else if (k == "cut") g.tune.cutAt = x; else if (k == "damp") g.tune.damp = x; else if (k == "still") g.tune.still = x;
            i++;
        }
        else if (a == L"--set") { string s = Narrow(v); size_t e = s.find('='); if (e != string::npos) SetSetting(s.substr(0, e), s.substr(e + 1)); i++; }
    }
    LocalFree(argv);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (uninstall) return Uninstall();

    HANDLE single = CreateMutexW(nullptr, TRUE, L"Hypercast.OneInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS && o.file.empty() && o.bench.empty()) {
        HWND other = FindWindowW(L"HypercastPanel", nullptr);
        if (other) { ShowWindow(other, SW_RESTORE); SetForegroundWindow(other); }
        return 0;
    }
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    MFStartup(MF_VERSION, MFSTARTUP_FULL);
    Log("Hypercast %s", APP_VERSION);

    if (!o.bench.empty()) {
        string r = engine.Start(nullptr) ? engine.Bench(ReadClip(o.bench, o.w, o.h, o.fps)) : "no GPU\n";
        std::ofstream(o.report.empty() ? DataDir() + L"\\bench.txt" : o.report) << r;
        return 0;
    }

    HICON icon = LoadIconW(inst, L"APPICON");
    WNDCLASSEXW c{sizeof c};
    c.hInstance = inst;
    c.hCursor = LoadCursor(nullptr, IDC_ARROW);
    c.hIcon = c.hIconSm = icon;
    c.lpfnWndProc = PanelProc;
    c.lpszClassName = L"HypercastPanel";
    c.hbrBackground = CreateSolidBrush(RGB(32, 32, 32));
    RegisterClassExW(&c);
    c.lpfnWndProc = OutputProc;
    c.lpszClassName = L"HypercastOutput";
    c.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    RegisterClassExW(&c);
    c.lpfnWndProc = CanvasProc;
    c.lpszClassName = L"HypercastCanvas";
    c.style = CS_DBLCLKS;
    RegisterClassExW(&c);

    MONITORINFO mi{sizeof mi};
    GetMonitorInfo(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY), &mi);
    RECT wa = mi.rcWork;
    int dpi = GetDpiForSystem(), pw = MulDiv(440, dpi, 96), ph = std::min<int>(MulDiv(900, dpi, 96), wa.bottom - wa.top - 40);
    int ow = std::min<int>(MulDiv(1024, dpi, 96), wa.right - wa.left - pw - 60), oh = ow * 9 / 16;
    panelWnd = CreateWindowExW(0, L"HypercastPanel", L"Hypercast", WS_OVERLAPPEDWINDOW, wa.left + 30, wa.top + 20, pw, ph, nullptr, nullptr, inst, nullptr);
    outWnd = CreateWindowExW(0, L"HypercastOutput", L"Hypercast Output", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, wa.left + 50 + pw, wa.top + 20, ow, oh, nullptr, nullptr, inst, nullptr);
    canvasWnd = CreateWindowExW(0, L"HypercastCanvas", nullptr, WS_CHILD | WS_VISIBLE, 0, 0, ow, oh, outWnd, nullptr, inst, nullptr);
    BOOL dark = TRUE;
    for (HWND h : {panelWnd, outWnd}) DwmSetWindowAttribute(h, 20, &dark, sizeof dark);    // dark title bars
    COLORREF caption = RGB(32, 32, 32);                                                        // the panel's title bar matches its page
    DwmSetWindowAttribute(panelWnd, 35, &caption, sizeof caption);

    engine.onCanvasSize = [] { PostMessageW(outWnd, WM_CANVAS, 0, 0); };
    engine.onReplay = ReplayChanged;
    if (!engine.Start(canvasWnd)) {
        MessageBoxW(nullptr, L"Hypercast needs a graphics card with DirectX 11 and hardware video decoding.", APP_NAME, MB_ICONERROR);
        return 1;
    }
    audio.Start();
    phone.onVideo = [](Packet&& p) { engine.PushVideo(std::move(p)); };
    phone.onAudio = [](int64_t pts, const int16_t* pcm, int n) { engine.PushAudio(pts, pcm, n); };
    phone.onTouch = [](const std::vector<TouchPoint>& t) { engine.SetTouches(t); };
    phone.onSession = [](bool live) { if (!live) engine.PhoneGone(); };
    if (o.file.empty()) phone.Start();
    else FeedFile(o);
    gamepads.Start(phone);
    if (!o.irc.empty()) chat.Start(GetSettings().chatChannel.empty() ? "test" : GetSettings().chatChannel, o.irc);

    // The OBS dock: the same panel, served to this PC only, behind a secret token.
    if (GetSettings().dockToken.empty()) {
        uint8_t r[16];
        BCryptGenRandom(nullptr, r, sizeof r, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
        string t;
        for (uint8_t b : r) t += Format("%02x", b);
        SetSetting("dockToken", t);
        SaveSettingsFile();
    }
    dock.page = PanelHtml();
    dock.state = [] { return StateJson(true); };
    dock.command = [](const string& m) { PostMessageW(panelWnd, WM_REMOTE, 0, (LPARAM) new string(m)); };
    dock.Start(GetSettings().dockToken);

    if (GetSettings().updateCheck)
        Background([] {
            Sleep(8000);
            for (int i = 0; i < 1000; i++) {
                if (CheckUpdate(update)) { updateReady = true; Log("update %s available", update.version.c_str()); return; }
                Sleep(6 * 3600 * 1000);
            }
        });

    ShowWindow(outWnd, SW_SHOWNOACTIVATE);
    ShowWindow(panelWnd, SW_SHOW);
    ApplyOnTop();
    hotkeysOk = RegisterHotKey(panelWnd, HK_HIDE, MOD_CONTROL | MOD_SHIFT | MOD_NOREPEAT, VK_F9) &
                RegisterHotKey(panelWnd, HK_CLIP, MOD_CONTROL | MOD_SHIFT | MOD_NOREPEAT, VK_F10) &
                RegisterHotKey(panelWnd, HK_REPLAY, MOD_CONTROL | MOD_SHIFT | MOD_NOREPEAT, VK_F11) &
                RegisterHotKey(panelWnd, HK_SHOT, MOD_CONTROL | MOD_SHIFT | MOD_NOREPEAT, VK_F8);
    SetTimer(panelWnd, 1, 250, nullptr);
    StartPanel();

    double started = NowMs();
    bool shotTaken = false;
    SetTimer(nullptr, 0, 100, nullptr);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
        double t = (NowMs() - started) / 1000;
        if (!o.shot.empty() && !shotTaken && t > o.shotAfter) { engine.SaveShot(o.shot); shotTaken = true; }
        if (!o.statsFile.empty() && msg.message == WM_TIMER && !msg.hwnd) {
            static double last = 0;
            if (t - last >= 1) {
                last = t;
                EngineStats s = engine.Stats();
                double off = g.clockOffset;
                std::ofstream(o.statsFile, std::ios::app) << Format("%.1f src %.1f out %.1f delay %.1f total %.1f decode %.2f gpu %.2f mbit %.1f video %dx%d canvas %dx%d x%d reduced [%s] vcam [%s] pads %d phone %s link %s\n",
                    t, s.sourceFps, s.outputFps, s.delayMs, std::isnan(off) ? -1.f : s.totalMs, s.decodeMs, s.gpuMs, s.mbit, s.videoW, s.videoH, s.canvasW, s.canvasH, s.multiplier,
                    s.reduced.c_str(), s.vcam.c_str(), gamepads.Connected(), StateName(phone.State()), phone.Wireless() ? "wifi" : "usb");
            }
        }
        if (o.quitAfter > 0 && t > o.quitAfter) DestroyWindow(panelWnd);
    }

    SaveSettingsFile();
    dock.Stop();
    chat.Stop();
    gamepads.Stop();
    engine.Stop();
    phone.Stop();
    audio.Stop();
    webCtl.Reset();
    web.Reset();
    MFShutdown();
    CoUninitialize();
    ReleaseMutex(single);
    return 0;
}
