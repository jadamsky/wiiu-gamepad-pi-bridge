// SPDX-License-Identifier: GPL-3.0-only
// Ported from Toffee's ESP32 firmware, Copyright (C) 2026 Gavin Walsh. Changed for Linux in December 2026.
#include "audio.h"
#include <sys/socket.h>
#include <thread>

namespace {
constexpr uint16_t PAD_AUDIO_PORT = 50121;
constexpr uint32_t MAX_VIBRATE_MS = 5000;
} // namespace

void Audio::start(int socket, const std::atomic<bool>* pad_ready)
{
    socket_ = socket;
    pad_ready_ = pad_ready;
    std::thread([this] { run(); }).detach();
}

void Audio::push_adpcm(const uint8_t* block, size_t length)
{
    Chunk chunk;
    if (!active_ || length != ADPCM_BLOCK_BYTES || !adpcm_decode_block(block, chunk.data()))
        return;
    std::lock_guard lock(mutex_);
    if (chunks_.size() >= CAPACITY)
        ++dropped_;
    else
        chunks_.push_back(chunk);
}

void Audio::vibrate(uint32_t duration_ms)
{
    vibrate_until_ = duration_ms ? mono_us() + int64_t(std::min(duration_ms, MAX_VIBRATE_MS)) * 1000 : 0;
}

bool Audio::send(const uint8_t* pcm, bool vibrating)
{
    int64_t tsf;
    if (!*pad_ready_ || !tsf_.now(&tsf))
        return false;
    uint8_t packet[8 + AUDIO_CHUNK_BYTES];
    packet[0] = uint8_t((vibrating ? 8 : 0) | ((sequence_ >> 8) & 3));
    packet[1] = uint8_t(sequence_);
    packet[2] = AUDIO_CHUNK_BYTES >> 8;
    packet[3] = AUDIO_CHUNK_BYTES & 0xff;
    record_put_u32(packet + 4, uint32_t(tsf));
    memcpy(packet + 8, pcm, AUDIO_CHUNK_BYTES);
    sequence_ = (sequence_ + 1) & 1023;
    sockaddr_in pad{};
    pad.sin_family = AF_INET;
    pad.sin_port = htons(PAD_AUDIO_PORT);
    pad.sin_addr.s_addr = config_.pad_ip();
    const bool ok = sendto(socket_, packet, sizeof(packet), MSG_DONTWAIT, reinterpret_cast<sockaddr*>(&pad),
                           sizeof(pad)) == ssize_t(sizeof(packet));
    ++(ok ? sent_ : failures_);
    return ok;
}

void Audio::run()
{
    name_thread("audio", 60);
    bool primed = false;
    unsigned release = 0;
    int64_t wake = mono_us(), next_stats = wake + 60000000;
    const uint8_t silence[AUDIO_CHUNK_BYTES] = {};
    while (true)
    {
        wake += 10000;
        if (mono_us() - wake > 100000)
            wake = mono_us(); // long stall: do not replay it
        sleep_until(wake);
        const bool vibrating = vibrate_until_ > mono_us();
        if (!active_)
        {
            std::lock_guard lock(mutex_);
            chunks_.clear();
            primed = false;
            continue;
        }
        if (vibrating)
            release = 3; // a few packets without the bit stop the motor at once
        Chunk out[2];
        unsigned count = 0;
        {
            std::lock_guard lock(mutex_);
            if (!primed && chunks_.size() >= config_.audio_prime)
                primed = true;
            if (primed && chunks_.empty())
            {
                primed = false;
                ++underruns_;
            }
            // The PC's clock runs slightly faster than ours: send two now and then.
            const unsigned wanted = !primed ? 0 : chunks_.size() >= CATCH_UP ? 2 : 1;
            for (; count < wanted; ++count)
            {
                out[count] = chunks_.front();
                chunks_.pop_front();
            }
        }
        for (unsigned i = 0; i < count; ++i)
            send(out[i].data(), vibrating);
        if (count)
            release = vibrating ? release : 0;
        else if (release)
        {
            send(silence, vibrating);
            if (!vibrating)
                --release;
        }
        if (mono_us() >= next_stats)
        {
            log_line("audio", "PC_AUDIO_STATS:sent=%u dropped=%u underruns=%u send_failures=%u", sent_,
                     dropped_.load(), underruns_, failures_);
            next_stats = mono_us() + 60000000;
        }
    }
}
