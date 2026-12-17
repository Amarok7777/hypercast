#include "common.h"
#include <cstdarg>
#include <fstream>
#include <knownfolders.h>
#include <wincrypt.h>
#include <shlobj.h>
#include <sstream>

Shared g;

double NowMs() {
    static const double scale = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return 1000.0 / f.QuadPart; }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return t.QuadPart * scale;
}

static string FormatV(const char* fmt, va_list a) {
    va_list b;
    va_copy(b, a);
    int n = vsnprintf(nullptr, 0, fmt, b);
    va_end(b);
    string s(n > 0 ? n : 0, 0);
    if (n > 0) vsnprintf(s.data(), n + 1, fmt, a);
    return s;
}

string Format(const char* fmt, ...) {
    va_list a;
    va_start(a, fmt);
    string s = FormatV(fmt, a);
    va_end(a);
    return s;
}

void Log(const char* fmt, ...) {
    static std::mutex m;
    static FILE* f = [] {
        wstring now = DataDir() + L"\\log.txt", before = DataDir() + L"\\log-previous.txt";
        if (GetFileAttributesW(now.c_str()) != INVALID_FILE_ATTRIBUTES) MoveFileExW(now.c_str(), before.c_str(), MOVEFILE_REPLACE_EXISTING);
        return _wfsopen(now.c_str(), L"w", _SH_DENYWR);
    }();
    static const double start = NowMs();
    va_list a;
    va_start(a, fmt);
    string s = FormatV(fmt, a);
    va_end(a);
    std::lock_guard l(m);
    if (f) { fprintf(f, "%9.3f  %s\n", (NowMs() - start) / 1000, s.c_str()); fflush(f); }
}

wstring Widen(const string& s) {
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

string Narrow(const wstring& w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    string s(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

string JsonText(const string& s) {
    string o = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += c; }
        else if (c < 32) o += Format("\\u%04x", c);
        else o += c;
    }
    return o + "\"";
}

wstring ExeDir() {
    static const wstring dir = [] {
        wchar_t p[MAX_PATH * 4];
        GetModuleFileNameW(nullptr, p, ARRAYSIZE(p));
        wstring s = p;
        return s.substr(0, s.find_last_of(L'\\'));
    }();
    return dir;
}

static wstring KnownFolder(REFKNOWNFOLDERID id, const wchar_t* sub) {
    PWSTR p = nullptr;
    wstring s = ExeDir();
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_CREATE, nullptr, &p))) s = p;
    CoTaskMemFree(p);
    s += sub;
    CreateDirectoryW(s.c_str(), nullptr);
    return s;
}
wstring DataDir() { static const wstring d = KnownFolder(FOLDERID_LocalAppData, L"\\Hypercast"); return d; }
wstring ClipsDir() { static const wstring d = KnownFolder(FOLDERID_Videos, L"\\Hypercast"); return d; }

std::vector<string> Split(const string& s, char sep) {
    std::vector<string> v;
    std::stringstream ss(s);
    for (string x; std::getline(ss, x, sep);) v.push_back(x);
    return v;
}

string Trim(const string& s) {
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == string::npos ? "" : s.substr(a, b - a + 1);
}

string ProtectSecret(const string& plain) {
    if (plain.empty() || plain.rfind("dpapi:", 0) == 0) return plain;
    DATA_BLOB in{(DWORD)plain.size(), (BYTE*)plain.data()}, out{};
    if (!CryptProtectData(&in, L"Hypercast", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return "";
    DWORD n = 0;
    CryptBinaryToStringA(out.pbData, out.cbData, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, nullptr, &n);
    string b64(n, 0);
    CryptBinaryToStringA(out.pbData, out.cbData, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, b64.data(), &n);
    b64.resize(n);
    LocalFree(out.pbData);
    return "dpapi:" + b64;
}

string UnprotectSecret(const string& stored) {
    if (stored.rfind("dpapi:", 0) != 0) return stored;              // written by an older version
    string b64 = stored.substr(6);
    DWORD n = 0;
    if (!CryptStringToBinaryA(b64.c_str(), 0, CRYPT_STRING_BASE64, nullptr, &n, nullptr, nullptr)) return "";
    std::vector<BYTE> raw(n);
    CryptStringToBinaryA(b64.c_str(), 0, CRYPT_STRING_BASE64, raw.data(), &n, nullptr, nullptr);
    DATA_BLOB in{n, raw.data()}, out{};
    if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return "";
    string plain((char*)out.pbData, out.cbData);
    SecureZeroMemory(out.pbData, out.cbData);
    LocalFree(out.pbData);
    return plain;
}

// --- processes ---------------------------------------------------------------
bool PipeProcess::Start(const wstring& cmd, bool input) {
    Stop();
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE w = nullptr;
    if (!CreatePipe(&out, &w, &sa, 1 << 16)) return false;
    SetHandleInformation(out, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul = nullptr;
    if (input) {                                   // the program reads what we write
        if (!CreatePipe(&nul, &in, &sa, 1 << 12)) return false;
        SetHandleInformation(in, HANDLE_FLAG_INHERIT, 0);
    } else nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);

    // Hand over exactly these two handles. Otherwise programs started at the same time from
    // another thread would inherit them too and keep the pipe open.
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<char> mem(size);
    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof si;
    si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput = nul;
    si.StartupInfo.hStdOutput = si.StartupInfo.hStdError = w;
    si.lpAttributeList = (LPPROC_THREAD_ATTRIBUTE_LIST)mem.data();
    HANDLE share[] = {nul, w};
    InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &size);
    UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, share, sizeof share, nullptr, nullptr);

    PROCESS_INFORMATION pi{};
    wstring c = cmd;
    BOOL ok = CreateProcessW(nullptr, c.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT,
                             nullptr, nullptr, &si.StartupInfo, &pi);
    DeleteProcThreadAttributeList(si.lpAttributeList);
    CloseHandle(w);
    CloseHandle(nul);
    if (!ok) { CloseHandle(out); out = nullptr; return false; }
    CloseHandle(pi.hThread);
    process = pi.hProcess;
    return true;
}

