#include "net.h"
#include <bcrypt.h>
#include <shellapi.h>
#include <wincrypt.h>
#include <winhttp.h>
#include "update_key.h"

// --- JSON ---------------------------------------------------------------------------------------
static size_t SkipValue(const string& j, size_t i) {
    if (i >= j.size()) return i;
    if (j[i] == '"') {
        for (i++; i < j.size() && j[i] != '"'; i++) if (j[i] == '\\') i++;
        return i + 1;
    }
    if (j[i] == '{' || j[i] == '[') {
        int depth = 0;
        for (; i < j.size(); i++) {
            if (j[i] == '"') { i = SkipValue(j, i) - 1; continue; }
            if (j[i] == '{' || j[i] == '[') depth++;
            if ((j[i] == '}' || j[i] == ']') && --depth == 0) return i + 1;
        }
        return i;
    }
    while (i < j.size() && j[i] != ',' && j[i] != '}' && j[i] != ']') i++;
    return i;
}

string JsonRaw(const string& j, const string& key, size_t from, size_t* at) {
    string pat = "\"" + key + "\"";
    for (size_t p = j.find(pat, from); p != string::npos; p = j.find(pat, p + 1)) {
        size_t c = j.find_first_not_of(" \t\r\n", p + pat.size());
        if (c == string::npos || j[c] != ':') continue;
        size_t v = j.find_first_not_of(" \t\r\n", c + 1);
        if (v == string::npos) return "";
        size_t e = SkipValue(j, v);
        if (at) *at = e;
        return Trim(j.substr(v, e - v));
    }
    return "";
}

static string Unquote(const string& raw) {
    if (raw.size() < 2 || raw[0] != '"') return raw;
    string o;
    for (size_t i = 1; i + 1 < raw.size(); i++) {
        char c = raw[i];
        if (c != '\\' || i + 2 >= raw.size()) { o += c; continue; }
        c = raw[++i];
        if (c == 'n') o += '\n';
        else if (c == 't') o += '\t';
        else if (c == 'u' && i + 4 < raw.size()) {
            unsigned u = std::stoul(raw.substr(i + 1, 4), nullptr, 16);
            i += 4;
            wchar_t w[2] = {(wchar_t)u, 0};
            o += Narrow(w);
        } else o += c;
    }
    return o;
}

string JsonStr(const string& j, const string& key) { return Unquote(JsonRaw(j, key)); }

std::vector<string> JsonAll(const string& j, const string& key) {
    std::vector<string> v;
    size_t at = 0;
    for (;;) {
        size_t end = 0;
        string raw = JsonRaw(j, key, at, &end);
        if (raw.empty()) break;
        v.push_back(Unquote(raw));
        at = end;
    }
    return v;
}

// --- hashing --------------------------------------------------------------------------------------
static std::vector<uint8_t> Sha256(const void* data, size_t size) {
    std::vector<uint8_t> h(32);
    BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, (PUCHAR)data, (ULONG)size, h.data(), 32);
    return h;
}
static string Base64(const std::vector<uint8_t>& d) {
    DWORD n = 0;
    CryptBinaryToStringA(d.data(), (DWORD)d.size(), CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, nullptr, &n);
    string s(n, 0);
    CryptBinaryToStringA(d.data(), (DWORD)d.size(), CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, s.data(), &n);
    s.resize(n);
    return s;
}

// --- OBS ----------------------------------------------------------------------------------------------
namespace {
struct ObsSession {
    HINTERNET session = nullptr, connect = nullptr, ws = nullptr;
    int nextId = 1;
    string error;

