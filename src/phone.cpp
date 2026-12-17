#include "phone.h"
#include <devguid.h>
#include <random>
#include <setupapi.h>
#include <tlhelp32.h>

static const char* SERVER_VERSION = "5.1";   // must match third_party/scrcpy/scrcpy-server
static const char* SERVER_PATH = "/data/local/tmp/scrcpy-server.jar";

static wstring AdbPath() { return ExeDir() + L"\\engine\\adb.exe"; }

wstring Phone::Adb(const string& serial, const string& args) const {
    return L"\"" + AdbPath() + L"\" " + (serial.empty() ? L"" : L"-s " + Widen(serial) + L" ") + Widen(args);
}

static bool RecvAll(SOCKET s, void* buf, int size) {
    char* p = (char*)buf;
    while (size > 0) {
        int n = recv(s, p, size, 0);
        if (n <= 0) return false;
        p += n;
        size -= n;
    }
    return true;
}
static uint32_t Be32(const uint8_t* p) { return p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static uint64_t Be64(const uint8_t* p) { return (uint64_t)Be32(p) << 32 | Be32(p + 4); }

string UsbPhoneName() {
    HDEVINFO set = SetupDiGetClassDevsW(&GUID_DEVCLASS_WPD, L"USB", nullptr, DIGCF_PRESENT);
    if (set == INVALID_HANDLE_VALUE) return "";
    string found;
    SP_DEVINFO_DATA d{sizeof d};
    for (DWORD i = 0; found.empty() && SetupDiEnumDeviceInfo(set, i, &d); i++) {
        wchar_t text[256]{};
        if (SetupDiGetDeviceRegistryPropertyW(set, &d, SPDRP_FRIENDLYNAME, nullptr, (BYTE*)text, sizeof text - 2, nullptr)) found = Narrow(text);
    }
    SetupDiDestroyDeviceInfoList(set);
    return found;
}

// Ends only the adb that ships with this app.
static void KillOwnAdb() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W e{sizeof e};
    for (BOOL ok = Process32FirstW(snap, &e); ok; ok = Process32NextW(snap, &e)) {
        if (_wcsicmp(e.szExeFile, L"adb.exe")) continue;
        HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE, FALSE, e.th32ProcessID);
        wchar_t path[MAX_PATH * 4]{};
        DWORD n = ARRAYSIZE(path);
        if (p && QueryFullProcessImageNameW(p, 0, path, &n) && !_wcsicmp(path, AdbPath().c_str())) TerminateProcess(p, 0);
        if (p) CloseHandle(p);
    }
    CloseHandle(snap);
}

string Phone::Name() { std::lock_guard l(textLock); return name; }
string Phone::Problem() { std::lock_guard l(textLock); return problem; }
string Phone::FocusedApp() { std::lock_guard l(textLock); return focusedApp; }

string Phone::Shell(const string& command, int timeoutMs) {
    string serial;
    { std::lock_guard l(textLock); serial = currentSerial; }
    return serial.empty() ? "" : RunHidden(Adb(serial, "shell \"" + command + "\""), timeoutMs);
}

void Phone::Start() {
    running = true;
    thread = std::thread([this] { Run(); });
}

void Phone::Stop() {
    running = false;
    CloseSockets();
    if (thread.joinable()) thread.join();
    KillOwnAdb();
}

void Phone::Restart() {
    restart = true;
    CloseSockets();
}

void Phone::CloseSockets() {
    for (auto* s : {&videoSock, &audioSock, &controlSock}) {
        SOCKET x = s->exchange(INVALID_SOCKET);
        if (x != INVALID_SOCKET) { shutdown(x, SD_BOTH); closesocket(x); }
    }
}

