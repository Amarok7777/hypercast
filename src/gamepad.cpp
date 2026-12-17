#include "gamepad.h"
#include <cmath>
#include <hidsdi.h>
#include <setupapi.h>
#include <xinput.h>

// The same HID description scrcpy uses, so Android treats it like an Xbox 360 pad:
// 4 sticks axes, 2 triggers, 16 buttons, a hat switch. See scrcpy app/src/hid/hid_gamepad.c.
static const std::vector<uint8_t> DESCRIPTOR = {
    0x05, 0x01, 0x09, 0x05, 0xA1, 0x01, 0xA1, 0x00,
    0x05, 0x01, 0x09, 0x30, 0x09, 0x31, 0x09, 0x33, 0x09, 0x34, 0x15, 0x00, 0x27, 0xFF, 0xFF, 0x00, 0x00, 0x75, 0x10, 0x95, 0x04, 0x81, 0x02,
    0x05, 0x01, 0x09, 0x32, 0x09, 0x35, 0x15, 0x00, 0x26, 0xFF, 0x7F, 0x75, 0x10, 0x95, 0x02, 0x81, 0x02,
    0x05, 0x09, 0x19, 0x01, 0x29, 0x10, 0x15, 0x00, 0x25, 0x01, 0x95, 0x10, 0x75, 0x01, 0x81, 0x02,
    0x05, 0x01, 0x09, 0x39, 0x15, 0x01, 0x25, 0x08, 0x75, 0x04, 0x95, 0x01, 0x81, 0x42,
    0xC0, 0xC0};
enum : unsigned { SOUTH = 0x0001, EAST = 0x0002, WEST = 0x0008, NORTH = 0x0010, LB = 0x0040, RB = 0x0080, BACK = 0x0400, START = 0x0800, GUIDE = 0x1000, LSTICK = 0x2000, RSTICK = 0x4000 };

static void Put16(uint8_t* p, unsigned v) { p[0] = uint8_t(v); p[1] = uint8_t(v >> 8); }

// Sticks rest a little off centre and jitter there, which would send the phone a steady stream of
// tiny movements. A small round dead zone (8 %) keeps them still; beyond it the range is stretched
// back to full, so small movements still start at zero. Values -32768..32767, y up.
static void Stick(int x, int y, uint8_t* out) {
    const double dz = 2600, m = std::sqrt(double(x) * x + double(y) * y);
    double k = m < dz ? 0 : std::min(1.0, (m - dz) / (32767 - dz)) * 32767 / m;
    int sx = std::clamp(int(std::lround(x * k)), -32768, 32767), sy = std::clamp(int(std::lround(-y * k)), -32768, 32767);   // HID: down is positive
    Put16(out, unsigned(sx + 0x8000));
    Put16(out + 2, unsigned(sy + 0x8000));
}

// One 15-byte input report from an XInput state.
static void FromXInput(const XINPUT_GAMEPAD& g, uint8_t* r) {
    Stick(g.sThumbLX, g.sThumbLY, r);
    Stick(g.sThumbRX, g.sThumbRY, r + 4);
    Put16(r + 8, g.bLeftTrigger * 32767u / 255);
    Put16(r + 10, g.bRightTrigger * 32767u / 255);
    const std::pair<WORD, unsigned> map[] = {
        {XINPUT_GAMEPAD_A, SOUTH}, {XINPUT_GAMEPAD_B, EAST}, {XINPUT_GAMEPAD_X, WEST}, {XINPUT_GAMEPAD_Y, NORTH},
        {XINPUT_GAMEPAD_LEFT_SHOULDER, LB}, {XINPUT_GAMEPAD_RIGHT_SHOULDER, RB}, {XINPUT_GAMEPAD_BACK, BACK},
        {XINPUT_GAMEPAD_START, START}, {XINPUT_GAMEPAD_LEFT_THUMB, LSTICK}, {XINPUT_GAMEPAD_RIGHT_THUMB, RSTICK}};
    unsigned b = 0;
    for (auto& [bit, value] : map) if (g.wButtons & bit) b |= value;
    Put16(r + 12, b);
    bool up = g.wButtons & XINPUT_GAMEPAD_DPAD_UP, down = g.wButtons & XINPUT_GAMEPAD_DPAD_DOWN;
    bool left = g.wButtons & XINPUT_GAMEPAD_DPAD_LEFT, right = g.wButtons & XINPUT_GAMEPAD_DPAD_RIGHT;
    r[14] = up ? (left ? 8 : right ? 2 : 1) : down ? (left ? 6 : right ? 4 : 5) : left ? 7 : right ? 3 : 0;
}

