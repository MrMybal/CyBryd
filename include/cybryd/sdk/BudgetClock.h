// CyBryd - BudgetClock.h
// The time limit of a call, for a runtime whose engine calls it back every few steps of a script. Reading the clock at
// each step would cost more than the step; reading it once every so many lets a script run far past its limit when a
// step is long (it sorts or copies something large). The pace follows the steps: rare readings when they are short,
// frequent ones when they are long.
//
// Copyright (c) 2026 MrMybal CyberAlien - MIT License
#pragma once

#include "cybryd/core/Config.h"

#include <algorithm>
#include <chrono>

namespace cybryd {

class BudgetClock {
public:
    using Clock = std::chrono::steady_clock;

    /// `most`: the most steps between two readings.
    explicit BudgetClock(u32 most = 128) noexcept : most_(std::max(most, 1u)), every_(first()), left_(every_) {}

    void start(u64 limitUs) noexcept {
        const Clock::time_point now = Clock::now();
        start(now, now + std::chrono::microseconds(limitUs));
    }
    void start(Clock::time_point now, Clock::time_point deadline) noexcept {
        last_ = now;
        deadline_ = deadline;
        every_ = std::min(every_, first());
        left_ = every_;
    }

    /// Counts a step. True once the time is over, as far as it knows.
    [[nodiscard]] bool step() noexcept { return --left_ == 0 && read(); }

    /// Reads the clock, and sets the pace from the time the last steps took.
    [[nodiscard]] bool read() noexcept {
        const Clock::time_point now = Clock::now();
        const auto took = now - last_;
        last_ = now;
        if (took > std::chrono::microseconds(200)) {
            every_ = std::max(every_ / 8, 1u);
        } else if (took < std::chrono::microseconds(50)) {
            every_ = std::min(every_ * 2, most_);
        }
        left_ = every_;
        return now > deadline_;
    }

    /// The next step reads the clock: something long was done.
    void hurry() noexcept { left_ = 1; }

    /// Time that is not the script's (stopped in the debugger).
    void pause(Clock::duration time) noexcept {
        deadline_ += time;
        last_ += time;
    }

    /// Steps between two readings, for an engine that counts them itself.
    [[nodiscard]] u32 every() const noexcept { return every_; }

private:
    [[nodiscard]] u32 first() const noexcept { return std::min(most_, std::max(most_ / 8, 1u)); }

    u32 most_;
    u32 every_;
    u32 left_;
    Clock::time_point last_{};
    Clock::time_point deadline_{};
};

} // namespace cybryd