void Phone::Run() {
    state = PhoneState::Starting;
    RunHidden(Adb("", "start-server"), 15000);
    double nextRepair = NowMs() + 3000;
    int failures = 0;
    while (running) {
        // "serial<TAB>state" per line. USB phones first: they have the lowest delay.
        string ready, other;
        for (string& line : Split(RunHidden(Adb("", "devices"), 6000), '\n')) {
            auto f = Split(Trim(line), '\t');
            if (f.size() != 2) continue;
            if (f[1] == "device") { if (ready.empty() || ready.find(':') != string::npos) ready = f[0]; }
            else other = f[1];
        }
        if (!ready.empty()) {
            double began = NowMs();
            state = PhoneState::Connecting;
            { std::lock_guard l(textLock); currentSerial = ready; }
            bool worked = Session(ready);
            { std::lock_guard l(textLock); currentSerial.clear(); }
            if (restart.exchange(false) || (worked && NowMs() - began > 3000)) failures = 0;
            else if (++failures >= 2) state = PhoneState::Failed;
            nextRepair = NowMs() + 2000;
            for (int i = 0; running && i < (failures >= 2 ? 30 : 2); i++) Sleep(100);
            continue;
        }
        string usb = UsbPhoneName(), wifi = GetSettings().wifiAddr;
        static double nextWifi = 0;
        if (!wifi.empty() && usb.empty() && NowMs() > nextWifi) {      // the phone may still listen on Wi-Fi
            nextWifi = NowMs() + 6000;
            RunHidden(Adb("", "connect " + wifi), 4000);
        }
        { std::lock_guard l(textLock); if (!usb.empty()) name = usb; else if (other.empty()) name.clear(); }
        state = other == "unauthorized" ? PhoneState::Unauthorized
              : !other.empty()          ? PhoneState::Offline
              : !usb.empty()            ? PhoneState::NoDebugging
                                        : PhoneState::NoPhone;
        // After a dropout adb can lose track of a phone that is plugged in. A restart finds it
        // again, but takes about 5 s, so only do it while Windows really sees a phone.
        if (!usb.empty() && other != "unauthorized" && NowMs() > nextRepair) {
            Log("adb does not list the phone, restarting adb");
            KillOwnAdb();
            RunHidden(Adb("", "start-server"), 15000);
            nextRepair = NowMs() + 8000;
        }
        for (int i = 0; running && i < 7; i++) Sleep(100);
    }
}

