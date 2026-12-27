// SPDX-License-Identifier: GPL-3.0-only
// Times the GamePad video encoder the way the app uses it: one picture every 1/59.94 s, through pipes, with
// the app's priority and the app's own picture size control.   bench encoder.exe [seconds] [preset] [PICTURES.yuv]
// With a file (from cuts.py) it shows each picture for 0.75 s: sudden changes. With "stop-go" the scene moves in
// alternate seconds. OLD=1 leaves out the prediction of large pictures.
#include "common/realtime.h"
#include "common/video_profile.h"
#include "video/picture_cost.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <numeric>
#include <string>
#include <thread>
using qsizetype = std::ptrdiff_t;
#include "picture_size.h" // PictureSizeControl and the settings, cut out of the app's stream_state.h by build.sh

using Clock = std::chrono::steady_clock;
constexpr int W = 864, H = 480;

// A busy scene: detailed ground that scrolls and turns, small moving things, and a still overlay.
static void draw(std::vector<uint8_t>& out, int n)
{
    static const std::vector<uint8_t> ground = [] {
        std::vector<float> a(1 << 20);
        unsigned seed = 1;
        for (int cell : {64, 16, 4, 2}) // layers of noise, coarse to fine
        {
            std::vector<float> grid(1 << 20);
            for (auto& x : grid)
                x = float((seed = seed * 1103515245 + 12345) >> 16 & 255);
            for (int y = 0; y < 1024; ++y)
                for (int x = 0; x < 1024; ++x)
                {
                    const int gx = x / cell, gy = y / cell, m = 1023;
                    const float fx = float(x % cell) / cell, fy = float(y % cell) / cell;
                    const auto g = [&](int i, int j) { return grid[((gy + j) * 7 & m) << 10 | ((gx + i) * 13 & m)]; };
                    a[y << 10 | x] += (cell + 6) / 118.f * ((g(0, 0) * (1 - fx) + g(1, 0) * fx) * (1 - fy) +
                                                          (g(0, 1) * (1 - fx) + g(1, 1) * fx) * fy);
                }
        }
        std::vector<uint8_t> b(1 << 20);
        for (size_t i = 0; i < b.size(); ++i)
            b[i] = uint8_t(std::min(235.f, 16 + a[i] * 0.85f));
        return b;
    }();
    const double angle = 0.25 * std::sin(n * 0.01), c = std::cos(angle), s = std::sin(angle);
    const int cc = int(c * 65536), ss = int(s * 65536), ox = n * 9, oy = n * 4;
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x)
            out[y * W + x] = ground[((((x * ss + y * cc) >> 16) + oy) & 1023) << 10 | ((((x * cc - y * ss) >> 16) + ox) & 1023)];
    for (int k = 0; k < 12; ++k)
    {
        const int px = int(W / 2 + 380 * std::sin(n * 0.03 * (1 + k % 4) + k)), py = int(H / 2 + 200 * std::cos(n * 0.05 + k * 2));
        for (int y = std::max(0, py - 14); y < std::min(H, py + 14); ++y)
            for (int x = std::max(0, px - 14); x < std::min(W, px + 14); ++x)
                out[y * W + x] = uint8_t(40 + k * 15);
    }
    for (int y = 430; y < 460; ++y)
        std::fill_n(&out[y * W + 30], 200, uint8_t(200));
    for (int y = 0; y < H / 2; ++y)
        for (int x = 0; x < W / 2; ++x)
        {
            out[W * H + y * W / 2 + x] = uint8_t(118 + (out[y * 2 * W + x * 2] >> 4));
            out[W * H * 5 / 4 + y * W / 2 + x] = uint8_t(138 - (out[y * 2 * W + x * 2] >> 4));
        }
}

