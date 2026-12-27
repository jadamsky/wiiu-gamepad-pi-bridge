// SPDX-License-Identifier: GPL-3.0-only
// Ported from Toffee's ESP32 firmware, Copyright (C) 2026 Gavin Walsh. Changed for Linux in December 2026.
#include "pad.h"
#include <algorithm>
#include <poll.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include "firmware/control_packets.h"

namespace {
constexpr const char* TAG = "gamepad";
constexpr uint16_t CONSOLE_MESSAGE = 50010, CONSOLE_INPUT = 50022, CONSOLE_COMMAND = 50023, CONSOLE_SERVICE = 50025;
constexpr uint16_t PAD_COMMAND = 50123;
constexpr int64_t QUIET_US = 3000000, REPORT_US = 60000000;
constexpr int64_t BRIGHTNESS_RETRY_US = 250000;
constexpr int BRIGHTNESS_TRIES = 8;

uint16_t le16(const uint8_t* p) { return uint16_t(p[0] | p[1] << 8); }
void put_le16(uint8_t* p, size_t value)
{
    p[0] = uint8_t(value);
    p[1] = uint8_t(value >> 8);
}
} // namespace

int udp_bind(const Config& config, uint16_t port)
{
    const int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    const int on = 1;
    setsockopt(fd, IPPROTO_IP, IP_TOS, &config.tos, sizeof(config.tos));
    // Allows starting before the access point has given wlan0 its address.
    setsockopt(fd, IPPROTO_IP, IP_FREEBIND, &on, sizeof(on));
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = config.console_ip();
    if (bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0)
        return fd;
    log_line(TAG, "cannot use UDP port %u on %s: %s", port, config.console_address.c_str(), strerror(errno));
    close(fd);
    return -1;
}

bool Pad::start()
{
    command_ = udp_bind(config_, CONSOLE_COMMAND);
    input_ = udp_bind(config_, CONSOLE_INPUT);
    message_ = udp_bind(config_, CONSOLE_MESSAGE);
    service_ = udp_bind(config_, CONSOLE_SERVICE);
    if (command_ < 0 || input_ < 0 || message_ < 0 || service_ < 0)
        return false;
    uvc_reset(uvc_);
    std::thread([this] { run(); }).detach();
    return true;
}

void Pad::set_brightness(uint32_t level)
{
    if (level >= GAMEPAD_BRIGHTNESS_MIN && level <= GAMEPAD_BRIGHTNESS_MAX)
        wanted_brightness_ = level;
}

void Pad::command(uint16_t type, uint16_t query, uint16_t sequence, const uint8_t* payload, size_t size)
{
    uint8_t packet[8 + 48] = {};
    if (size > sizeof(packet) - 8)
        return;
    put_le16(packet, type);
    put_le16(packet + 2, query);
    put_le16(packet + 4, size);
    put_le16(packet + 6, sequence);
    if (size)
        memcpy(packet + 8, payload, size);
    sockaddr_in pad{};
    pad.sin_family = AF_INET;
    pad.sin_port = htons(PAD_COMMAND);
    pad.sin_addr.s_addr = config_.pad_ip();
    // Fails quietly while the GamePad is off; the query is repeated every second.
    sendto(command_, packet, 8 + size, MSG_DONTWAIT, reinterpret_cast<sockaddr*>(&pad), sizeof(pad));
}

void Pad::on_command(const uint8_t* data, size_t size)
{
    if (size < 8)
        return;
    const uint16_t type = le16(data), query = le16(data + 2), length = le16(data + 4), sequence = le16(data + 6);
    if (type != 2 || size != size_t(8 + length))
        return;
    const uint8_t* body = data + 8;
    last_control_ = mono_us();
    command(3, query, sequence, nullptr, 0);
    if (query == 0 && length == 12 + 0x304 && body[0] == 0x7e && !uic_done_)
    {
        uic_done_ = true;
        log_line(TAG, "GamePad control received");
    }
    if (brightness_.pending && query == 0 && sequence == brightness_.sequence && length >= 12 && body[0] == 0x7e &&
        body[6] == 0x05 && body[7] == 0x14)
    {
        const bool ok = !body[8] && !body[9];
        brightness_.pending = false;
        (ok ? brightness_.applied : brightness_.failed) = brightness_.level;
        log_line(TAG, ok ? "brightness set to %u" : "GamePad refused brightness %u", brightness_.level);
    }
    if (query == 1 && length == 16)
    {
        // Byte 3 of this block must stay 0: anything else puts the GamePad into Wii mode, and only
        // switching it off and on brings it back. uvc_apply_reply never touches it.
        uvc_[0] = 1;
        uvc_apply_reply(uvc_, body);
        if (!uvc_done_)
            log_line(TAG, "GamePad video control received");
        uvc_done_ = true;
        video_.set_ready(true);
    }
}

