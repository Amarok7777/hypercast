#include "gamepad.h"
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

static void Put16(uint8_t* p, unsigned v) { p[0] = uint8_t(v); p[1] = uint8_t(v >> 8); }

// One 15-byte input report from an XInput state.
static void Report(const XINPUT_GAMEPAD& g, uint8_t* r) {
    auto x = [](SHORT v) { return unsigned(int(v) + 0x8000); };
    auto y = [](SHORT v) { return unsigned(std::min(-int(v), 32767) + 0x8000); };   // HID: down is positive
    Put16(r + 0, x(g.sThumbLX));
    Put16(r + 2, y(g.sThumbLY));
    Put16(r + 4, x(g.sThumbRX));
    Put16(r + 6, y(g.sThumbRY));
    Put16(r + 8, g.bLeftTrigger * 32767u / 255);
    Put16(r + 10, g.bRightTrigger * 32767u / 255);
    const std::pair<WORD, unsigned> map[] = {
        {XINPUT_GAMEPAD_A, 0x0001}, {XINPUT_GAMEPAD_B, 0x0002}, {XINPUT_GAMEPAD_X, 0x0008}, {XINPUT_GAMEPAD_Y, 0x0010},
        {XINPUT_GAMEPAD_LEFT_SHOULDER, 0x0040}, {XINPUT_GAMEPAD_RIGHT_SHOULDER, 0x0080}, {XINPUT_GAMEPAD_BACK, 0x0400},
        {XINPUT_GAMEPAD_START, 0x0800}, {XINPUT_GAMEPAD_LEFT_THUMB, 0x2000}, {XINPUT_GAMEPAD_RIGHT_THUMB, 0x4000}};
    unsigned b = 0;
    for (auto& [bit, value] : map) if (g.wButtons & bit) b |= value;
    Put16(r + 12, b);
    bool up = g.wButtons & XINPUT_GAMEPAD_DPAD_UP, down = g.wButtons & XINPUT_GAMEPAD_DPAD_DOWN;
    bool left = g.wButtons & XINPUT_GAMEPAD_DPAD_LEFT, right = g.wButtons & XINPUT_GAMEPAD_DPAD_RIGHT;
    r[14] = up ? (left ? 8 : right ? 2 : 1) : down ? (left ? 6 : right ? 4 : 5) : left ? 7 : right ? 3 : 0;
}

void Gamepads::Start(Phone& p) { phone = &p; running = true; thread = std::thread([this] { Run(); }); }
void Gamepads::Stop() { running = false; if (thread.joinable()) thread.join(); }

void Gamepads::Run() {
    struct Pad { bool here = false, open = false; int session = -1; DWORD packet = ~0u; uint8_t last[15]{}; } pads[XUSER_MAX_COUNT];
    double nextScan = 0;
    while (running) {
        bool on = GetSettings().gamepad && phone->CanControl();
        int session = phone->SessionNumber(), count = 0;
        // Asking for an empty slot is slow, so empty slots are only checked once a second.
        bool scan = NowMs() > nextScan;
        if (scan) nextScan = NowMs() + 1000;
        for (DWORD i = 0; i < XUSER_MAX_COUNT; i++) {
            Pad& p = pads[i];
            uint16_t id = uint16_t(3 + i);                  // scrcpy's ids for game controllers start at 3
            XINPUT_STATE st{};
            if (p.here || scan) p.here = XInputGetState(i, &st) == ERROR_SUCCESS;
            count += p.here;
            if (p.open && (!p.here || !on || p.session != session)) {
                if (p.session == session && phone->CanControl()) phone->UhidDestroy(id);
                p.open = false;
            }
            if (!p.here || !on) continue;
            if (!p.open) {
                phone->UhidCreate(id, 0x045e, 0x028e, "Microsoft X-Box 360 Pad", DESCRIPTOR);
                p.open = true;
                p.session = session;
                p.packet = ~0u;
                memset(p.last, 0xff, sizeof p.last);
                Log("controller %lu sent to the phone", i + 1);
            }
            if (st.dwPacketNumber == p.packet) continue;
            p.packet = st.dwPacketNumber;
            uint8_t r[15];
            Report(st.Gamepad, r);
            if (memcmp(r, p.last, sizeof r)) { phone->UhidInput(id, r, sizeof r); memcpy(p.last, r, sizeof r); }
        }
        connected = count;
        Sleep(count && on ? 4 : 100);
    }
    for (DWORD i = 0; i < XUSER_MAX_COUNT; i++)
        if (pads[i].open && phone->CanControl()) phone->UhidDestroy(uint16_t(3 + i));
}
