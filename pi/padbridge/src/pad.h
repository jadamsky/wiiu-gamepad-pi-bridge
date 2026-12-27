// SPDX-License-Identifier: GPL-3.0-only
// Ported from Toffee's ESP32 firmware, Copyright (C) 2026 Gavin Walsh. Changed for Linux in December 2026.
#pragma once
#include "config.h"
#include "link.h"
#include "video.h"
#include <atomic>

// Talks to the GamePad's control ports: starts its video, reads buttons and sticks, and passes on
// its requests for a full picture. Ported from Toffee's gamepad_runtime.cpp.
class Pad {
  public:
    Pad(const Config& config, Link& link, Video& video) : config_(config), link_(link), video_(video) {}
    bool start();
    void set_brightness(uint32_t level);

  private:
    void run();
    void command(uint16_t type, uint16_t query, uint16_t sequence, const uint8_t* payload, size_t size);
    void on_command(const uint8_t* data, size_t size);
    void on_input(const uint8_t* data, size_t size);
    void on_message(const uint8_t* data, size_t size);
    void ask_brightness(int64_t now);

    const Config& config_;
    Link& link_;
    Video& video_;
    int command_ = -1, input_ = -1, message_ = -1, service_ = -1;
    std::atomic<uint32_t> wanted_brightness_{0};

    uint8_t uvc_[48] = {};
    bool uic_done_ = false, uvc_done_ = false;
    uint16_t sequence_ = 0;
    int64_t last_input_ = 0, last_control_ = 0;
    uint32_t inputs_ = 0, input_sequence_ = 0, resyncs_ = 0;
    int64_t input_gap_max_ = 0;

    struct {
        bool pending;
        uint32_t level, applied, failed;
        uint16_t sequence;
        int tries;
        int64_t next;
    } brightness_{};
};

int udp_bind(const Config& config, uint16_t port);
