// Game controllers on the PC show up on the phone as real controllers.
#pragma once
#include "phone.h"

class Gamepads {
public:
    void Start(Phone& p);
    void Stop();
    int Connected() const { return connected; }

private:
    void Run();
    Phone* phone = nullptr;
    std::thread thread;
    std::atomic<bool> running{false};
    std::atomic<int> connected{0};
};
