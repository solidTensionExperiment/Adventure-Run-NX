// platform/clock_policy.h - when the CPU's or the GPU's clock goes up or down in handheld mode (clocks_switch.cpp).
// Only the decision, without the console: hosttest/clock_policy_test.cpp plays loads to it.
#pragma once

#include <algorithm>
#include <vector>

namespace bar::nx {

class ClockGovernor {
public:
    static constexpr double kHigh = 0.90;           // as good as not enough
    static constexpr double kFull = 0.98;
    static constexpr double kLow = 0.60;            // more than is needed,
    static constexpr double kLowAfter = 0.78;       // unless the next clock down would be this busy
    static constexpr double kRaiseAfter = 3.0, kRaiseFullAfter = 2.0;       // seconds
    static constexpr double kLowerAfter = 45.0;
    // After a change in Video > More Options, until nothing has moved for kStable seconds of a race.
    static constexpr double kWatchRaiseAfter = 1.0, kWatchLowerAfter = 12.0, kStable = 15.0;
    static constexpr double kSettle = 1.0;          // the load after a change of clock is that of before for a moment

    // `steps` in MHz, rising; `start` the one that is set now or the nearest above it.
    void reset(std::vector<double> steps, double start) {
        steps_ = std::move(steps);
        level_ = 0;
        while (level_ + 1 < (int)steps_.size() && steps_[level_] < start - 1.0) level_++;
        floor_ = race_level_ = 0;
        high_ = full_ = low_ = settle_ = stable_ = 0.0;
        driving_ = watching_ = lowered_ = false;
    }

    int level() const { return level_; }
    double mhz() const { return steps_.empty() ? 0.0 : steps_[level_]; }
    bool watching() const { return watching_; }

    // The player changed what the picture costs: what was learned before is void.
    void watch() {
        watching_ = true;
        stable_ = high_ = full_ = low_ = 0.0;
        floor_ = race_level_ = 0;
        lowered_ = false;
    }

    // `load` 0 to 1, or negative when it is not known: then nothing is lowered. True when the clock is to change.
    bool tick(double load, bool driving, double seconds) {
        if (steps_.empty()) return false;
        const int before = level_;
        if (driving != driving_) {
            driving_ = driving;
            high_ = full_ = low_ = 0.0;
            // A pause is not the end of a race: the caller says `driving` for that too.
            if (driving) {
                floor_ = 0;
                lowered_ = false;
                level_ = std::max(level_, race_level_);     // the last one needed this much
            }
        }
        if (settle_ > 0.0) {
            settle_ -= seconds;
        } else if (load >= 0.0) {
            high_ = load >= kHigh ? high_ + seconds : std::max(0.0, high_ - 2.0 * seconds);
            full_ = load >= kFull ? full_ + seconds : 0.0;
            const bool room = level_ > 0 && load <= kLow && load * steps_[level_] / steps_[level_ - 1] <= kLowAfter;
            low_ = room ? low_ + seconds : std::max(0.0, low_ - 3.0 * seconds);
            const bool raise = watching_ ? high_ >= kWatchRaiseAfter : high_ >= kRaiseAfter || full_ >= kRaiseFullAfter;
            if (raise && level_ + 1 < (int)steps_.size()) {
                level_++;
                // Down and up again in one race: from here on it stays up until the race is over.
                if (lowered_) floor_ = std::max(floor_, level_);
            } else if (driving && level_ > floor_ && low_ >= (watching_ ? kWatchLowerAfter : kLowerAfter)) {
                level_--;
                lowered_ = true;
            }
        }
        if (driving) race_level_ = level_;
        if (level_ != before) {
            high_ = full_ = low_ = stable_ = 0.0;
            settle_ = kSettle;
            return true;
        }
        if (watching_ && driving && load >= 0.0 && settle_ <= 0.0 && high_ == 0.0 && low_ == 0.0) {
            stable_ += seconds;
        } else if (watching_ && driving && load >= kHigh && level_ + 1 == (int)steps_.size()) {
            stable_ += seconds;         // nothing left to raise
        }
        if (stable_ >= kStable) watching_ = false;
        return false;
    }

private:
    std::vector<double> steps_;
    int level_ = 0, floor_ = 0, race_level_ = 0;
    double high_ = 0.0, full_ = 0.0, low_ = 0.0, settle_ = 0.0, stable_ = 0.0;
    bool driving_ = false, watching_ = false, lowered_ = false;
};

}
