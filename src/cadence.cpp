#include "cadence.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace lsfg {

void CadenceTracker::onFrame(double t, bool unique) {
    std::lock_guard lock(mutex_);
    win_total_++;
    if (!unique) {
        win_dups_++;
        current_run_++;
        return;
    }
    unique_times_.push_back(t);
    dup_runs_.push_back(current_run_);
    current_run_ = 0;
    if (unique_times_.size() > WINDOW) {
        unique_times_.pop_front();
        dup_runs_.pop_front();
    }
    // keep the dup ratio windowed too, roughly aligned with WINDOW uniques
    if (win_total_ > WINDOW * 4) {
        win_total_ /= 2;
        win_dups_ /= 2;
    }
}

void CadenceTracker::reset() {
    std::lock_guard lock(mutex_);
    unique_times_.clear();
    dup_runs_.clear();
    current_run_ = 0;
    win_total_ = win_dups_ = 0;
}

CadenceTracker::Snapshot CadenceTracker::snapshot() {
    std::lock_guard lock(mutex_);
    Snapshot s;
    if (unique_times_.size() < 8)
        return s;

    // Median inter-unique interval is robust against delivery jitter and the
    // uneven spacing inherent to pulldown (a 3:2 stream alternates ~50/33 ms;
    // the *pair* average is what matters, so use total span / count as the
    // rate and the median only to reject outliers).
    double span = unique_times_.back() - unique_times_.front();
    if (span <= 0)
        return s;
    s.source_fps = double(unique_times_.size() - 1) / span;
    s.dup_ratio = win_total_ ? double(win_dups_) / double(win_total_) : 0.0;
    s.valid = true;

    // Name the repaint pattern from the duplicate-run sequence (skip the
    // oldest entry, whose run count predates the window).
    std::vector<int> runs(dup_runs_.begin() + 1, dup_runs_.end());
    if (runs.size() >= 8) {
        int lo = *std::min_element(runs.begin(), runs.end());
        int hi = *std::max_element(runs.begin(), runs.end());
        bool alternating = hi == lo + 1;
        if (alternating) {
            for (size_t i = 1; i < runs.size(); i++) {
                if (runs[i] == runs[i - 1]) {
                    alternating = false;
                    break;
                }
            }
        }
        if (lo == hi) {
            if (lo == 0)
                s.pattern = "steady (every frame unique)";
            else
                s.pattern = std::to_string(lo + 1) + ":" + std::to_string(lo + 1) +
                            " repaint";
        } else if (alternating) {
            // runs of {1,2} duplicates = frames shown 2,3 times = 3:2 pulldown
            s.pattern = std::to_string(hi + 1) + ":" + std::to_string(lo + 1) +
                        " pulldown";
        } else {
            s.pattern = "irregular";
        }
    } else {
        s.pattern = "measuring";
    }
    return s;
}

} // namespace lsfg
