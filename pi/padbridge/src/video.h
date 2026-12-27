// SPDX-License-Identifier: GPL-3.0-only
// Ported from Toffee's ESP32 firmware, Copyright (C) 2026 Gavin Walsh. Changed for Linux in December 2026.
#pragma once
#include "audio.h"
#include "config.h"
#include "link.h"
#include "tsf.h"
#include <atomic>
#include <vector>
#include "common/drh_record.h"
#include "common/video_profile.h"
#include "firmware/video_policy.h"
#include "firmware/tx_pressure.h"

// Sends pictures to the GamePad on its 59.94 Hz clock. Ported from Toffee's firmware
// (firmware/src/video/video_stream.cpp); the packet timing and the recovery rules are Toffee's.
class Video {
  public:
    Video(const Config& config, Link& link, Audio& audio, const TsfClock& tsf)
        : config_(config), link_(link), audio_(audio), tsf_(tsf)
    {
    }
    bool start(int video_socket, int audio_socket);

    // From the GamePad control thread.
    void set_ready(bool ready);
    void request_idr();
    const std::atomic<bool>* ready_flag() const { return &ready_; }
    bool ready() const { return ready_; }

  private:
    void run();
    void receive(Record& record);
    void begin_stream(const Record& record);
    void end_stream();
    void receive_picture(Record& record);
    bool send_checked(bool pc, const drh_picture_t* picture);
    bool send_frame(bool pc, const drh_picture_t* picture);
    bool send_datagram(int socket, uint16_t port, const void* data, int size, int64_t* budget, bool pc);
    void recover(video_recovery_event_t event, bool pc);
    void notify_idr_needed(uint32_t now_ms);
    void show_standby();
    void log_stats();

    const Config& config_;
    Link& link_;
    Audio& audio_;
    const TsfClock& tsf_;
    int video_socket_ = -1, audio_socket_ = -1;

    // Shared with the control thread.
    std::atomic<bool> ready_{false}, started_{false}, need_idr_{true}, recovering_{false};
    std::atomic<uint32_t> last_pc_ms_{0}, last_notice_ms_{0}, idr_requests_{0};

    // Everything below belongs to the video thread.
    video_schedule_t schedule_{};
    uint16_t sequence_ = 0;
    int64_t last_failure_log_ = 0;

    std::vector<uint8_t> standby_asset_, hold_asset_;
    std::vector<drh_picture_t> standby_;
    drh_picture_t hold_{};
    size_t standby_next_ = 0;
    bool in_standby_ = false;

    struct {
        bool valid;
        uint32_t expected, parsed, sequence;
    } stream_{};
    struct {
        uint32_t sent, skipped, failures, retries, exhausted, held, clock_only, standby;
        int64_t late_max, submit_max, early_sum, gap_max, last_format;
        video_tx_pressure_t tx;
    } stats_{};
    int64_t next_report_ = 0;
    int64_t last_slot_ = 0;
};
