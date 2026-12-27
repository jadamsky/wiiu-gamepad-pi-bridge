// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "util.h"
#include <algorithm>
#include <cmath>
#include <deque>
#include <mutex>
#include <string>

// Turns noisy reads of the Wi-Fi chip's clock (TSF) into a smooth clock.
//
// The GamePad compares every media timestamp with its own copy of the TSF and restarts its video
// when they disagree by 1 ms. A read crosses the SDIO bus: about 0.25 ms when idle and up to 20 ms
// under video, with the value taken somewhere in between. So only reads close to the fastest recent
// one are used, and a line is fitted through them (the two crystals run at slightly different rates).
class TsfEstimator {
  public:
    static constexpr int64_t SLACK_US = 150;       // slower than the fastest recent read by this: ignored
    static constexpr int64_t STRANGE_US = 2000;    // a read this far off is suspicious
    static constexpr int64_t STEP_US = 1500;       // corrections above this are applied at once
    static constexpr double SLEW = 100e-6;         // smaller ones are blended in at 100 us per second
    static constexpr size_t SAMPLES = 24, RTTS = 64;

    explicit TsfEstimator(int64_t cached_us = 100) : cached_us_(cached_us) {}

    enum Result { USED, CACHED, SLOW, STRANGE, RESTARTED };

    Result add(int64_t tsf, int64_t before, int64_t after)
    {
        const int64_t rtt = after - before;
        if (rtt < cached_us_)
            return CACHED;
        rtts_.push_back(rtt);
        if (rtts_.size() > RTTS)
            rtts_.pop_front();
        const int64_t limit = *std::min_element(rtts_.begin(), rtts_.end()) + SLACK_US;
        if (rtt > limit)
            return SLOW;

        const int64_t at = before + rtt / 2, offset = tsf - at;
        Result result = USED;
        // On a busy bus the first "fastest" reads can still be slow ones. Once a faster read shows
        // that, drop them, and jump to the better clock instead of blending towards it.
        const size_t before_pruning = samples_.size();
        std::erase_if(samples_, [&](const Sample& s) { return s.rtt > limit; });
        const bool pruned = samples_.size() != before_pruning;
        if (pruned && !samples_.empty())
            fit();
        if (ready())
        {
            const double error = double(offset - base_offset_) - fitted(at);
            residual_ = error;
            if (std::fabs(error) > STRANGE_US)
            {
                // The access point restarting resets the TSF to about zero.
                if (error > -1e6 && ++strange_ < 3)
                    return STRANGE;
                samples_.clear();
                result = RESTARTED;
            }
        }
        strange_ = 0;
        const bool had = !samples_.empty();
        const double previous = had ? correction(at) + fitted(at) : 0;
        if (!had)
        {
            base_offset_ = offset;
            slope_ = level_ = 0;
        }
        samples_.push_back({at, rtt, double(offset - base_offset_)});
        if (samples_.size() > SAMPLES)
            samples_.pop_front();
        fit();
        blend_ = had && !pruned ? previous - fitted(at) : 0;
        if (std::fabs(blend_) > STEP_US)
            blend_ = 0;
        blend_at_ = at;
        return result;
    }

    bool ready() const { return !samples_.empty(); }
    size_t count() const { return samples_.size(); }
    double drift_ppm() const { return slope_ * 1e6; }
    double residual_us() const { return residual_; }
    int64_t fastest_us() const
    {
        return rtts_.empty() ? 0 : *std::min_element(rtts_.begin(), rtts_.end());
    }

    // The TSF at a CLOCK_MONOTONIC_RAW instant.
    int64_t at(int64_t raw) const
    {
        return raw + base_offset_ + std::llround(fitted(raw) + correction(raw));
    }

  private:
    struct Sample {
        int64_t at, rtt;
        double offset;
    };

    void fit()
    {
        middle_ = 0;
        level_ = 0;
        const int64_t origin = samples_.front().at;
        double mean = 0;
        for (const auto& s : samples_)
        {
            mean += double(s.at - origin);
            level_ += s.offset;
        }
        mean /= double(samples_.size());
        level_ /= double(samples_.size());
        middle_ = origin + std::llround(mean);
        slope_ = 0;
        // Too short a span turns read noise into a large false drift.
        if (samples_.size() < 6 || samples_.back().at - origin < 3000000)
            return;
        double cross = 0, square = 0;
        for (const auto& s : samples_)
        {
            const double x = double(s.at - middle_);
            cross += x * (s.offset - level_);
            square += x * x;
        }
        slope_ = std::clamp(cross / square, -200e-6, 200e-6);
    }
    double fitted(int64_t at) const { return level_ + slope_ * double(at - middle_); }
    double correction(int64_t at) const
    {
        const double left = std::fabs(blend_) - SLEW * double(std::max<int64_t>(0, at - blend_at_));
        return left > 0 ? std::copysign(left, blend_) : 0;
    }

    int64_t cached_us_, base_offset_ = 0, middle_ = 0, blend_at_ = 0;
    double level_ = 0, slope_ = 0, blend_ = 0, residual_ = 0;
    int strange_ = 0;
    std::deque<int64_t> rtts_;
    std::deque<Sample> samples_;
};

// Reads the driver's TSF file in the background and serves the smoothed clock to the senders.
class TsfClock {
  public:
    TsfClock(std::string path, int64_t cached_us, int64_t offset_us)
        : path_(std::move(path)), offset_us_(offset_us), estimator_(cached_us)
    {
    }
    void start();
    // Prints raw reads and the filter's opinion of them, for checking a radio.
    int probe(int seconds);

    // The TSF now; false until the radio clock has been read.
    bool now(int64_t* tsf) const
    {
        const int64_t raw = raw_us();
        if (path_ == "fake")
        {
            *tsf = raw + offset_us_;
            return true;
        }
        std::lock_guard lock(mutex_);
        if (!estimator_.ready())
            return false;
        *tsf = estimator_.at(raw) + offset_us_;
        return true;
    }

  private:
    void run();
    bool read_once(int64_t* tsf, int64_t* before, int64_t* after);

    std::string path_;
    int64_t offset_us_;
    int fd_ = -1;
    mutable std::mutex mutex_;
    TsfEstimator estimator_;
};
