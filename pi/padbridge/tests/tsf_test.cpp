// SPDX-License-Identifier: GPL-3.0-only
// Feeds the radio-clock filter simulated reads like the Pi 4's: 0.25 ms on a quiet bus, up to 20 ms
// under video, a crystal that runs at a different speed, and access point restarts.
#include "tsf.h"
#include <cstdlib>
#include <random>

static int failures = 0;
#define CHECK(condition, ...)                                                                                          \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(condition))                                                                                              \
        {                                                                                                              \
            printf("FAIL line %d: ", __LINE__);                                                                        \
            printf(__VA_ARGS__);                                                                                       \
            printf("\n");                                                                                              \
            ++failures;                                                                                                \
        }                                                                                                              \
    } while (0)

struct Radio {
    double ppm;
    int64_t start, zero; // the TSF reads `zero` at local time `start`
    int64_t at(int64_t local) const { return zero + int64_t(double(local - start) * (1 + ppm * 1e-6)); }
};

// Runs the filter for some simulated minutes and returns the worst error seen after it settled.
static double worst_error(TsfEstimator& filter, const Radio& radio, int64_t from, int seconds, double busy, unsigned seed,
                          double* worst_step = nullptr)
{
    std::mt19937 random(seed);
    std::uniform_real_distribution<double> unit(0, 1);
    double worst = 0, previous = 0;
    bool have = false;
    int64_t next_read = from;
    for (int64_t now = from; now < from + int64_t(seconds) * 1000000; now += 16683)
    {
        if (now >= next_read)
        {
            const int64_t rtt = 250 + int64_t(unit(random) * 60) + (unit(random) < busy ? int64_t(unit(random) * 20000) : 0);
            const int64_t taken = now + 60 + int64_t(unit(random) * double(rtt - 120));
            const auto result = filter.add(radio.at(taken), now, now + rtt);
            next_read = now + (result == TsfEstimator::USED && filter.count() >= 8 ? 1000000 : 150000);
        }
        const double error = double(filter.at(now) - radio.at(now));
        if (now > from + 15000000)
            worst = std::max(worst, std::fabs(error));
        if (have && worst_step)
            *worst_step = std::max(*worst_step, std::fabs(error - previous));
        previous = error;
        have = now > from + 15000000;
    }
    return worst;
}

int main()
{
    for (const double ppm : {-40.0, 0.0, 25.0, 60.0})
        for (const double busy : {0.0, 0.5, 0.9})
            for (unsigned seed = 1; seed <= 5; ++seed)
            {
                TsfEstimator filter;
                double step = 0;
                const Radio radio{ppm, 5000000, 123456789};
                const double worst = worst_error(filter, radio, 5000000, 300, busy, seed, &step);
                CHECK(worst < 300, "drift %.0f ppm, busy %.0f%%: error %.0f us", ppm, busy * 100, worst);
                CHECK(step < 100, "drift %.0f ppm, busy %.0f%%: jump of %.0f us between frames", ppm, busy * 100, step);
            }

    // Restarting the access point sends the radio clock back to zero: follow it within one read.
    TsfEstimator filter;
    worst_error(filter, {20, 0, 900000000}, 0, 60, 0.3, 7);
    const Radio restarted{20, 60000000, 5000};
    CHECK(filter.add(restarted.at(60100125), 60100000, 60100250) == TsfEstimator::RESTARTED, "restart not noticed");
    CHECK(std::llabs(filter.at(60200000) - restarted.at(60200000)) < 200, "wrong after a restart");

    // One wild value must not move the clock.
    TsfEstimator steady;
    const Radio radio{10, 0, 1000000};
    worst_error(steady, radio, 0, 60, 0.3, 9);
    CHECK(steady.add(radio.at(61000125) + 80000, 61000000, 61000250) == TsfEstimator::STRANGE, "wild read accepted");
    CHECK(std::llabs(steady.at(61000000) - radio.at(61000000)) < 200, "a wild read moved the clock");
    CHECK(steady.add(radio.at(61100000), 61100000, 61100020) == TsfEstimator::CACHED, "cached read used");

    printf(failures ? "%d failures\n" : "tsf_test: all passed\n", failures);
    return failures != 0;
}
