// Connection to the phone: finds it, starts scrcpy's server on it and reads its streams.
#pragma once
#include "common.h"

struct TouchPoint { int id; float x, y; };   // 0..1 in the phone's natural (upright) orientation
struct PhoneEntry { string serial, name; bool wireless; };

enum class PhoneState { Starting, NoPhone, NoDebugging, NoDriver, Unauthorized, Offline, Connecting, Live, Failed };

class Phone {
public:
    // Called from worker threads.
    std::function<void(Packet&&)> onVideo;                          // one H.264 access unit
    std::function<void(int64_t pts, const int16_t* pcm, int frames)> onAudio;   // 48 kHz stereo
    std::function<void(const std::vector<TouchPoint>&)> onTouch;    // all fingers currently down
    std::function<void(bool live)> onSession;

    void Start();
    void Stop();
    void Restart();                 // reconnect with the current settings

    PhoneState State() const { return state; }
    string Name();                  // model, or the USB name while debugging is still off
    string Problem();               // last error in plain words
    string FocusedApp();

    // Control. Positions are in video pixels of the current video size.
    enum Action { Down = 0, Up = 1, Move = 2 };
    void Touch(Action a, int64_t id, int x, int y, int videoW, int videoH);
    void Scroll(int x, int y, int videoW, int videoH, float dy);
    void Key(int androidKeycode);
    void Text(const string& utf8);
    void BackOrWake();
    void ScreenPower(bool on);
    // Virtual HID devices on the phone (used for game controllers).
    void UhidCreate(uint16_t id, uint16_t vendor, uint16_t product, const string& name, const std::vector<uint8_t>& descriptor);
    void UhidInput(uint16_t id, const uint8_t* data, uint16_t size);
    void UhidDestroy(uint16_t id);
    int SessionNumber() const { return sessions; }

    // Wireless: keeps the phone reachable over Wi-Fi after the cable is unplugged.
    string GoWireless();            // "" when it worked, otherwise a reason key
    string Pair(const string& address, const string& code);   // Android 11+: pairing code from the phone
    std::vector<PhoneEntry> Phones();                         // every phone adb can use right now
    string Serial();
    string AppLabel(const string& package);                   // the name the phone shows, "" if unknown
    string DriverBrand();                                     // "samsung" or "other" while the driver is missing
    void EndWireless();
    bool Wireless();
    bool CanControl() const { return controlSock != INVALID_SOCKET; }

    string Shell(const string& command, int timeoutMs = 4000);

private:
    void Run();
    bool Session(const string& serial);
    void ReadTouches(const string& serial);
    void PollStatus(const string& serial);
    void ClockSync(const string& serial);
    void Send(const std::vector<uint8_t>& msg);
    void CloseSockets();
    wstring Adb(const string& serial, const string& args) const;

    std::thread thread;
    std::atomic<bool> running{false}, alive{false}, restart{false};
    std::atomic<int> sessions{0};
    std::atomic<double> lastInput{0};                // last touch or button on the phone
    std::atomic<PhoneState> state{PhoneState::Starting};
    std::atomic<SOCKET> videoSock{INVALID_SOCKET}, audioSock{INVALID_SOCKET}, controlSock{INVALID_SOCKET};
    std::mutex textLock, sendLock;
    string name, problem, focusedApp, currentSerial;
    std::vector<PhoneEntry> phones;
    std::map<string, string> names;              // serial -> model, asked once
    std::map<string, string> labels;             // package -> app name
    string driverBrand;
};

// Name of a phone Windows sees on USB, even when debugging is off (for example "Galaxy S24").
string UsbPhoneName();