    ~ObsSession() {
        if (ws) { WinHttpWebSocketClose(ws, WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS, nullptr, 0); WinHttpCloseHandle(ws); }
        if (connect) WinHttpCloseHandle(connect);
        if (session) WinHttpCloseHandle(session);
    }
    bool Receive(string& msg) {
        msg.clear();
        char buf[8192];
        for (;;) {
            DWORD n = 0;
            WINHTTP_WEB_SOCKET_BUFFER_TYPE type;
            if (WinHttpWebSocketReceive(ws, buf, sizeof buf, &n, &type) != NO_ERROR) return false;
            if (type == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE) return false;
            msg.append(buf, n);
            if (type == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE) return true;
        }
    }
    bool Send(const string& msg) { return WinHttpWebSocketSend(ws, WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE, (PVOID)msg.data(), (DWORD)msg.size()) == NO_ERROR; }

    bool Open() {
        session = WinHttpOpen(L"Hypercast", WINHTTP_ACCESS_TYPE_NO_PROXY, nullptr, nullptr, 0);
        if (!session) return Fail("obs-offline");
        WinHttpSetTimeouts(session, 1500, 1500, 3000, 3000);
        connect = WinHttpConnect(session, L"127.0.0.1", 4455, 0);
        HINTERNET req = connect ? WinHttpOpenRequest(connect, L"GET", L"/", nullptr, nullptr, nullptr, 0) : nullptr;
        if (!req) return Fail("obs-offline");
        WinHttpSetOption(req, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, nullptr, 0);
        WinHttpAddRequestHeaders(req, L"Sec-WebSocket-Protocol: obswebsocket.json", (DWORD)-1, WINHTTP_ADDREQ_FLAG_ADD);
        bool ok = WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, nullptr, 0, 0, 0) && WinHttpReceiveResponse(req, nullptr);
        if (ok) ws = WinHttpWebSocketCompleteUpgrade(req, 0);
        WinHttpCloseHandle(req);
        if (!ws) return Fail("obs-offline");
        string hello;
        if (!Receive(hello)) return Fail("obs-offline");
        string identify = "{\"op\":1,\"d\":{\"rpcVersion\":1,\"eventSubscriptions\":0";
        string challenge = JsonStr(hello, "challenge"), salt = JsonStr(hello, "salt");
        if (!challenge.empty()) {                    // the documented obs-websocket handshake
            string password = UnprotectSecret(GetSettings().obsPassword);
            if (password.empty()) return Fail("obs-password");
            string p1 = password + salt, secret = Base64(Sha256(p1.data(), p1.size())), p2 = secret + challenge;
            identify += ",\"authentication\":" + JsonText(Base64(Sha256(p2.data(), p2.size())));
        }
        identify += "}}";
        string reply;
        if (!Send(identify) || !Receive(reply) || JsonRaw(reply, "op") != "2") return Fail(challenge.empty() ? "obs-offline" : "obs-password");
        return true;
    }
    bool Fail(const char* why) { error = why; return false; }

    // Sends a request and returns the answer's data. ok tells whether OBS accepted it.
    string Call(const string& type, const string& data, bool& ok, int* code = nullptr) {
        string id = std::to_string(nextId++), msg;
        ok = false;
        if (!Send("{\"op\":6,\"d\":{\"requestType\":\"" + type + "\",\"requestId\":\"" + id + "\",\"requestData\":" + (data.empty() ? "{}" : data) + "}}")) return "";
        while (Receive(msg)) {
            if (JsonRaw(msg, "op") != "7" || JsonStr(msg, "requestId") != id) continue;
            ok = JsonRaw(msg, "result") == "true";
            if (code) *code = atoi(JsonRaw(msg, "code").c_str());
            if (!ok) Log("OBS %s: %s %s", type.c_str(), JsonRaw(msg, "code").c_str(), JsonStr(msg, "comment").c_str());
            return msg;
        }
        return "";
    }
};
}

