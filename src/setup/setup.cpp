// Hypercast installer. Installs for the current user only, so no administrator rights are needed.
//   Hypercast-Setup.exe                 a small window: options, install, start Hypercast
//   Hypercast-Setup.exe /update <pid>   waits for that Hypercast to close, installs, starts it again
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define UNICODE
#define _UNICODE
#include <windows.h>
#include <commctrl.h>
#include <knownfolders.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <string>
#include <thread>
#ifndef APP_VERSION
#define APP_VERSION "1.1.0"
#endif
#define WIDE_(x) L##x
#define WIDE(x) WIDE_(x)
#define APP_VERSION_W WIDE(APP_VERSION)
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")

using std::wstring;
static bool de;
static const wchar_t* T(const wchar_t* en, const wchar_t* d) { return de ? d : en; }

static wstring Known(REFKNOWNFOLDERID id) {
    PWSTR p = nullptr;
    wstring s;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_CREATE, nullptr, &p))) s = p;
    CoTaskMemFree(p);
    return s;
}

static int Ask(HWND owner, const wchar_t* title, const wchar_t* text, const wchar_t* yes, PCWSTR icon) {
    TASKDIALOGCONFIG c{sizeof c};
    TASKDIALOG_BUTTON b[] = {{IDOK, yes}};
    c.hwndParent = owner;
    c.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
    c.pszWindowTitle = L"Hypercast";
    c.pszMainIcon = icon;
    c.pszMainInstruction = title;
    c.pszContent = text;
    c.cButtons = yes ? 1 : 0;
    c.pButtons = b;
    c.dwCommonButtons = yes ? TDCBF_CANCEL_BUTTON : TDCBF_CLOSE_BUTTON;
    int r = 0;
    TaskDialogIndirect(&c, &r, nullptr, nullptr);
    return r;
}

static bool Running() {
    // A running Hypercast keeps its files open.
    HANDLE m = OpenMutexW(SYNCHRONIZE, FALSE, L"Hypercast.OneInstance");
    if (m) { CloseHandle(m); return true; }
    return false;
}

static bool Shortcut(const wstring& file, const wstring& exe, const wstring& dir) {
    IShellLinkW* link = nullptr;
    bool ok = false;
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))) {
        link->SetPath(exe.c_str());
        link->SetWorkingDirectory(dir.c_str());
        link->SetDescription(L"Hypercast");
        IPersistFile* pf = nullptr;
        if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&pf)))) { ok = SUCCEEDED(pf->Save(file.c_str(), TRUE)); pf->Release(); }
        link->Release();
    }
    return ok;
}

