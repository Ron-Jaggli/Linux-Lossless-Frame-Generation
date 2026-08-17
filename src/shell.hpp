#pragma once

#include <atomic>
#include <thread>

namespace lsfg {

struct LiveSettings;
struct LiveStats;

// Interactive prompt on stdin. Drives the same LiveSettings the control
// socket and Qt panel use, so every front-end stays consistent. Runs on its
// own thread because reading stdin blocks; the render loop picks up changes
// on its next iteration.
class Shell {
public:
    ~Shell();
    void start(LiveSettings& settings, LiveStats& stats);
    void stop();

private:
    void run();
    void handle(const std::string& line);
    void printStatus() const;
    void printStats() const;
    static void printHelp();

    std::thread thread_;
    std::atomic<bool> running_{false};
    LiveSettings* s_ = nullptr;
    LiveStats* st_ = nullptr;
};

} // namespace lsfg