int main(int argc, char** argv)
{
    const int seconds = argc > 2 ? std::atoi(argv[2]) : 20;
    SetEnvironmentVariableA("TOFFEE_ENCODER_QP", std::to_string(VideoQp).c_str());
    SetEnvironmentVariableA("TOFFEE_ENCODER_PRESET", argc > 3 ? argv[3] : VideoPreset);
    timeBeginPeriod(1);
    realtime::keepFast(GetCurrentProcess());
    SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
    HANDLE theirIn, ourIn, ourOut, theirOut;
    CreatePipe(&theirIn, &ourIn, &inherit, 0);
    CreatePipe(&ourOut, &theirOut, &inherit, 0);
    SetHandleInformation(ourIn, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(ourOut, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOA start{};
    start.cb = sizeof(start);
    start.dwFlags = STARTF_USESTDHANDLES;
    start.hStdInput = theirIn, start.hStdOutput = theirOut, start.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION child{};
    std::string command = "\"" + std::string(argv[1]) + "\"";
    if (!CreateProcessA(nullptr, command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &start, &child))
        return std::puts("cannot start the encoder"), 1;
    CloseHandle(theirIn), CloseHandle(theirOut);
    realtime::keepFast(child.hProcess);

    const auto all = [](HANDLE h, auto call, void* data, DWORD size) {
        for (DWORD done = 0, n = 0; done < size; done += n)
            if (!call(h, static_cast<char*>(data) + done, size - done, &n, nullptr) || !n)
                std::puts("the encoder stopped"), std::exit(1);
    };
    std::vector<uint8_t> input(1 + W * H * 3 / 2), pixels(W * H * 3 / 2), record;
    std::vector<double> ms, sizes, qps;
    std::vector<uint8_t> before, file;
    const std::string scene = argc > 4 ? argv[4] : "";
    if (FILE* f = scene.empty() || scene == "stop-go" ? nullptr : std::fopen(scene.c_str(), "rb"))
    {
        file.resize(size_t(W * H * 3 / 2) * 64);
        file.resize(std::fread(file.data(), 1, file.size(), f));
        std::fclose(f);
    }
    int moved = 0, larger = 0;
    int doubled = 0;
    PictureSizeControl control;
    control.begin(VideoQp);
    auto turn = Clock::now();
    for (int n = 0; n < seconds * 60; ++n)
    {
        if (!file.empty())
            std::copy_n(file.begin() + long(pixels.size() * (size_t(n / 45) % (file.size() / pixels.size()))), pixels.size(), pixels.begin());
        else
            draw(pixels, moved);
        moved += scene != "stop-go" || n / 60 % 2;
        const bool idr = n % 300 == 0; // the GamePad asks for a full picture now and then
        const int qp = before.empty() || std::getenv("OLD") ? control.qp() : control.qpFor(video::pictureCost(pixels.data(), before.data()));
        before = pixels;
        input[0] = uint8_t(qp << 1 | int(idr));
        std::copy(pixels.begin(), pixels.end(), input.begin() + 1);
        turn += std::chrono::microseconds(16683);
        std::this_thread::sleep_until(turn);
        const auto begin = Clock::now();
        uint32_t size = 0;
        all(ourIn, [](HANDLE h, void* d, DWORD s, DWORD* k, OVERLAPPED* o) { return WriteFile(h, d, s, k, o); }, input.data(), DWORD(input.size()));
        all(ourOut, ReadFile, &size, 4);
        record.resize(size);
        all(ourOut, ReadFile, record.data(), size);
        const double took = std::chrono::duration<double, std::milli>(Clock::now() - begin).count();
        const bool twice = record[0] && !idr; // too big to send, so the encoder made a full picture instead
        doubled += twice;
        control.encoded(twice ? toffee::video::MAX_RECORD_BYTES : size, idr); // as StreamController::encoderOutput does
        if (n >= 30)
            ms.push_back(took), sizes.push_back(size), qps.push_back(qp), larger += took > 6;
        if (Clock::now() > turn + std::chrono::milliseconds(50))
            turn = Clock::now();
    }
    CloseHandle(ourIn);
    WaitForSingleObject(child.hProcess, 2000);
    const auto at = [](std::vector<double>& v, double q) { std::sort(v.begin(), v.end()); return v[std::min(v.size() - 1, size_t(v.size() * q))]; };
    std::printf("%s: %zu pictures, encoding ms: median %.2f, 90%% %.2f, 99%% %.2f, worst %.2f; size %.1f KB, quantizer %.0f (90%% %.0f), encoded twice %d, over 6 ms %d\n",
                argc > 3 ? argv[3] : VideoPreset, ms.size(), at(ms, .5), at(ms, .9), at(ms, .99), at(ms, 1), at(sizes, .5) / 1024, at(qps, .5), at(qps, .9), doubled, larger);
}
