// SPDX-License-Identifier: GPL-3.0-only
// Ported from Toffee's ESP32 firmware, Copyright (C) 2026 Gavin Walsh. Changed for Linux in December 2026.
#pragma once
#include "config.h"
#include "tsf.h"
#include "util.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <deque>
#include <mutex>
#include <vector>
#include "common/ima_adpcm.h"
#include "common/record.h"

// Sends sound to the GamePad in steady 10 ms packets. The same packets carry the rumble bit: the
// pad's motor runs for as long as packets with the bit keep arriving.
class Audio {
  public:
    Audio(const Config& config, const TsfClock& tsf) : config_(config), tsf_(tsf) {}
    void start(int socket, const std::atomic<bool>* pad_ready);
    void set_active(bool active) { active_ = active; }
    void push_adpcm(const uint8_t* block, size_t length);
    void vibrate(uint32_t duration_ms);

  private:
    static constexpr size_t CAPACITY = 7, CATCH_UP = 6; // chunks
    using Chunk = std::array<uint8_t, AUDIO_CHUNK_BYTES>;
    void run();
    bool send(const uint8_t* pcm, bool vibrating);

    const Config& config_;
    const TsfClock& tsf_;
    int socket_ = -1;
    const std::atomic<bool>* pad_ready_ = nullptr;
    std::atomic<bool> active_{false};
    std::atomic<int64_t> vibrate_until_{0};
    std::mutex mutex_;
    std::deque<Chunk> chunks_;
    uint16_t sequence_ = 0;
    unsigned sent_ = 0, failures_ = 0, underruns_ = 0;
    std::atomic<unsigned> dropped_{0};
};