// PlayStation controllers (DualShock 4, DualSense) send their own reports. Two layouts exist:
// DualShock style: sticks, buttons x3, triggers. DualSense full: sticks, triggers, counter, buttons x3.
static bool FromPlayStation(const uint8_t* d, int n, bool dualsense, uint8_t* r) {
    int o;
    bool full;
    if (d[0] == 0x01) { o = 1; full = dualsense && n >= 64; }      // USB, or Bluetooth before the full mode
    else if (d[0] == 0x11 && !dualsense) { o = 3; full = false; }  // DualShock 4 over Bluetooth
    else if (d[0] == 0x31 && dualsense) { o = 2; full = true; }    // DualSense over Bluetooth
    else return false;
    if (n < o + 10) return false;
    int b0 = full ? o + 7 : o + 4, l2 = full ? o + 4 : o + 7;
    uint8_t buttons0 = d[b0], buttons1 = d[b0 + 1], buttons2 = d[b0 + 2];
    auto axis = [&](int i) { return (int(d[o + i]) - 128) * 256; };
    Stick(axis(0), -axis(1), r);                 // PlayStation sticks report down as positive already
    Stick(axis(2), -axis(3), r + 4);
    Put16(r + 8, d[l2] * 32767u / 255);
    Put16(r + 10, d[l2 + 1] * 32767u / 255);
    unsigned b = 0;
    if (buttons0 & 0x20) b |= SOUTH;     // cross
    if (buttons0 & 0x40) b |= EAST;      // circle
    if (buttons0 & 0x10) b |= WEST;      // square
    if (buttons0 & 0x80) b |= NORTH;     // triangle
    if (buttons1 & 0x01) b |= LB;
    if (buttons1 & 0x02) b |= RB;
    if (buttons1 & 0x10) b |= BACK;      // share / create
    if (buttons1 & 0x20) b |= START;     // options
    if (buttons1 & 0x40) b |= LSTICK;
    if (buttons1 & 0x80) b |= RSTICK;
    if (buttons2 & 0x01) b |= GUIDE;     // PS button
    Put16(r + 12, b);
    int hat = buttons0 & 0x0f;           // 0 = up, clockwise, 8 = none
    r[14] = hat < 8 ? uint8_t(hat + 1) : 0;
    return true;
}

namespace {
struct PsPad {
    wstring path;
    HANDLE h = INVALID_HANDLE_VALUE;
    bool dualsense = false;
    std::thread reader;
    std::atomic<bool> alive{true};
    std::mutex m;
    uint8_t report[15]{};
    bool fresh = false;
};
}

static std::vector<std::unique_ptr<PsPad>> FindPlayStation(std::vector<std::unique_ptr<PsPad>>& known) {
    std::vector<std::unique_ptr<PsPad>> found;
    GUID hid;
    HidD_GetHidGuid(&hid);
    HDEVINFO set = SetupDiGetClassDevsW(&hid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) return found;
    SP_DEVICE_INTERFACE_DATA it{sizeof it};
    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(set, nullptr, &hid, i, &it); i++) {
        DWORD size = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &it, nullptr, 0, &size, nullptr);
        std::vector<BYTE> buf(size);
        auto* detail = (SP_DEVICE_INTERFACE_DETAIL_DATA_W*)buf.data();
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (!SetupDiGetDeviceInterfaceDetailW(set, &it, detail, size, nullptr, nullptr)) continue;
        wstring path = detail->DevicePath;
        bool have = false;
        for (auto& k : known) if (k->path == path) have = true;
        if (have) continue;
        HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) continue;
        HIDD_ATTRIBUTES a{sizeof a};
        bool sony = HidD_GetAttributes(h, &a) && a.VendorID == 0x054C;
        bool ds4 = sony && (a.ProductID == 0x05C4 || a.ProductID == 0x09CC || a.ProductID == 0x0BA0);
        bool ds5 = sony && (a.ProductID == 0x0CE6 || a.ProductID == 0x0DF2);
        if (!ds4 && !ds5) { CloseHandle(h); continue; }
        auto p = std::make_unique<PsPad>();
        p->path = path;
        p->h = h;
        p->dualsense = ds5;
        found.push_back(std::move(p));
    }
    SetupDiDestroyDeviceInfoList(set);
    return found;
}

