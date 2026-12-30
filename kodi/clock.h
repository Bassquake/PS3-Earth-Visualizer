// How long the track that is on still goes on.
//
// Kodi does not tell its visualizations. It does tell remote controls, so this asks as one: with JSON-RPC over TCP, to port 9090
// of this computer. That is there unless the user turned off "Allow remote control from applications on this system".

#pragma once

#include <atomic>
#include <mutex>
#include <string>
#include <thread>

class Clock
{
public:
    static constexpr float Unknown = 1e9f;

    ~Clock() { stop(); }
    void start();
    void stop();
    float left() const;   // in seconds, or Unknown

private:
    void work();
    void read(std::string& received);

    std::thread thread;
    std::atomic<bool> quitting = false;
    mutable std::mutex mutex;   // for the rest
    bool known = false, playing = false;
    double remaining = 0;
    unsigned long long when = 0;   // it was that
};