bool Phone::Session(const string& serial) {
    Settings s = GetSettings();
    {
        auto f = Split(RunHidden(Adb(serial, "shell \"getprop ro.product.manufacturer; getprop ro.product.model; getprop ro.build.version.sdk; getprop ro.config.marketing_name; getprop ro.product.marketname\""), 5000), '\n');
        f.resize(5);
        for (auto& x : f) x = Trim(x);
        string market = !f[3].empty() ? f[3] : f[4];
        std::lock_guard l(textLock);
        name = !market.empty() ? market : f[0] + " " + f[1];
        problem.clear();
        Log("phone: %s, model %s, Android SDK %s", name.c_str(), f[1].c_str(), f[2].c_str());
        if (atoi(f[2].c_str()) < 30) s.audio = false;   // sound needs Android 11
    }
    auto fail = [&](const string& why) {
        Log("session failed: %s", why.c_str());
        std::lock_guard l(textLock);
        problem = why;
        return false;
    };

    int code = 0;
    string out = RunHidden(Adb(serial, "push \"" + Narrow(ExeDir()) + "\\engine\\scrcpy-server\" " + SERVER_PATH), 20000, &code);
    if (code) return fail("Could not copy the helper to the phone: " + Trim(out));

    // Listen here, let the phone connect to us through adb.
    SOCKET listener = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int len = sizeof addr;
    bind(listener, (sockaddr*)&addr, sizeof addr);
    listen(listener, 3);
    getsockname(listener, (sockaddr*)&addr, &len);
    int port = ntohs(addr.sin_port);
    unsigned scid = std::random_device{}() & 0x7fffffff;
    string tunnel = Format("localabstract:scrcpy_%08x", scid);
    RunHidden(Adb(serial, "reverse " + tunnel + Format(" tcp:%d", port)), 6000, &code);
    if (code) { closesocket(listener); return fail("Could not open the USB tunnel."); }

    int bitrate = serial.find(':') != string::npos ? std::min(s.bitrate, 16) : s.bitrate;    // Wi-Fi carries less
    string args = Format("scid=%08x log_level=info video_bit_rate=%d max_fps=%d audio=%s audio_codec=raw control=%s "
                         "stay_awake=true clipboard_autosync=false video_codec_options=i-frame-interval=3",
                         scid, bitrate * 1000000, s.phoneFps, s.audio ? "true" : "false", s.control ? "true" : "false");
    if (s.phoneRes > 0) args += Format(" max_size=%d", s.phoneRes);
    PipeProcess server;
    server.Start(Adb(serial, string("shell CLASSPATH=") + SERVER_PATH + " app_process / com.genymobile.scrcpy.Server " + SERVER_VERSION + " " + args));
    alive = true;
    std::mutex lastLock;
    string last;
    std::thread logs([&] {
        char buf[2048];
        for (int n; (n = server.Read(buf, sizeof buf)) > 0;)
            for (string& line : Split(string(buf, n), '\n')) {
                line = Trim(line);
                if (line.empty()) continue;
                Log("phone says: %s", line.c_str());
                std::lock_guard l(lastLock);
                if (line.find("ERROR") != string::npos) last = line;
            }
    });

    auto accept1 = [&]() -> SOCKET {
        double end = NowMs() + 12000;
        while (running && NowMs() < end) {
            fd_set set;
            FD_ZERO(&set);
            FD_SET(listener, &set);
            timeval t{0, 100000};
            if (select(0, &set, nullptr, nullptr, &t) == 1) {
                SOCKET c = accept(listener, nullptr, nullptr);
                int one = 1, big = 4 << 20;
                setsockopt(c, IPPROTO_TCP, TCP_NODELAY, (char*)&one, sizeof one);
                setsockopt(c, SOL_SOCKET, SO_RCVBUF, (char*)&big, sizeof big);
                return c;
            }
            if (WaitForSingleObject(server.process, 0) == WAIT_OBJECT_0) break;
        }
        return INVALID_SOCKET;
    };
    SOCKET v = accept1(), a = INVALID_SOCKET, c = INVALID_SOCKET;
    if (v != INVALID_SOCKET && s.audio) a = accept1();
    if (v != INVALID_SOCKET && s.control) c = accept1();
    closesocket(listener);
    RunHidden(Adb(serial, "reverse --remove " + tunnel), 3000);
    videoSock = v;
    audioSock = a;
    controlSock = c;

    bool worked = false;
    std::vector<std::thread> workers;
    uint8_t head[64];
    if (v != INVALID_SOCKET && RecvAll(v, head, 64) && RecvAll(v, head, 4) && Be32(head) == 0x68323634) {
        if (a != INVALID_SOCKET) workers.emplace_back([this, a] {
            uint8_t h[12];
            if (!RecvAll(a, h, 4) || Be32(h) != 0x00726177) { Log("no sound from the phone (code %08x)", Be32(h)); return; }
            std::vector<uint8_t> data;
            while (RecvAll(a, h, 12)) {
                uint64_t pts = Be64(h);
                data.resize(std::min<uint32_t>(Be32(h + 8), 1 << 20));
                if (!RecvAll(a, data.data(), (int)data.size())) break;
                if (!(pts >> 62 & 1)) onAudio((int64_t)(pts & ((1ull << 61) - 1)), (int16_t*)data.data(), (int)data.size() / 4);
            }
        });
        if (c != INVALID_SOCKET) workers.emplace_back([c] { char b[4096]; while (recv(c, b, sizeof b, 0) > 0) {} });
        workers.emplace_back([this, serial] { ReadTouches(serial); });
        workers.emplace_back([this, serial] { PollStatus(serial); });
        workers.emplace_back([this, serial] { ClockSync(serial); });
        sessions++;
        onSession(true);

        std::vector<uint8_t> config;
        int w = 0, h = 0;
        uint8_t m[12];
        while (RecvAll(v, m, 12)) {
            if (m[0] & 0x80) {   // new session: the phone was turned or changed its size
                w = Be32(m + 4);
                h = Be32(m + 8);
                Log("video size %dx%d", w, h);
                continue;
            }
            uint64_t pts = Be64(m);
            uint32_t size = Be32(m + 8);
            if (size > 64u << 20) break;
            Packet p;
            bool isConfig = pts >> 62 & 1;
            p.key = pts >> 61 & 1;
            p.pts = pts & ((1ull << 61) - 1);
            size_t at = p.key ? config.size() : 0;
            if (at) p.data = config;
            p.data.resize(at + size);
            if (!RecvAll(v, p.data.data() + at, size)) break;
            if (isConfig) { config = std::move(p.data); continue; }
            p.width = w;
            p.height = h;
            p.arrived = NowMs();
            if (!worked) { worked = true; state = PhoneState::Live; }
            onVideo(std::move(p));
        }
        onSession(false);
    }
    alive = false;
    CloseSockets();
    server.Stop();
    logs.join();
    for (auto& t : workers) t.join();
    if (!worked) return fail(last.empty() ? "The phone did not start sending its screen." : last);
    Log("session ended");
    return true;
}

