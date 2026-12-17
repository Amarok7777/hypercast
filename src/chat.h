// "Chat plays": viewers in a Twitch chat tap and swipe on the phone.
#pragma once
#include "common.h"
#include "engine.h"
#include "phone.h"

class ChatPlays {
public:
    ChatPlays(Phone& p, Engine& e) : phone(p), engine(e) {}
    void Start(const string& channel, const string& server = "irc.chat.twitch.tv:6667");
    void Stop();
    bool On() const { return running; }
    string Status();

private:
    void Run(string channel, string server);
    void Handle(const string& user, string text, int rank);
    void Act(const string& command);
    bool Parse(string text, string& command);

    Phone& phone;
    Engine& engine;
    std::thread thread;
    std::atomic<bool> running{false};
    std::atomic<SOCKET> sock{INVALID_SOCKET};
    std::mutex lock;
    string status, app;
    std::map<string, int> votes;
    std::map<string, double> lastByUser;
    std::deque<string> queue;
    double windowEnd = 0, lastAction = 0;
    bool paused = false;                         // a moderator wrote !pause
    int columns = 4, rows = 8;
};