void Gamepads::Start(Phone& p) { phone = &p; running = true; thread = std::thread([this] { Run(); }); }
void Gamepads::Stop() { running = false; if (thread.joinable()) thread.join(); }

void Gamepads::Run() {
    // Slots 0-3: XInput (Xbox style), 4-7: PlayStation. scrcpy's ids for game controllers start at 3.
    struct Slot { bool here = false, open = false; int session = -1; DWORD packet = ~0u; uint8_t last[15]{}; } slots[8];
    std::vector<std::unique_ptr<PsPad>> ps;
    double nextScan = 0;
    while (running) {
        bool on = GetSettings().gamepad && phone->CanControl();
        int session = phone->SessionNumber(), count = 0;
        // Asking for empty slots is slow, so they are only checked once a second.
        bool scan = NowMs() > nextScan;
        if (scan) {
            nextScan = NowMs() + 1000;
            for (size_t i = 0; i < ps.size();)
                if (!ps[i]->alive) { ps[i]->reader.join(); CloseHandle(ps[i]->h); ps.erase(ps.begin() + i); } else i++;
            for (auto& p : FindPlayStation(ps)) {
                if (ps.size() >= 4) { CloseHandle(p->h); continue; }
                PsPad* pad = p.get();
                pad->reader = std::thread([pad] {
                    uint8_t buf[128];
                    for (DWORD n; ReadFile(pad->h, buf, sizeof buf, &n, nullptr) && n;) {
                        uint8_t r[15];
                        if (!FromPlayStation(buf, (int)n, pad->dualsense, r)) continue;
                        std::lock_guard l(pad->m);
                        memcpy(pad->report, r, sizeof r);
                        pad->fresh = true;
                    }
                    pad->alive = false;
                });
                Log("PlayStation controller found (%s)", pad->dualsense ? "DualSense" : "DualShock 4");
                ps.push_back(std::move(p));
            }
        }
        for (int i = 0; i < 8; i++) {
            Slot& s = slots[i];
            uint16_t id = uint16_t(3 + i);
            uint8_t r[15];
            bool changed = false;
            if (i < 4) {
                XINPUT_STATE st{};
                if (s.here || scan) s.here = XInputGetState(i, &st) == ERROR_SUCCESS;
                if (s.here && st.dwPacketNumber != s.packet) { s.packet = st.dwPacketNumber; FromXInput(st.Gamepad, r); changed = true; }
            } else {
                PsPad* pad = size_t(i - 4) < ps.size() ? ps[i - 4].get() : nullptr;
                s.here = pad && pad->alive;
                if (s.here) { std::lock_guard l(pad->m); if (pad->fresh) { memcpy(r, pad->report, sizeof r); pad->fresh = false; changed = true; } }
            }
            count += s.here;
            if (s.open && (!s.here || !on || s.session != session)) {
                if (s.session == session && phone->CanControl()) phone->UhidDestroy(id);
                s.open = false;
            }
            if (!s.here || !on) continue;
            if (!s.open) {
                phone->UhidCreate(id, 0x045e, 0x028e, "Microsoft X-Box 360 Pad", DESCRIPTOR);
                s.open = true;
                s.session = session;
                s.packet = ~0u;
                memset(s.last, 0xff, sizeof s.last);
                Log("controller %d sent to the phone", i + 1);
            }
            if (changed && memcmp(r, s.last, sizeof r)) { phone->UhidInput(id, r, sizeof r); memcpy(s.last, r, sizeof r); }
        }
        connected = count;
        Sleep(count && on ? 4 : 100);
    }
    for (int i = 0; i < 8; i++)
        if (slots[i].open && phone->CanControl()) phone->UhidDestroy(uint16_t(3 + i));
    for (auto& p : ps) { CancelIoEx(p->h, nullptr); CloseHandle(p->h); p->h = INVALID_HANDLE_VALUE; }
    for (auto& p : ps) if (p->reader.joinable()) p->reader.join();
}