// Raw finger data straight from the touch panel. Arrives well before the picture does.
void Phone::ReadTouches(const string& serial) {
    string dev, list = RunHidden(Adb(serial, "shell \"getprop ro.product.cpu.abilist64; getevent -lp\""), 5000);
    bool is64 = !Trim(Split(list + "\n", '\n')[0]).empty();
    int maxX = 0, maxY = 0;
    {
        string d;
        int x = 0, y = 0;
        bool direct = false;
        auto done = [&] { if (direct && x && y && dev.empty()) { dev = d; maxX = x; maxY = y; } };
        for (string& line : Split(list, '\n')) {
            size_t m = line.find("max ");
            if (line.rfind("add device", 0) == 0) { done(); d = Trim(line.substr(line.find(':') + 1)); x = y = 0; direct = false; }
            else if (line.find("ABS_MT_POSITION_X") != string::npos && m != string::npos) x = atoi(line.c_str() + m + 4);
            else if (line.find("ABS_MT_POSITION_Y") != string::npos && m != string::npos) y = atoi(line.c_str() + m + 4);
            else if (line.find("INPUT_PROP_DIRECT") != string::npos) direct = true;
        }
        done();
    }
    if (dev.empty()) { Log("no readable touch panel"); return; }
    Log("touch panel %s, %d x %d", dev.c_str(), maxX, maxY);

    PipeProcess p;
    p.Start(Adb(serial, "exec-out cat " + dev));
    std::thread guard([&] { while (alive && running) Sleep(50); TerminateProcess(p.process, 0); });

    const int unit = is64 ? 24 : 16;
    struct Slot { int id = -1, x = 0, y = 0; };
    std::map<int, Slot> slots;                // protocol B: slots keep their state
    std::vector<Slot> frame;                  // protocol A: every report lists all fingers
    Slot cur;
    bool typeA = false, curUsed = false;
    int slot = 0;
    std::vector<uint8_t> buf;
    uint8_t chunk[4096];
    for (int n; (n = p.Read(chunk, sizeof chunk)) > 0;) {
        buf.insert(buf.end(), chunk, chunk + n);
        size_t at = 0;
        for (; at + unit <= buf.size(); at += unit) {
            uint16_t type = *(uint16_t*)&buf[at + unit - 8], codeId = *(uint16_t*)&buf[at + unit - 6];
            int32_t value = *(int32_t*)&buf[at + unit - 4];
            if (type == 3) {
                if (codeId == 0x2f) slot = value;
                Slot& t = slots[slot];
                if (codeId == 0x39) { t.id = cur.id = value; curUsed = true; }
                if (codeId == 0x35) { t.x = cur.x = value; curUsed = true; if (t.id < 0 && !typeA) t.id = slot; }
                if (codeId == 0x36) { t.y = cur.y = value; curUsed = true; }
            } else if (type == 0 && codeId == 2) {        // SYN_MT_REPORT: end of one finger
                typeA = true;
                if (curUsed) { if (cur.id < 0) cur.id = (int)frame.size(); frame.push_back(cur); }
                cur = {};
                curUsed = false;
            } else if (type == 0 && codeId == 0) {        // SYN_REPORT: end of the report
                std::vector<TouchPoint> points;
                auto add = [&](const Slot& t) { points.push_back({t.id, t.x / float(maxX), t.y / float(maxY)}); };
                if (typeA) { for (auto& t : frame) add(t); frame.clear(); }
                else for (auto& [k, t] : slots) if (t.id >= 0) add(t);
                onTouch(points);
                curUsed = false;
            }
        }
        buf.erase(buf.begin(), buf.begin() + at);
    }
    onTouch({});
    guard.join();
}