namespace Obs {
string AddSource(int cw, int ch) {
    ObsSession s;
    if (!s.Open()) return s.error;
    bool ok;
    int code = 0;
    string video = s.Call("GetVideoSettings", "", ok);
    int bw = atoi(JsonRaw(video, "baseWidth").c_str()), bh = atoi(JsonRaw(video, "baseHeight").c_str());
    string scene = JsonStr(s.Call("GetCurrentProgramScene", "", ok), "currentProgramSceneName");
    if (scene.empty() || !bw) return "obs-failed";
    string where = "\"sceneName\":" + JsonText(scene);
    string item = JsonRaw(s.Call("GetSceneItemId", "{" + where + ",\"sourceName\":\"Hypercast\"}", ok), "sceneItemId");
    bool existed = ok && !item.empty();
    if (!existed) {
        string settings = "{\"capture_mode\":\"window\",\"window\":\"Hypercast Output:HypercastOutput:Hypercast.exe\",\"priority\":2,"
                          "\"capture_audio\":true,\"allow_transparency\":true,\"capture_cursor\":false}";
        string r = s.Call("CreateInput", "{" + where + ",\"inputName\":\"Hypercast\",\"inputKind\":\"game_capture\",\"inputSettings\":" + settings + ",\"sceneItemEnabled\":true}", ok, &code);
        if (!ok && code == 601) r = s.Call("CreateSceneItem", "{" + where + ",\"sourceName\":\"Hypercast\"}", ok);   // exists in another scene
        item = JsonRaw(r, "sceneItemId");
        if (!ok || item.empty()) return "obs-failed";
    }
    // Fit to the OBS canvas, like Ctrl+F; it stays fitted when the phone turns.
    s.Call("SetSceneItemTransform", "{" + where + ",\"sceneItemId\":" + item + ",\"sceneItemTransform\":{\"positionX\":0,\"positionY\":0,\"alignment\":5,"
           "\"boundsType\":\"OBS_BOUNDS_SCALE_INNER\",\"boundsAlignment\":0,\"boundsWidth\":" + std::to_string(bw) + ",\"boundsHeight\":" + std::to_string(bh) + "}}", ok);
    (void)cw; (void)ch;
    return existed ? "obs-fitted" : "obs-added";
}

string Scenes(std::vector<string>& names) {
    ObsSession s;
    if (!s.Open()) return s.error;
    bool ok;
    names = JsonAll(s.Call("GetSceneList", "", ok), "sceneName");
    std::reverse(names.begin(), names.end());       // OBS lists them bottom up
    return ok ? "" : "obs-failed";
}

string Current(string& scene) {
    ObsSession s;
    if (!s.Open()) return s.error;
    bool ok;
    scene = JsonStr(s.Call("GetCurrentProgramScene", "", ok), "currentProgramSceneName");
    return ok ? "" : "obs-failed";
}

string Show(const string& scene) {
    ObsSession s;
    if (!s.Open()) return s.error;
    bool ok;
    s.Call("SetCurrentProgramScene", "{\"sceneName\":" + JsonText(scene) + "}", ok);
    return ok ? "" : "obs-failed";
}
}

// --- dock server ------------------------------------------------------------------------------------
bool DockServer::Start(const string& t) {
    token = t;
    for (int p = 47862; p < 47872 && listener == INVALID_SOCKET; p++) {
        SOCKET s = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);          // this PC only
        a.sin_port = htons((u_short)p);
        if (bind(s, (sockaddr*)&a, sizeof a) == 0 && listen(s, 8) == 0) { listener = s; port = p; }
        else closesocket(s);
    }
    if (listener == INVALID_SOCKET) return false;
    running = true;
    thread = std::thread([this] { Run(); });
    return true;
}

void DockServer::Stop() {
    running = false;
    if (listener != INVALID_SOCKET) { closesocket(listener); listener = INVALID_SOCKET; }
    if (thread.joinable()) thread.join();
}

string DockServer::Url() const { return port ? Format("http://127.0.0.1:%d/?t=%s", port, token.c_str()) : ""; }

void DockServer::Run() {
    while (running) {
        SOCKET c = accept(listener, nullptr, nullptr);
        if (c == INVALID_SOCKET) continue;
        DWORD t = 3000;
        setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, (char*)&t, sizeof t);
        Serve(c);
        closesocket(c);
    }
}

