// Keeps the last seconds of the phone's original stream in memory for clips and instant replays.
#pragma once
#include "common.h"

struct ReplayCut {
    std::vector<std::shared_ptr<Packet>> video;   // starts at a key frame
    int64_t from = 0, to = 0;                     // wanted range, phone clock
    std::vector<int16_t> audio;                   // the wanted range, 48 kHz stereo
};

class ReplayBuffer {
public:
    void AddVideo(const std::shared_ptr<Packet>& p);
    void AddAudio(int64_t pts, const int16_t* pcm, int frames);
    void Clear();
    size_t Bytes() { std::lock_guard l(lock); return bytes; }
    ReplayCut Cut(double seconds);
    // Writes an MP4 without re-encoding the picture. Returns the path, or "" on failure. Runs on the caller's thread.
    static wstring SaveMp4(const ReplayCut& cut);
private:
    struct Sound { int64_t pts; std::vector<int16_t> pcm; };
    std::mutex lock;
    std::deque<std::shared_ptr<Packet>> video;
    std::deque<Sound> audio;
    size_t bytes = 0;
};
