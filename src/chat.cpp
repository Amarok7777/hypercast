#include "chat.h"

// Commands: a grid cell such as "b3" taps it, "hold b3" presses it for a second,
// "up", "down", "left" and "right" swipe. "!" in front is allowed. Nothing else is accepted,
// so chat cannot type text, go home or open other apps.
bool ChatPlays::Parse(string t, string& c) {
    for (auto& ch : t) ch = (char)tolower((unsigned char)ch);
    t = Trim(t);
    if (!t.empty() && t[0] == '!') t = t.substr(1);
    if (t.rfind("tap ", 0) == 0) t = t.substr(4);
    bool hold = t.rfind("hold ", 0) == 0;
    if (hold) t = t.substr(5);
    Settings s = GetSettings();
    if (s.chatSwipe && (t == "up" || t == "down" || t == "left" || t == "right")) { c = t; return true; }
    if (t.size() < 2 || t.size() > 3 || t[0] < 'a' || t[0] >= 'a' + columns) return false;
    int row = atoi(t.c_str() + 1);
    if (row < 1 || row > rows || std::to_string(row) != t.substr(1)) return false;
    c = (hold ? "hold " : "") + t;
    return true;
}

void ChatPlays::Start(const string& channel, const string& server) {
    Stop();
    running = true;
    {
        std::lock_guard l(lock);
        app = phone.FocusedApp();
        votes.clear();
        queue.clear();
        status = "Connecting to #" + channel;
    }
    thread = std::thread([this, channel, server] { Run(channel, server); });
}

void ChatPlays::Stop() {
    running = false;
    SOCKET s = sock.exchange(INVALID_SOCKET);
    if (s != INVALID_SOCKET) { shutdown(s, SD_BOTH); closesocket(s); }
    if (thread.joinable()) thread.join();
    engine.SetChat({});
}

string ChatPlays::Status() { std::lock_guard l(lock); return running ? status : ""; }

void ChatPlays::Run(string channel, string server) {
    for (auto& ch : channel) ch = (char)tolower((unsigned char)ch);
    if (!channel.empty() && channel[0] == '#') channel = channel.substr(1);
    size_t colon = server.rfind(':');
    string host = server.substr(0, colon), port = colon == string::npos ? "6667" : server.substr(colon + 1);
    double nextTry = 0;
    while (running) {
        if (NowMs() < nextTry) { Sleep(200); continue; }
        nextTry = NowMs() + 5000;
        addrinfo hints{}, *res = nullptr;
        hints.ai_socktype = SOCK_STREAM;
        if (getaddrinfo(host.c_str(), port.c_str(), &hints, &res) || !res) { std::lock_guard l(lock); status = "Chat server not reachable"; continue; }
        SOCKET s = socket(res->ai_family, SOCK_STREAM, 0);
        DWORD timeout = 500;
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (char*)&timeout, sizeof timeout);
        bool ok = connect(s, res->ai_addr, (int)res->ai_addrlen) == 0;
        freeaddrinfo(res);
        if (!ok) { closesocket(s); std::lock_guard l(lock); status = "Chat server not reachable"; continue; }
        sock = s;
        // Read-only guest login: no password, nothing is ever sent to the chat.
        // Tags tell who is a moderator, VIP or subscriber.
        string hello = "CAP REQ :twitch.tv/tags\r\nNICK justinfan" + std::to_string(10000 + GetTickCount() % 80000) + "\r\nJOIN #" + channel + "\r\n";
        send(s, hello.data(), (int)hello.size(), 0);
        string buf;
        char tmp[4096];
        while (running) {
            int n = recv(s, tmp, sizeof tmp, 0);
            if (n == 0 || (n < 0 && WSAGetLastError() != WSAETIMEDOUT)) break;
            if (n > 0) buf.append(tmp, n);
            for (size_t e; (e = buf.find("\r\n")) != string::npos; buf.erase(0, e + 2)) {
                string line = buf.substr(0, e);
                if (line.rfind("PING", 0) == 0) { string pong = "PONG" + line.substr(4) + "\r\n"; send(s, pong.data(), (int)pong.size(), 0); }
                else if (line.find(" 366 ") != string::npos) { std::lock_guard l(lock); status = "Chat plays! Type a cell like b3"; }
                // "@badges=moderator/1,...;... :user!user@user.tmi.twitch.tv PRIVMSG #channel :text"
                string tags;
                if (line[0] == '@') { size_t sp = line.find(' '); tags = line.substr(1, sp - 1); line = line.substr(sp + 1); }
                size_t p = line.find(" PRIVMSG #");
                if (p != string::npos && line[0] == ':') {
                    size_t m = line.find(" :", p);
                    size_t b = tags.find("badges="), e = tags.find(';', b);
                    string badges = b == string::npos ? "" : tags.substr(b, e - b);
                    int rank = badges.find("broadcaster") != string::npos || badges.find("moderator") != string::npos ? 3
                             : badges.find("vip") != string::npos ? 2 : badges.find("subscriber") != string::npos || badges.find("founder") != string::npos ? 1 : 0;
                    if (m != string::npos) Handle(line.substr(1, line.find('!') - 1), line.substr(m + 2), rank);
                }
            }
            Act("");                 // runs the votes and the queue, also when chat is quiet
        }
        SOCKET mine = sock.exchange(INVALID_SOCKET);
        if (mine != INVALID_SOCKET) closesocket(mine);
        if (running) { std::lock_guard l(lock); status = "Chat connection lost, trying again"; }
    }
}