void DockServer::Serve(SOCKET c) {
    string req;
    char buf[8192];
    size_t headEnd;
    while ((headEnd = req.find("\r\n\r\n")) == string::npos && req.size() < 65536) {
        int n = recv(c, buf, sizeof buf, 0);
        if (n <= 0) return;
        req.append(buf, n);
    }
    if (headEnd == string::npos) return;
    auto lines = Split(req.substr(0, headEnd), '\n');
    auto first = Split(Trim(lines.empty() ? "" : lines[0]), ' ');
    string method = first.size() > 1 ? first[0] : "", target = first.size() > 1 ? first[1] : "", host, lengthText;
    for (auto& l : lines) {
        string low = l;
        for (auto& ch : low) ch = (char)tolower((unsigned char)ch);
        if (low.rfind("host:", 0) == 0) host = Trim(l.substr(5));
        if (low.rfind("content-length:", 0) == 0) lengthText = Trim(l.substr(15));
    }
    string body = req.substr(headEnd + 4);
    size_t want = std::min<size_t>(atoi(lengthText.c_str()), 4096);
    while (body.size() < want) { int n = recv(c, buf, sizeof buf, 0); if (n <= 0) break; body.append(buf, n); }

    auto answer = [&](const char* status, const char* type, const string& content) {
        string r = Format("HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nConnection: close\r\n\r\n", status, type, content.size()) + content;
        send(c, r.data(), (int)r.size(), 0);
    };
    // Only requests made for this address with the secret token are answered. That keeps out
    // websites that try to reach the panel through the browser.
    string self = Format("127.0.0.1:%d", port), alt = Format("localhost:%d", port);
    size_t q = target.find('?');
    string path = target.substr(0, q), query = q == string::npos ? "" : target.substr(q + 1);
    if ((host != self && host != alt) || query != "t=" + token) return answer("403 Forbidden", "text/plain", "forbidden");
    if (method == "GET" && path == "/") return answer("200 OK", "text/html; charset=utf-8", page);
    if (method == "GET" && path == "/state") return answer("200 OK", "application/json", state());
    if (method == "POST" && path == "/cmd") { command(body); return answer("204 No Content", "text/plain", ""); }
    answer("404 Not Found", "text/plain", "not found");
}

// --- updates -------------------------------------------------------------------------------------------
static bool Download(const wstring& url, string* body, const wstring& file, std::atomic<float>* progress = nullptr) {
    URL_COMPONENTS u{sizeof u};
    wchar_t host[256], path[2048];
    u.lpszHostName = host;
    u.dwHostNameLength = ARRAYSIZE(host);
    u.lpszUrlPath = path;
    u.dwUrlPathLength = ARRAYSIZE(path);
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &u) || u.nScheme != INTERNET_SCHEME_HTTPS) return false;
    HINTERNET s = WinHttpOpen(L"Hypercast/" APP_VERSION_W, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0);
    HINTERNET c = s ? WinHttpConnect(s, host, u.nPort, 0) : nullptr;
    HINTERNET r = c ? WinHttpOpenRequest(c, L"GET", path, nullptr, nullptr, nullptr, WINHTTP_FLAG_SECURE) : nullptr;
    bool ok = r && WinHttpAddRequestHeaders(r, L"Accept: application/vnd.github+json, application/octet-stream", (DWORD)-1, WINHTTP_ADDREQ_FLAG_ADD) &&
              WinHttpSendRequest(r, WINHTTP_NO_ADDITIONAL_HEADERS, 0, nullptr, 0, 0, 0) && WinHttpReceiveResponse(r, nullptr);
    DWORD status = 0, sz = sizeof status;
    if (ok) WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &sz, nullptr);
    ok = ok && status == 200;
    DWORD total = 0;
    sz = sizeof total;
    if (ok && progress) WinHttpQueryHeaders(r, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &total, &sz, nullptr);
    size_t got = 0;
    HANDLE f = ok && !file.empty() ? CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr) : INVALID_HANDLE_VALUE;
    if (ok && !file.empty() && f == INVALID_HANDLE_VALUE) ok = false;
    for (char buf[65536]; ok;) {
        DWORD n = 0;
        if (!WinHttpReadData(r, buf, sizeof buf, &n)) { ok = false; break; }
        if (!n) break;
        if (body) body->append(buf, n);
        got += n;
        if (progress && total) *progress = std::min(0.99f, float(got) / total);
        DWORD w;
        if (f != INVALID_HANDLE_VALUE) WriteFile(f, buf, n, &w, nullptr);
    }
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
    for (HINTERNET h : {r, c, s}) if (h) WinHttpCloseHandle(h);
    return ok;
}

