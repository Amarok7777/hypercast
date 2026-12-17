// Phone sound on the PC with a small, self-adjusting buffer.
#pragma once
#include "common.h"

class AudioOut {
public:
    void Start();
    void Stop();
    void Push(const int16_t* pcm, int frames);                       // live, 48 kHz stereo
    void PlayReplay(std::vector<int16_t> pcm, float speed);          // slowed down, live is ducked
    void StopReplay();
private:
    void Run();
    std::thread thread;
    std::atomic<bool> running{false};
    std::mutex lock;
    std::deque<float> fifo;           // interleaved
    std::vector<int16_t> replay;
    double replayPos = 0, replaySpeed = 0;
};
