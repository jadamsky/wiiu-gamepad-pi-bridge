// SPDX-License-Identifier: GPL-3.0-only
#include "tsf.h"
#include <fcntl.h>
#include <thread>
#include <unistd.h>

bool TsfClock::read_once(int64_t* tsf, int64_t* before, int64_t* after)
{
    if (fd_ < 0)
        fd_ = open(path_.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd_ < 0)
        return false;
    uint64_t value = 0;
    *before = raw_us();
    const ssize_t n = pread(fd_, &value, sizeof(value), 0);
    *after = raw_us();
    if (n == ssize_t(sizeof(value)) && value)
    {
        *tsf = int64_t(value);
        return true;
    }
    // EAGAIN only means the driver was busy. Anything else: the interface may have been recreated.
    if (n >= 0 || errno != EAGAIN)
    {
        close(fd_);
        fd_ = -1;
    }
    return false;
}

void TsfClock::start()
{
    if (path_ == "fake")
    {
        log_line("tsf", "using the host clock instead of a radio (test mode)");
        return;
    }
    std::thread([this] { run(); }).detach();
}

void TsfClock::run()
{
    name_thread("tsf", 0);
    unsigned used = 0, slow = 0, failed = 0;
    double worst = 0;
    bool warned = false;
    int64_t next_report = mono_us() + 10000000;
    while (true)
    {
        int64_t tsf, before, after;
        int64_t wait_ms = 150; // the driver caches a value for 100 ms
        if (!read_once(&tsf, &before, &after))
        {
            if (++failed >= 20 && !warned)
            {
                warned = true;
                log_line("tsf", "cannot read %s: is the patched Wi-Fi driver loaded?", path_.c_str());
            }
        } else
        {
            std::lock_guard lock(mutex_);
            const auto result = estimator_.add(tsf, before, after);
            if (result == TsfEstimator::USED)
            {
                ++used;
                worst = std::max(worst, std::fabs(estimator_.residual_us()));
                if (estimator_.count() >= 8)
                    wait_ms = 1000;
            } else if (result == TsfEstimator::RESTARTED)
                log_line("tsf", "radio clock restarted; following the new one");
            else
                ++slow;
            if (warned)
                log_line("tsf", "radio clock is readable again");
            failed = 0;
            warned = false;
        }
        if (mono_us() >= next_report)
        {
            std::lock_guard lock(mutex_);
            if (estimator_.ready())
                log_line("tsf", "TSF_STATS:used=%u ignored=%u fastest_us=%lld worst_error_us=%.0f drift_ppm=%.1f",
                         used, slow, (long long)estimator_.fastest_us(), worst, estimator_.drift_ppm());
            used = slow = 0;
            worst = 0;
            next_report = mono_us() + 60000000;
        }
        sleep_ms(wait_ms);
    }
}

int TsfClock::probe(int seconds)
{
    static const char* names[] = {"used", "cached", "slow", "strange", "restarted"};
    printf("time_s,tsf_us,read_us,error_us,result\n");
    const int64_t started = raw_us();
    unsigned reads = 0, failures = 0;
    while (raw_us() - started < int64_t(seconds) * 1000000)
    {
        int64_t tsf, before, after;
        if (read_once(&tsf, &before, &after))
        {
            ++reads;
            const auto result = estimator_.add(tsf, before, after);
            printf("%.3f,%lld,%lld,%.0f,%s\n", double(before - started) / 1e6, (long long)tsf,
                   (long long)(after - before), estimator_.residual_us(), names[result]);
        } else
            ++failures;
        sleep_ms(150);
    }
    fprintf(stderr, "%u reads, %u failures, fastest %lld us, drift %.1f ppm\n", reads, failures,
            (long long)estimator_.fastest_us(), estimator_.drift_ppm());
    return reads ? 0 : 1;
}
