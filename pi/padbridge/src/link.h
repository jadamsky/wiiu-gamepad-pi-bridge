// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "config.h"
#include "util.h"
#include <array>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <vector>
#include "common/bridge_record.h"
#include "firmware/record_parser.h"

struct Record {
    uint8_t type = 0;
    uint32_t sequence = 0;
    std::vector<uint8_t> payload;
    int64_t received = 0;  // when its last byte arrived, CLOCK_MONOTONIC
    int32_t early_us = 0;  // how long before its slot that was; the PC uses it to time its captures
};

// The TCP connection to the PC. It carries the same records Toffee sends to its USB dongle, so the PC
// app's stream code does not know the difference. One PC at a time; a new connection replaces the
// old one, so a crashed or rebooted PC can always come straight back.
class Link {
  public:
    // One record more than the PC may have outstanding, so its STREAM_END never waits for a slot.
    static constexpr size_t SLOTS = MAX_OUTSTANDING_RECORDS + 1;

    // Called on the receive thread for the small records that skip the picture queue.
    struct Handlers {
        std::function<void(const uint8_t*, size_t)> audio;
        std::function<void(uint32_t)> vibrate, brightness;
        std::function<void(uint8_t)> pair;
        std::function<std::array<uint8_t, 4>()> state;
    };

    Link(const Config& config, Handlers handlers);
    bool start();

    // For the video thread: the next picture or stream marker, waiting until a CLOCK_MONOTONIC time.
    bool take(Record* record, int64_t until);
    void complete(Record&& record);

    void send(uint8_t type, uint32_t sequence, const void* payload, size_t length);
    void send_state();
    void send_error(const char* message);
    bool connected() const { return client_.load() >= 0; }

  private:
    void serve();
    void announce();
    void attach(int fd, const char* name);
    void detach(const char* why);
    static uint8_t* reserve(void* self, uint8_t type, uint32_t sequence, uint32_t length);
    static void finish(void* self, uint32_t crc);

    const Config& config_;
    Handlers handlers_;
    int listener_ = -1;
    std::atomic<int> client_{-1};
    std::mutex send_mutex_; // also held while client_ changes, so a send never hits a reused fd
    std::atomic<uint32_t> dropped_{0};
    uint32_t boot_id_ = 0;

    record_parser_t parser_{};
    Record receiving_;
    std::array<uint8_t, 1024> small_{};
    bool is_small_ = false;

    std::mutex mutex_;
    std::condition_variable ready_, space_;
    std::deque<Record> queue_;
    std::vector<std::vector<uint8_t>> buffers_; // reused, so streaming does not allocate
    size_t in_use_ = 0;
};