void Pad::on_input(const uint8_t* data, size_t size)
{
    const int64_t now = mono_us();
    if (inputs_)
        input_gap_max_ = std::max(input_gap_max_, now - last_input_);
    last_input_ = now;
    ++inputs_;
    // Every report goes straight on (about 180 a second). Toffee's dongle had to thin them out to one
    // every 16 ms because USB serial is slow, which added up to a frame of input lag.
    if (size == BRIDGE_INPUT_REPORT_BYTES)
        link_.send(BRIDGE_INPUT, input_sequence_++, data, size);
}

void Pad::on_message(const uint8_t* data, size_t size)
{
    static const uint8_t full_picture[4] = {1, 0, 0, 0};
    if (size != sizeof(full_picture) || memcmp(data, full_picture, size))
        return;
    ++resyncs_;
    video_.request_idr();
}

void Pad::ask_brightness(int64_t now)
{
    auto& b = brightness_;
    const uint32_t wanted = wanted_brightness_;
    if (!uic_done_)
    {
        b = {};
        return;
    }
    if (!wanted || wanted == b.applied || wanted == b.failed || now < b.next)
        return;
    if (!b.pending || b.level != wanted)
    {
        b.pending = true;
        b.level = wanted;
        b.sequence = sequence_++;
        b.tries = 0;
    }
    if (b.tries++ >= BRIGHTNESS_TRIES)
    {
        b.failed = wanted;
        b.pending = false;
        log_line(TAG, "GamePad did not answer the brightness command");
        return;
    }
    const uint8_t frame[] = {0x7e, 0x01, 0x00, 0x08, 0x00, 0x40, 0x05, 0x14, 0x00, 0x00, 0x00, 0x01, uint8_t(wanted)};
    command(0, 0, b.sequence, frame, sizeof(frame));
    b.next = now + BRIGHTNESS_RETRY_US;
}

void Pad::run()
{
    name_thread("gamepad", 45);
    static const uint8_t uic[] = {0x7e, 0x01, 0x00, 0x08, 0x00, 0x40, 0x05, 0x06, 0x00, 0x00, 0x00, 0x00};
    int64_t next_query = 0, next_report = mono_us() + REPORT_US, report_from = mono_us();
    uint8_t buffer[2048];
    while (true)
    {
        const int64_t now = mono_us();
        if (uvc_done_ && now - last_input_ > QUIET_US && now - last_control_ > QUIET_US)
        {
            video_.set_ready(false);
            uic_done_ = uvc_done_ = false;
            uvc_reset(uvc_);
        }
        if (now >= next_query)
        {
            if (!uic_done_)
                command(0, 0, sequence_++, uic, sizeof(uic));
            command(0, 1, sequence_++, uvc_, sizeof(uvc_));
            next_query = now + 1000000;
        }
        ask_brightness(now);
        if (now >= next_report)
        {
            if (uvc_done_)
                log_line(TAG, "PAD_STATS:inputs_per_s=%.0f input_gap_max_us=%lld resync_requests=%u",
                         inputs_ * 1e6 / double(now - report_from), (long long)input_gap_max_, resyncs_);
            inputs_ = resyncs_ = 0;
            input_gap_max_ = 0;
            report_from = now;
            next_report = now + REPORT_US;
        }

        pollfd watch[] = {{input_, POLLIN, 0}, {message_, POLLIN, 0}, {command_, POLLIN, 0}, {service_, POLLIN, 0}};
        if (poll(watch, 4, 100) <= 0)
            continue;
        for (const auto& socket : watch)
        {
            if (!socket.revents)
                continue;
            sockaddr_in source{};
            socklen_t length = sizeof(source);
            const ssize_t n = recvfrom(socket.fd, buffer, sizeof(buffer), MSG_DONTWAIT,
                                       reinterpret_cast<sockaddr*>(&source), &length);
            if (n <= 0 || source.sin_addr.s_addr != config_.pad_ip())
                continue;
            if (socket.fd == input_)
                on_input(buffer, size_t(n));
            else if (socket.fd == message_)
                on_message(buffer, size_t(n));
            else if (socket.fd == command_)
                on_command(buffer, size_t(n));
        }
    }
}