void Phone::PollStatus(const string& serial) {
    double nextBattery = 0;
    string zenBefore;      // Do Not Disturb as we found it, so it can be put back
    auto sh = [&](const string& c) { return RunHidden(Adb(serial, "shell \"" + c + "\""), 3000); };
    while (alive && running) {
        Settings s = GetSettings();
        string t = sh(string("dumpsys window displays 2>/dev/null | grep -E 'mCurrentFocus|mRotation=[0-9]'") +
                      (s.shieldAuto ? "; dumpsys input_method | grep -m1 -o 'mInputShown=[a-z]*'; dumpsys window policy | grep -m1 -i 'mIsShowing='" : ""));
        if (!alive) break;
        size_t r = t.find("mRotation=");
        if (r != string::npos && isdigit((unsigned char)t[r + 10])) g.rotation = t[r + 10] - '0';
        size_t f = t.find("mCurrentFocus=");
        string focus = f == string::npos ? "" : t.substr(f, t.find('\n', f) - f);
        g.shadeOpen = focus.find("NotificationShade") != string::npos;
        g.keyboardOpen = t.find("mInputShown=true") != string::npos;
        g.locked = t.find("mIsShowing=true") != string::npos;
        size_t u = focus.find(" u0 "), slash = focus.find('/');
        if (u != string::npos && slash != string::npos) { std::lock_guard l(textLock); focusedApp = focus.substr(u + 4, slash - u - 4); }

        if (NowMs() > nextBattery) {
            nextBattery = NowMs() + 10000;
            string b = sh("dumpsys battery");
            size_t l = b.find("level: "), c = b.find("temperature: ");
            if (l != string::npos) g.battery = atoi(b.c_str() + l + 7);
            if (c != string::npos) g.batteryTemp = atoi(b.c_str() + c + 13);
        }
        if (s.dnd && zenBefore.empty()) {
            zenBefore = Trim(sh("settings get global zen_mode"));
            if (zenBefore.size() != 1) zenBefore = "0";
            if (zenBefore == "0") sh("cmd notification set_dnd priority");
        } else if (!s.dnd && !zenBefore.empty()) {
            if (zenBefore == "0") sh("cmd notification set_dnd off");
            zenBefore.clear();
        }
        for (int i = 0; alive && running && i < (s.shieldAuto ? 3 : 10); i++) Sleep(100);
    }
    if (zenBefore == "0") sh("cmd notification set_dnd off");
}

// Matches the phone's clock to ours. The phone stamps a log marker with the same clock its video
// timestamps use; the smallest difference between sending and stamping is the offset (plus ~5 ms).
void Phone::ClockSync(const string& serial) {
    RunHidden(Adb(serial, "shell setprop log.tag.HCSYNC I"), 3000);      // some phones silence logs by default
    PipeProcess sh, cat;
    if (!sh.Start(Adb(serial, "shell"), true) || !cat.Start(Adb(serial, "logcat -v monotonic -T 1 -s HCSYNC"))) return;
    std::mutex m;
    std::map<int, double> sent;
    std::deque<double> samples;
    std::thread reader([&] {
        string buf;
        char tmp[4096];
        for (int n; (n = cat.Read(tmp, sizeof tmp)) > 0;) {
            buf.append(tmp, n);
            for (size_t e; (e = buf.find('\n')) != string::npos; buf.erase(0, e + 1)) {
                string line = buf.substr(0, e);
                size_t tag = line.find("HCSYNC"), colon = tag == string::npos ? tag : line.find(':', tag);
                double sec = atof(line.c_str());
                int id = colon == string::npos ? 0 : atoi(line.c_str() + colon + 1);
                if (sec <= 0 || id <= 0) continue;
                std::lock_guard l(m);
                auto it = sent.find(id);
                if (it == sent.end()) continue;
                samples.push_back(sec * 1000 - it->second);
                sent.erase(it);
                if (samples.size() > 40) samples.pop_front();
                // a dozen markers before the smallest difference is trustworthy
                if (samples.size() >= 12) g.clockOffset = *std::min_element(samples.begin(), samples.end());
            }
        }
    });
    for (int n = 1; alive && running; n++) {
        { std::lock_guard l(m); sent[n] = NowMs(); }
        if (!sh.Write(Format("log -t HCSYNC %d\n", n))) break;
        for (int i = 0; alive && running && i < (n < 20 ? 5 : 30); i++) Sleep(100);
    }
    sh.Stop();
    cat.Stop();
    reader.join();
    g.clockOffset = NAN;
    RunHidden(Adb(serial, "shell setprop log.tag.HCSYNC \"\""), 3000);
}

