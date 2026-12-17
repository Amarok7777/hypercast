// Hypercast installer. Installs for the current user only, so no administrator rights are needed.
//   Hypercast-Setup.exe                 asks, installs, starts Hypercast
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

static int Ask(const wchar_t* title, const wchar_t* text, const wchar_t* yes, PCWSTR icon) {
    TASKDIALOGCONFIG c{sizeof c};
    TASKDIALOG_BUTTON b[] = {{IDOK, yes}};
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

static bool Fail(const wchar_t* text) {
    Ask(T(L"Hypercast could not be installed", L"Hypercast konnte nicht installiert werden"), text, nullptr, TD_ERROR_ICON);
    return false;
}

static bool Running(const wstring& exe) {
    // Another Hypercast from this folder keeps its files open.
    HANDLE m = OpenMutexW(SYNCHRONIZE, FALSE, L"Hypercast.OneInstance");
    if (m) { CloseHandle(m); return true; }
    (void)exe;
    return false;
}

static bool Install(bool quiet) {
    wstring programs = Known(FOLDERID_UserProgramFiles), dir = programs + L"\\Hypercast", exe = dir + L"\\Hypercast.exe";
    if (programs.empty()) return Fail(L"%LOCALAPPDATA%\\Programs");
    CreateDirectoryW(programs.c_str(), nullptr);
    while (Running(exe)) {
        if (quiet) { Sleep(500); continue; }
        if (Ask(T(L"Hypercast is still running", L"Hypercast läuft noch"), T(L"Close Hypercast, then continue.", L"Schließe Hypercast und mach dann weiter."), T(L"Continue", L"Weiter"), TD_WARNING_ICON) != IDOK) return false;
    }

    // The program files travel inside this installer as a zip; Windows' own tar unpacks it.
    HRSRC res = FindResourceW(nullptr, L"PAYLOAD", RT_RCDATA);
    if (!res) return Fail(L"payload missing");
    const void* data = LockResource(LoadResource(nullptr, res));
    DWORD size = SizeofResource(nullptr, res), written = 0;
    wchar_t temp[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    wstring zip = wstring(temp) + L"Hypercast-payload.zip";
    HANDLE f = CreateFileW(zip.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE || !WriteFile(f, data, size, &written, nullptr) || written != size) { if (f != INVALID_HANDLE_VALUE) CloseHandle(f); return Fail(L"temp file"); }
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
    if (code != 0 || GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES) return Fail(T(L"The files could not be unpacked.", L"Die Dateien konnten nicht entpackt werden."));

    // Start menu entry
    IShellLinkW* link = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))) {
        link->SetPath(exe.c_str());
        link->SetWorkingDirectory(dir.c_str());
        link->SetDescription(L"Hypercast");
        IPersistFile* pf = nullptr;
        if (SUCCEEDED(link->QueryInterface(IID_PPV_ARGS(&pf)))) { pf->Save((Known(FOLDERID_Programs) + L"\\Hypercast.lnk").c_str(), TRUE); pf->Release(); }
        link->Release();
    }
    // Apps & features entry
    HKEY k;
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
    return true;
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    de = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_GERMAN;
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool update = argc >= 3 && !wcscmp(argv[1], L"/update");
    if (update) {                                    // wait for the old version to close
        HANDLE p = OpenProcess(SYNCHRONIZE, FALSE, (DWORD)_wtoi(argv[2]));
        if (p) { WaitForSingleObject(p, 20000); CloseHandle(p); }
    } else {
        wstring text = T(L"Version ", L"Version ") + wstring(APP_VERSION_W) +
                       T(L" is installed for your user account, in your user folder under Programs. No administrator rights needed.",
                         L" wird für dein Benutzerkonto installiert, in deinem Benutzerordner unter Programs. Administratorrechte sind nicht nötig.");
        if (Ask(T(L"Install Hypercast?", L"Hypercast installieren?"), text.c_str(), T(L"Install", L"Installieren"), nullptr) != IDOK) return 1;
    }
    LocalFree(argv);
    return Install(update) ? 0 : 1;
}
