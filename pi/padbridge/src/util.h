// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <cerrno>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <pthread.h>
#include <sched.h>

// Scheduling uses CLOCK_MONOTONIC (it can be slept on). Radio-clock maths uses CLOCK_MONOTONIC_RAW,
// because NTP slews MONOTONIC by up to 500 us/s and the GamePad only tolerates about 1000 us of error.
inline int64_t clock_us(clockid_t id)
{
    timespec ts;
    clock_gettime(id, &ts);
    return int64_t(ts.tv_sec) * 1000000 + ts.tv_nsec / 1000;
}
inline int64_t mono_us() { return clock_us(CLOCK_MONOTONIC); }
inline int64_t raw_us() { return clock_us(CLOCK_MONOTONIC_RAW); }
inline uint32_t mono_ms() { return uint32_t(mono_us() / 1000); }

inline void sleep_until(int64_t mono)
{
    const timespec ts{time_t(mono / 1000000), long(mono % 1000000) * 1000};
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, nullptr) == EINTR)
        ;
}
inline void sleep_ms(int64_t ms) { sleep_until(mono_us() + ms * 1000); }

// One write per line, so lines from different threads never mix.
__attribute__((format(printf, 2, 3))) inline void log_line(const char* tag, const char* format, ...)
{
    char line[600];
    int used = snprintf(line, sizeof(line), "%s: ", tag);
    va_list args;
    va_start(args, format);
    used += vsnprintf(line + used, sizeof(line) - size_t(used) - 1, format, args);
    va_end(args);
    if (used > int(sizeof(line)) - 2)
        used = int(sizeof(line)) - 2;
    line[used++] = '\n';
    fwrite(line, 1, size_t(used), stderr);
}

inline void name_thread(const char* name, int priority)
{
    pthread_setname_np(pthread_self(), name);
    if (priority <= 0)
        return;
    sched_param parameters{};
    parameters.sched_priority = priority;
    const int error = pthread_setschedparam(pthread_self(), SCHED_FIFO, &parameters);
    if (error)
        log_line(name, "no real-time priority (%s); timing will be less steady", strerror(error));
}