void ChatPlays::Handle(const string& user, string text, int rank) {
    Settings s = GetSettings();
    string t = Trim(text);
    for (auto& ch : t) ch = (char)tolower((unsigned char)ch);
    if (rank >= 3 && (t == "!pause" || t == "!resume" || t == "!weiter")) {   // moderators stop and start the game
        std::lock_guard l(lock);
        paused = t == "!pause";
        status = paused ? "Paused by a moderator" : "Chat plays! Type a cell like b3";
        votes.clear();
        queue.clear();
        return;
    }
    int need = s.chatWho == 2 ? 2 : s.chatWho == 1 ? 1 : 0;
    string c;
    if (rank < need || !Parse(text, c)) return;
    std::lock_guard l(lock);
    double now = NowMs();
    if (paused || now - lastByUser[user] < std::max(0, s.chatCooldown) * 1000.0) return;
    lastByUser[user] = now;
    if (GetSettings().chatMode == 1) votes[c]++;
    else if (queue.size() < 6) queue.push_back(c);
}

void ChatPlays::Act(const string&) {
    Settings s = GetSettings();
    EngineStats st = engine.Stats();
    bool land = st.videoW > st.videoH;
    columns = land ? 8 : 4;
    rows = land ? 4 : 8;
    string todo;
    ChatView view;
    {
        std::lock_guard l(lock);
        double now = NowMs();
        // Chat may only play the app that was open when chat play started.
        string nowApp = phone.FocusedApp();
        bool otherApp = !app.empty() && !nowApp.empty() && nowApp != app;
        if (app.empty()) app = nowApp;
        bool paused = otherApp || this->paused;
        if (otherApp) status = "Paused: another app is open";
        else if (!this->paused && status.rfind("Paused", 0) == 0) status = "Chat plays! Type a cell like b3";
        if (s.chatMode == 1) {
            if (windowEnd <= now) {
                if (!votes.empty() && !paused) {
                    todo = std::max_element(votes.begin(), votes.end(), [](auto& a, auto& b) { return a.second < b.second; })->first;
                }
                votes.clear();
                windowEnd = now + std::max(2, s.chatSeconds) * 1000.0;
            }
        } else if (!queue.empty() && now - lastAction > 800) {
            todo = queue.front();
            queue.pop_front();
            if (paused) todo.clear();
        }
        if (!todo.empty()) lastAction = now;
        view.on = true;
        view.columns = columns;
        view.rows = rows;
        view.status = status;
        if (s.chatMode == 1 && !paused) view.status += Format("  |  %.0f s", std::max(0.0, (windowEnd - now) / 1000));
        std::vector<std::pair<string, int>> v(votes.begin(), votes.end());
        std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.second > b.second; });
        if (v.size() > 4) v.resize(4);
        for (auto& x : v) for (auto& ch : x.first) ch = (char)toupper((unsigned char)ch);
        view.votes = v;
    }
    engine.SetChat(view);
    if (todo.empty() || !phone.CanControl() || !st.videoW) return;

    int w = st.videoW, h = st.videoH;
    auto at = [&](float fx, float fy, Phone::Action a) { phone.Touch(a, -2, int(fx * w), int(fy * h), w, h); };
    if (todo == "up" || todo == "down" || todo == "left" || todo == "right") {
        float dx = todo == "left" ? -1.f : todo == "right" ? 1.f : 0, dy = todo == "up" ? -1.f : todo == "down" ? 1.f : 0;
        at(0.5f - dx * 0.25f, 0.5f - dy * 0.25f, Phone::Down);
        for (int i = 1; i <= 10; i++) { Sleep(25); at(0.5f + dx * (i * 0.05f - 0.25f), 0.5f + dy * (i * 0.05f - 0.25f), Phone::Move); }
        at(0.5f + dx * 0.25f, 0.5f + dy * 0.25f, Phone::Up);
        return;
    }
    bool hold = todo.rfind("hold ", 0) == 0;
    string cell = hold ? todo.substr(5) : todo;
    float fx = (cell[0] - 'a' + 0.5f) / columns, fy = (atoi(cell.c_str() + 1) - 0.5f) / rows;
    at(fx, fy, Phone::Down);
    Sleep(hold ? 1000 : 60);
    at(fx, fy, Phone::Up);
}