// Returns "" when it worked, otherwise what went wrong. Runs off the window thread.
// desktop / autostart: 1 add, 0 remove, -1 leave as it is (updates).
static wstring Install(int desktop, int autostart) {
    wstring programs = Known(FOLDERID_UserProgramFiles), dir = programs + L"\\Hypercast", exe = dir + L"\\Hypercast.exe";
    if (programs.empty()) return L"%LOCALAPPDATA%\\Programs";
    CreateDirectoryW(programs.c_str(), nullptr);

    // The program files travel inside this installer as a zip; Windows' own tar unpacks it.
    HRSRC res = FindResourceW(nullptr, L"PAYLOAD", RT_RCDATA);
    if (!res) return L"payload missing";
    const void* data = LockResource(LoadResource(nullptr, res));
    DWORD size = SizeofResource(nullptr, res), written = 0;
    wchar_t temp[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    wstring zip = wstring(temp) + L"Hypercast-payload.zip";
    HANDLE f = CreateFileW(zip.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE || !WriteFile(f, data, size, &written, nullptr) || written != size) { if (f != INVALID_HANDLE_VALUE) CloseHandle(f); return L"temp file"; }
    CloseHandle(f);
    wchar_t sys[MAX_PATH];
    GetSystemDirectoryW(sys, MAX_PATH);
    wstring cmd = L"\"" + wstring(sys) + L"\\tar.exe\" -xf \"" + zip + L"\" -C \"" + programs + L"\"";
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi{};
    DWORD code = 1;
    if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        WaitForSingleObject(pi.hProcess, 120000);
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
    DeleteFileW(zip.c_str());
    if (code != 0 || GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES) return T(L"The files could not be unpacked.", L"Die Dateien konnten nicht entpackt werden.");

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    Shortcut(Known(FOLDERID_Programs) + L"\\Hypercast.lnk", exe, dir);                 // Start menu
    wstring desk = Known(FOLDERID_Desktop) + L"\\Hypercast.lnk";
    if (desktop == 1) Shortcut(desk, exe, dir);
    else if (desktop == 0) DeleteFileW(desk.c_str());
    CoUninitialize();
    HKEY k;
    if (autostart >= 0 && RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_WRITE, &k) == ERROR_SUCCESS) {
        wstring run = L"\"" + exe + L"\" --minimized";
        if (autostart) RegSetValueExW(k, L"Hypercast", 0, REG_SZ, (const BYTE*)run.c_str(), DWORD((run.size() + 1) * 2));
        else RegDeleteValueW(k, L"Hypercast");
        RegCloseKey(k);
    }
    // Apps & features entry
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Hypercast", 0, nullptr, 0, KEY_WRITE, nullptr, &k, nullptr) == ERROR_SUCCESS) {
        auto str = [&](const wchar_t* n, const wstring& v) { RegSetValueExW(k, n, 0, REG_SZ, (const BYTE*)v.c_str(), DWORD((v.size() + 1) * 2)); };
        auto num = [&](const wchar_t* n, DWORD v) { RegSetValueExW(k, n, 0, REG_DWORD, (const BYTE*)&v, 4); };
        str(L"DisplayName", L"Hypercast");
        str(L"DisplayVersion", APP_VERSION_W);
        str(L"Publisher", L"Hypercast");
        str(L"DisplayIcon", exe);
        str(L"InstallLocation", dir);
        str(L"UninstallString", L"\"" + exe + L"\" --uninstall");
        num(L"NoModify", 1);
        num(L"NoRepair", 1);
        num(L"EstimatedSize", 16 * 1024);
        RegCloseKey(k);
    }
    ShellExecuteW(nullptr, L"open", exe.c_str(), nullptr, dir.c_str(), SW_SHOWNORMAL);
    return L"";
}

// --- the window -----------------------------------------------------------------------------------------
enum { ID_DESK = 101, ID_AUTO, ID_GO, ID_CANCEL };
static const UINT WM_DONE = WM_APP + 1;
static HWND wnd, deskBox, autoBox, goBtn, cancelBtn, bar;
static HFONT font, bigFont;
static HICON bigIcon;
static int dpi = 96;
static bool working;
static wstring result;
static int S(int v) { return MulDiv(v, dpi, 96); }
static const int W = 460, H = 262, FOOT = 202;

static void Layout() {
    NONCLIENTMETRICSW m{sizeof m};
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof m, &m, 0, dpi);
    if (font) DeleteObject(font);
    if (bigFont) DeleteObject(bigFont);
    font = CreateFontIndirectW(&m.lfMessageFont);
    LOGFONTW big = m.lfMessageFont;
    big.lfHeight = big.lfHeight * 3 / 2;
    big.lfWeight = FW_SEMIBOLD;
    bigFont = CreateFontIndirectW(&big);
    if (bigIcon) DestroyIcon(bigIcon);
    bigIcon = (HICON)LoadImageW(GetModuleHandleW(nullptr), L"APPICON", IMAGE_ICON, S(40), S(40), 0);
    struct { int id; int x, y, w, h; } at[] = {{ID_DESK, 84, 116, 352, 24}, {ID_AUTO, 84, 144, 352, 24}, {ID_GO, 224, FOOT + 16, 112, 32}, {ID_CANCEL, 344, FOOT + 16, 96, 32}};
    for (auto& a : at) {
        HWND c = GetDlgItem(wnd, a.id);
        SetWindowPos(c, nullptr, S(a.x), S(a.y), S(a.w), S(a.h), SWP_NOZORDER | SWP_NOACTIVATE);
        SendMessageW(c, WM_SETFONT, (WPARAM)font, TRUE);
    }
    SetWindowPos(bar, nullptr, S(84), S(180), S(352), S(4), SWP_NOZORDER | SWP_NOACTIVATE);
}

static LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            RECT r;
            GetClientRect(h, &r);
            RECT foot = r;
            foot.top = S(FOOT);
            FillRect(dc, &foot, GetSysColorBrush(COLOR_3DFACE));
            DrawIconEx(dc, S(24), S(24), bigIcon, S(40), S(40), 0, nullptr, DI_NORMAL);
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, GetSysColor(COLOR_WINDOWTEXT));
            SelectObject(dc, bigFont);
            wstring title = T(L"Install Hypercast ", L"Hypercast ") + wstring(APP_VERSION_W) + T(L"", L" installieren");
            RECT t{S(84), S(22), S(436), S(54)};
            DrawTextW(dc, title.c_str(), -1, &t, DT_SINGLELINE | DT_VCENTER);
            SelectObject(dc, font);
            SetTextColor(dc, GetSysColor(COLOR_GRAYTEXT));
            RECT b{S(84), S(58), S(436), S(108)};
            DrawTextW(dc, working ? T(L"Installing…", L"Wird installiert…")
                                  : T(L"For your user account, in your user folder under Programs. No administrator rights needed.",
                                      L"Für dein Benutzerkonto, in deinem Benutzerordner unter Programs. Administratorrechte sind nicht nötig."), -1, &b, DT_WORDBREAK);
            EndPaint(h, &ps);
            return 0;
        }
        case WM_CTLCOLORSTATIC: {                       // check boxes on the white part
            SetBkColor((HDC)w, GetSysColor(COLOR_WINDOW));
            return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
        }
        case WM_COMMAND:
            if (LOWORD(w) == ID_CANCEL) { if (!working) DestroyWindow(h); return 0; }
            if (LOWORD(w) == ID_GO && !working) {
                while (Running())
                    if (Ask(h, T(L"Hypercast is still running", L"Hypercast läuft noch"), T(L"Close Hypercast, then continue.", L"Schließe Hypercast und mach dann weiter."),
                            T(L"Continue", L"Weiter"), TD_WARNING_ICON) != IDOK) return 0;
                working = true;
                int desk = SendMessageW(deskBox, BM_GETCHECK, 0, 0) == BST_CHECKED, autorun = SendMessageW(autoBox, BM_GETCHECK, 0, 0) == BST_CHECKED;
                for (HWND c : {deskBox, autoBox, goBtn, cancelBtn}) EnableWindow(c, FALSE);
                ShowWindow(bar, SW_SHOW);
                SendMessageW(bar, PBM_SETMARQUEE, TRUE, 30);
                InvalidateRect(h, nullptr, TRUE);
                std::thread([desk, autorun] { result = Install(desk, autorun); PostMessageW(wnd, WM_DONE, 0, 0); }).detach();
            }
            return 0;
        case WM_DONE:
            working = false;
            if (result.empty()) { DestroyWindow(h); return 0; }
            Ask(h, T(L"Hypercast could not be installed", L"Hypercast konnte nicht installiert werden"), result.c_str(), nullptr, TD_ERROR_ICON);
            for (HWND c : {deskBox, autoBox, goBtn, cancelBtn}) EnableWindow(c, TRUE);
            ShowWindow(bar, SW_HIDE);
            InvalidateRect(h, nullptr, TRUE);
            return 0;
        case WM_CLOSE: if (!working) DestroyWindow(h); return 0;
        case WM_DPICHANGED: {
            dpi = HIWORD(w);
            RECT* r = (RECT*)l;
            SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
            Layout();
            InvalidateRect(h, nullptr, TRUE);
            return 0;
        }
        case WM_DESTROY: PostQuitMessage(result.empty() && !working ? 0 : 1); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