bool PipeProcess::Write(const string& t) {
    DWORD n = 0;
    return in && WriteFile(in, t.data(), (DWORD)t.size(), &n, nullptr) && n == t.size();
}

int PipeProcess::Read(void* buf, int size) {
    DWORD n = 0;
    if (!out || !ReadFile(out, buf, size, &n, nullptr)) return 0;
    return (int)n;
}

void PipeProcess::Stop() {
    if (process) { TerminateProcess(process, 0); CloseHandle(process); process = nullptr; }
    if (out) { CloseHandle(out); out = nullptr; }
    if (in) { CloseHandle(in); in = nullptr; }
}

string RunHidden(const wstring& cmd, int timeoutMs, int* exitCode) {
    PipeProcess p;
    string result;
    if (exitCode) *exitCode = -1;
    if (!p.Start(cmd)) return result;
    double end = NowMs() + timeoutMs;
    char buf[8192];
    // adb leaves a background service behind that keeps the pipe open, so waiting for the
    // end of the stream is not enough: the end of the program decides.
    for (;;) {
        bool ended = WaitForSingleObject(p.process, 5) == WAIT_OBJECT_0;
        for (DWORD avail = 0; PeekNamedPipe(p.out, nullptr, 0, nullptr, &avail, nullptr) && avail;) {
            int n = p.Read(buf, std::min<int>(avail, sizeof buf));
            if (n <= 0) break;
            result.append(buf, n);
        }
        if (ended) {
            DWORD code = 0;
            GetExitCodeProcess(p.process, &code);
            if (exitCode) *exitCode = (int)code;
            break;
        }
        if (NowMs() > end) break;
    }
    return result;
}

// --- settings ----------------------------------------------------------------
static void Parse(const string& v, int& out) { out = atoi(v.c_str()); }
static void Parse(const string& v, float& out) { float f = (float)atof(v.c_str()); if (std::isfinite(f)) out = f; }
static void Parse(const string& v, bool& out) { out = v == "1" || v == "true"; }
static void Parse(const string& v, string& out) { out = v; }
static string Show(int v) { return std::to_string(v); }
static string Show(float v) { return Format("%.3f", v); }
static string Show(bool v) { return v ? "true" : "false"; }
static string Show(const string& v) { return v; }
static string Json(const string& v) { return JsonText(v); }
template <class T> static string Json(const T& v) { return Show(v); }

bool Settings::Set(const string& key, const string& value) {
#define X(type, name, def) if (key == #name) { Parse(value, name); return true; }
    SETTINGS(X)
#undef X
    return false;
}

string Settings::Get(const string& key) const {
#define X(type, name, def) if (key == #name) return Show(name);
    SETTINGS(X)
#undef X
    return "";
}

string Settings::ToJson() const {
    string s = "{";
#define X(type, name, def) s += (s.size() > 1 ? "," : "") + string("\"" #name "\":") + Json(name);
    SETTINGS(X)
#undef X
    return s + "}";
}

void Settings::Load() {
    std::ifstream f(DataDir() + L"\\settings.txt");
    for (string line; std::getline(f, line);) {
        size_t eq = line.find('=');
        if (eq != string::npos) Set(Trim(line.substr(0, eq)), Trim(line.substr(eq + 1)));
    }
}

void Settings::Save() const {
    std::ofstream f(DataDir() + L"\\settings.txt", std::ios::trunc);
#define X(type, name, def) f << #name << " = " << Show(name) << "\n";
    SETTINGS(X)
#undef X
}

static std::mutex settingsLock;
static Settings settings;
static std::once_flag settingsLoaded;

string UiLanguage() {
    static const string windows = [] {
        switch (PRIMARYLANGID(GetUserDefaultUILanguage())) {
            case LANG_GERMAN: return "de";
            case LANG_SPANISH: return "es";
            case LANG_FRENCH: return "fr";
            case LANG_PORTUGUESE: return "pt";
            case LANG_TURKISH: return "tr";
            default: return "en";
        }
    }();
    string l = GetSettings().lang;
    return l == "de" || l == "en" || l == "es" || l == "fr" || l == "pt" || l == "tr" ? l : windows;
}

Settings GetSettings() {
    std::call_once(settingsLoaded, [] { settings.Load(); });
    std::lock_guard l(settingsLock);
    return settings;
}

void ReplaceSettings(const Settings& s) {
    GetSettings();
    std::lock_guard l(settingsLock);
    settings = s;
}

bool SetSetting(const string& key, const string& value) {
    GetSettings();
    std::lock_guard l(settingsLock);
    return settings.Set(key, value);
}