// --- wireless ----------------------------------------------------------------------------------
bool Phone::Wireless() { std::lock_guard l(textLock); return currentSerial.find(':') != string::npos; }

string Phone::GoWireless() {
    string serial;
    { std::lock_guard l(textLock); serial = currentSerial; }
    if (serial.empty()) return "wifi-nophone";
    if (serial.find(':') != string::npos) return "";
    string out = RunHidden(Adb(serial, "shell ip -f inet addr show wlan0"), 4000);
    size_t at = out.find("inet ");
    if (at == string::npos) return "wifi-off";
    string ip = out.substr(at + 5, out.find('/', at) - at - 5);
    RunHidden(Adb(serial, "tcpip 5555"), 8000);
    for (int i = 0; i < 10; i++) {
        Sleep(700);
        if (RunHidden(Adb("", "connect " + ip + ":5555"), 5000).find("connected") != string::npos) {
            SetSetting("wifiAddr", ip + ":5555");
            Log("wireless at %s", ip.c_str());
            return "";
        }
    }
    return "wifi-failed";
}

void Phone::EndWireless() {
    string addr = GetSettings().wifiAddr;
    SetSetting("wifiAddr", "");
    if (addr.empty()) return;
    RunHidden(Adb(addr, "usb"), 5000);              // the phone stops listening on Wi-Fi
    RunHidden(Adb("", "disconnect " + addr), 4000);
}

// --- control -------------------------------------------------------------------
static void Put(std::vector<uint8_t>& b, uint64_t v, int bytes) { for (int i = bytes - 1; i >= 0; i--) b.push_back(uint8_t(v >> (8 * i))); }

void Phone::Send(const std::vector<uint8_t>& m) {
    std::lock_guard l(sendLock);
    SOCKET s = controlSock;
    if (s != INVALID_SOCKET) send(s, (const char*)m.data(), (int)m.size(), 0);
}

void Phone::Touch(Action a, int64_t id, int x, int y, int w, int h) {
    std::vector<uint8_t> b{2, (uint8_t)a};
    Put(b, (uint64_t)id, 8); Put(b, x, 4); Put(b, y, 4); Put(b, w, 2); Put(b, h, 2);
    Put(b, a == Up ? 0 : 0xffff, 2); Put(b, 0, 4); Put(b, 0, 4);
    Send(b);
}
void Phone::Scroll(int x, int y, int w, int h, float dy) {
    std::vector<uint8_t> b{3};
    Put(b, x, 4); Put(b, y, 4); Put(b, w, 2); Put(b, h, 2);
    Put(b, 0, 2); Put(b, (uint16_t)(int16_t)(std::clamp(dy / 16, -1.f, 1.f) * 32767), 2); Put(b, 0, 4);
    Send(b);
}
void Phone::Key(int code) {
    for (uint8_t action : {0, 1}) {
        std::vector<uint8_t> b{0, action};
        Put(b, code, 4); Put(b, 0, 4); Put(b, 0, 4);
        Send(b);
    }
}
void Phone::Text(const string& t) {
    std::vector<uint8_t> b{1};
    size_t n = std::min<size_t>(t.size(), 300);
    Put(b, n, 4);
    b.insert(b.end(), t.begin(), t.begin() + n);
    Send(b);
}
void Phone::BackOrWake() { Send({4, 0}); Send({4, 1}); }
void Phone::ScreenPower(bool on) { Send({10, (uint8_t)on}); }

void Phone::UhidCreate(uint16_t id, uint16_t vendor, uint16_t product, const string& name, const std::vector<uint8_t>& d) {
    std::vector<uint8_t> b{12};
    Put(b, id, 2); Put(b, vendor, 2); Put(b, product, 2);
    b.push_back((uint8_t)std::min<size_t>(name.size(), 127));
    b.insert(b.end(), name.begin(), name.begin() + std::min<size_t>(name.size(), 127));
    Put(b, d.size(), 2);
    b.insert(b.end(), d.begin(), d.end());
    Send(b);
}
void Phone::UhidInput(uint16_t id, const uint8_t* data, uint16_t size) {
    std::vector<uint8_t> b{13};
    Put(b, id, 2); Put(b, size, 2);
    b.insert(b.end(), data, data + size);
    Send(b);
}
void Phone::UhidDestroy(uint16_t id) { std::vector<uint8_t> b{14}; Put(b, id, 2); Send(b); }