static int Window(HINSTANCE inst) {
    INITCOMMONCONTROLSEX icc{sizeof icc, ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);
    WNDCLASSEXW c{sizeof c};
    c.hInstance = inst;
    c.lpfnWndProc = Proc;
    c.lpszClassName = L"HypercastSetup";
    c.hCursor = LoadCursor(nullptr, IDC_ARROW);
    c.hIcon = c.hIconSm = LoadIconW(inst, L"APPICON");
    c.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    RegisterClassExW(&c);
    dpi = GetDpiForSystem();
    DWORD style = WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT r{0, 0, S(W), S(H)};
    AdjustWindowRectExForDpi(&r, style, FALSE, 0, dpi);
    MONITORINFO mi{sizeof mi};
    GetMonitorInfoW(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY), &mi);
    int ww = r.right - r.left, wh = r.bottom - r.top;
    wnd = CreateWindowExW(0, L"HypercastSetup", L"Hypercast Setup", style, (mi.rcWork.left + mi.rcWork.right - ww) / 2, (mi.rcWork.top + mi.rcWork.bottom - wh) / 2, ww, wh,
                          nullptr, nullptr, inst, nullptr);
    deskBox = CreateWindowExW(0, L"BUTTON", T(L"Shortcut on the desktop", L"Verknüpfung auf dem Desktop"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, 0, 0, 0, 0, wnd, (HMENU)ID_DESK, inst, nullptr);
    autoBox = CreateWindowExW(0, L"BUTTON", T(L"Start with Windows, minimised", L"Mit Windows starten, minimiert"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, 0, 0, 0, 0, wnd, (HMENU)ID_AUTO, inst, nullptr);
    bar = CreateWindowExW(0, PROGRESS_CLASSW, nullptr, WS_CHILD | PBS_MARQUEE, 0, 0, 0, 0, wnd, nullptr, inst, nullptr);
    goBtn = CreateWindowExW(0, L"BUTTON", T(L"Install", L"Installieren"), WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, 0, 0, 0, 0, wnd, (HMENU)ID_GO, inst, nullptr);
    cancelBtn = CreateWindowExW(0, L"BUTTON", T(L"Cancel", L"Abbrechen"), WS_CHILD | WS_VISIBLE | WS_TABSTOP, 0, 0, 0, 0, wnd, (HMENU)ID_CANCEL, inst, nullptr);
    // An earlier install's choices stay as they were.
    bool hadDesk = GetFileAttributesW((Known(FOLDERID_Desktop) + L"\\Hypercast.lnk").c_str()) != INVALID_FILE_ATTRIBUTES;
    bool hadRun = RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", L"Hypercast", RRF_RT_REG_SZ, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
    bool installedBefore = RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Hypercast", L"DisplayVersion", RRF_RT_REG_SZ, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
    SendMessageW(deskBox, BM_SETCHECK, installedBefore ? (hadDesk ? BST_CHECKED : BST_UNCHECKED) : BST_CHECKED, 0);
    SendMessageW(autoBox, BM_SETCHECK, hadRun ? BST_CHECKED : BST_UNCHECKED, 0);
    Layout();
    ShowWindow(wnd, SW_SHOW);
    SetFocus(goBtn);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0))
        if (!IsDialogMessageW(wnd, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    return (int)msg.wParam;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    de = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_GERMAN;
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool update = argc >= 3 && !wcscmp(argv[1], L"/update");
    DWORD pid = update ? (DWORD)_wtoi(argv[2]) : 0;
    LocalFree(argv);
    if (!update) return Window(inst);
    // An update: wait for the old version to close, keep every choice the user made.
    HANDLE p = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (p) { WaitForSingleObject(p, 20000); CloseHandle(p); }
    for (int i = 0; i < 40 && Running(); i++) Sleep(500);
    wstring r = Install(-1, -1);
    if (!r.empty()) Ask(nullptr, T(L"Hypercast could not be installed", L"Hypercast konnte nicht installiert werden"), r.c_str(), nullptr, TD_ERROR_ICON);
    return r.empty() ? 0 : 1;
}
