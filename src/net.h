// Network helpers: OBS remote control, the OBS dock, update checks.
#pragma once
#include "common.h"

// --- small JSON reading (enough for OBS and GitHub answers) ----------------------------------
string JsonRaw(const string& json, const string& key, size_t from = 0, size_t* at = nullptr);   // value text, as written
string JsonStr(const string& json, const string& key);                                          // string value, unescaped
std::vector<string> JsonAll(const string& json, const string& key);                             // every string value of a key

// --- OBS through obs-websocket (built into OBS 28 and newer) -----------------------------------
// Every call opens its own short connection and blocks: run them off the window thread.
// They return "" or a message key for the panel.
namespace Obs {
string AddSource(int canvasW, int canvasH);
string Scenes(std::vector<string>& names);
string Current(string& scene);
string Show(const string& scene);
}

// --- the control panel as an OBS dock: a small web server for this PC only ----------------------
class DockServer {
public:
    std::function<string()> state;                 // current panel state as JSON
    std::function<void(const string&)> command;    // a panel command
    string page;                                   // the panel itself
    bool Start(const string& token);
    void Stop();
    string Url() const;
private:
    void Run();
    void Serve(SOCKET c);
    SOCKET listener = INVALID_SOCKET;
    int port = 0;
    string token;
    std::thread thread;
    std::atomic<bool> running{false};
};

// --- updates from GitHub releases --------------------------------------------------------------
struct UpdateInfo { string version, setupUrl, sigUrl, notes; };
bool CheckUpdate(UpdateInfo& out);                 // true when a newer version is out
string InstallUpdate(const UpdateInfo& u);         // downloads, checks the signature, starts the installer
bool VerifyFile(const wstring& file, const std::vector<uint8_t>& signature);
