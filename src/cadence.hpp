#pragma once

#include <deque>
#include <mutex>
#include <string>

namespace lsfg {

// Recovers the true source frame rate from the unique/duplicate stream.
// A 23.976 fps video in a 60 Hz browser arrives as ~3:2 pulldown (or, with a
// damage-aware compositor, as sparse uniques at ~41.7 ms spacing); either way
// the interpolator must see 23.976, not 60. Thread-safe: fed from the capture
// thread, read from the main thread.
class CadenceTracker {
public:
    struct Snapshot {
        bool valid = false;
        double source_fps = 0.0;   // recovered unique-frame rate
        double dup_ratio = 0.0;    // duplicates / total frames in window
        std::string pattern;       // "3:2 pulldown", "steady", "irregular", ...
    };

    void onFrame(double t, bool unique);
    void reset();
    Snapshot snapshot();

private:
    static constexpr size_t WINDOW = 48;

    std::mutex mutex_;
    std::deque<double> unique_times_;
    std::deque<int> dup_runs_; // duplicates observed before each unique
    int current_run_ = 0;
    uint64_t win_total_ = 0, win_dups_ = 0;
};

} // namespace lsfg