static std::vector<int> Numbers(const string& v) {
    std::vector<int> n;
    for (auto& p : Split(v[0] == 'v' ? v.substr(1) : v, '.')) n.push_back(atoi(p.c_str()));
    n.resize(3);
    return n;
}

bool CheckUpdate(UpdateInfo& out) {
    string repo = UPDATE_REPO, body;
    if (repo.empty() || !Download(L"https://api.github.com/repos/" + Widen(repo) + L"/releases/latest", &body, L"")) return false;
    string tag = JsonStr(body, "tag_name");
    if (tag.empty() || !(Numbers(APP_VERSION) < Numbers(tag))) return false;
    out = {tag[0] == 'v' ? tag.substr(1) : tag, "", "", JsonStr(body, "body")};
    for (auto& url : JsonAll(body, "browser_download_url")) {
        if (url.find("Hypercast-Setup.exe.sig") != string::npos) out.sigUrl = url;
        else if (url.find("Hypercast-Setup.exe") != string::npos) out.setupUrl = url;
    }
    return !out.setupUrl.empty() && !out.sigUrl.empty();
}

bool VerifyFile(const wstring& file, const std::vector<uint8_t>& sig) {
    if (sizeof UPDATE_PUBLIC_KEY < 8 || sig.size() != 64) return false;
    HANDLE f = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    std::vector<uint8_t> data(GetFileSize(f, nullptr));
    DWORD n = 0;
    ReadFile(f, data.data(), (DWORD)data.size(), &n, nullptr);
    CloseHandle(f);
    auto hash = Sha256(data.data(), n);
    BCRYPT_KEY_HANDLE key = nullptr;
    bool ok = BCRYPT_SUCCESS(BCryptImportKeyPair(BCRYPT_ECDSA_P256_ALG_HANDLE, nullptr, BCRYPT_ECCPUBLIC_BLOB, &key, (PUCHAR)UPDATE_PUBLIC_KEY, sizeof UPDATE_PUBLIC_KEY, 0)) &&
              BCRYPT_SUCCESS(BCryptVerifySignature(key, nullptr, hash.data(), 32, (PUCHAR)sig.data(), 64, 0));
    if (key) BCryptDestroyKey(key);
    return ok;
}

string InstallUpdate(const UpdateInfo& u) {
    wchar_t temp[MAX_PATH];
    GetTempPathW(MAX_PATH, temp);
    wstring dir = wstring(temp) + L"Hypercast-update", setup = dir + L"\\Hypercast-Setup.exe";
    CreateDirectoryW(dir.c_str(), nullptr);
    string sig;
    g.updateProgress = 0;
    bool got = Download(Widen(u.setupUrl), nullptr, setup, &g.updateProgress) && Download(Widen(u.sigUrl), &sig, L"");
    g.updateProgress = -1;
    if (!got) return "update-download";
    // The installer only runs if it carries the signature of the Hypercast release key.
    if (!VerifyFile(setup, std::vector<uint8_t>(sig.begin(), sig.end()))) { DeleteFileW(setup.c_str()); return "update-signature"; }
    wstring args = L"/update " + std::to_wstring(GetCurrentProcessId());
    if ((INT_PTR)ShellExecuteW(nullptr, L"open", setup.c_str(), args.c_str(), nullptr, SW_SHOWNORMAL) <= 32) return "update-start";
    return "";
}
