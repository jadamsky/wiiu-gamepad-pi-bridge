// SPDX-License-Identifier: GPL-3.0-only
// Ported from Toffee's ESP32 firmware, Copyright (C) 2026 Gavin Walsh. Changed for Linux in December 2026.
#include "video.h"
#include <algorithm>
#include <sys/socket.h>
#include <thread>
#include "firmware/send_retry.h"
#include "firmware/video_packets.h"

namespace {
constexpr const char* TAG = "video";
constexpr uint16_t PAD_VIDEO_PORT = 50120, PAD_AUDIO_PORT = 50121;
constexpr uint8_t LOOP_MAGIC[16] = "TOFFEE-DRH-LOOP";
constexpr int64_t CHUNK_OFFSETS_US[DRH_CHUNK_COUNT] = {0, 3000, 6000, 9000, 11000};
constexpr unsigned SPREAD_PACKET_THRESHOLD = 8; // an ordinary picture is 5-6 packets
constexpr int64_t REPORT_US = 10000000;
constexpr size_t LOOP_HEADER = 32;

extern "C" const uint8_t standby_start[], standby_end[], hold_start[], hold_end[];

unsigned packets_of(const drh_picture_t& picture)
{
    unsigned total = 0;
    for (const auto size : picture.sizes)
        total += (size + MAX_VIDEO_PACKET_PAYLOAD - 1) / MAX_VIDEO_PACKET_PAYLOAD;
    return total;
}
} // namespace

bool Video::start(int video_socket, int audio_socket)
{
    video_socket_ = video_socket;
    audio_socket_ = audio_socket;
    standby_asset_.assign(standby_start, standby_end);
    hold_asset_.assign(hold_start, hold_end);
    if (drh_parse_picture(hold_asset_.data(), hold_asset_.size(), &hold_, nullptr) != DRH_RECORD_OK || hold_.idr)
        return false;
    const uint8_t* p = standby_asset_.data();
    const size_t length = standby_asset_.size();
    if (length < LOOP_HEADER || memcmp(p, LOOP_MAGIC, sizeof(LOOP_MAGIC)) || drh_read_u32(p + 16) != VIDEO_WIDTH ||
        drh_read_u32(p + 20) != VIDEO_HEIGHT || drh_read_u32(p + 24) != VIDEO_FPS)
        return false;
    size_t offset = LOOP_HEADER;
    while (offset < length)
    {
        drh_picture_t picture;
        size_t used;
        if (drh_read_picture(p + offset, length - offset, &picture, &used, nullptr) != DRH_RECORD_OK)
            return false;
        standby_.push_back(picture);
        offset += used;
    }
    if (standby_.size() != drh_read_u32(p + 28) || standby_.empty() || !standby_.front().idr)
        return false;
    std::thread([this] { run(); }).detach();
    return true;
}

void Video::recover(video_recovery_event_t event, bool pc)
{
    const auto effect = video_recovery_effect(event, pc);
    if (effect.recovering >= 0)
        recovering_ = effect.recovering != 0;
    if (effect.started >= 0)
        started_ = effect.started != 0;
    if (effect.need_idr >= 0)
        need_idr_ = effect.need_idr != 0;
}

bool Video::send_datagram(int socket, uint16_t port, const void* data, int size, int64_t* budget, bool pc)
{
    struct Context {
        int socket, size;
        const void* data;
        sockaddr_in pad;
    } context{socket, size, data, {}};
    context.pad.sin_family = AF_INET;
    context.pad.sin_port = htons(port);
    context.pad.sin_addr.s_addr = config_.pad_ip();
    const auto submit = [](void* opaque) {
        const auto& c = *static_cast<Context*>(opaque);
        video_send_result_t result{};
        result.bytes = int(sendto(c.socket, c.data, size_t(c.size), MSG_DONTWAIT,
                                  reinterpret_cast<const sockaddr*>(&c.pad), sizeof(c.pad)));
        result.error = result.bytes < 0 ? errno : 0;
        return result;
    };
    const auto clock = [](void*) { return mono_us(); };
    const auto pause = [](void*) { sleep_until(mono_us() + 250); };
    const auto result = video_send_with_retry(&context, size, budget, submit, clock, pause);
    if (pc)
    {
        stats_.retries += result.retries;
        if (result.bytes == size)
            video_tx_accepted(&stats_.tx, uint32_t(size));
        else if (video_send_transient(result.error))
            ++stats_.exhausted;
    }
    if (result.bytes == size)
        return true;
    const int64_t now = mono_us();
    if (now - last_failure_log_ >= 5000000)
    {
        log_line(TAG, "sending to the GamePad failed: %s", strerror(result.error));
        last_failure_log_ = now;
    }
    return false;
}

// Sends one picture in the next slot, or only the format packet when there is no picture: the pad's
// video clock runs from those packets.
bool Video::send_frame(bool pc, const drh_picture_t* picture)
{
    if (!ready_)
        return false;
    const bool idr = picture && picture->idr;
    if (idr)
        recover(VIDEO_BEGIN_IDR, pc);

    const int64_t now = mono_us();
    const int64_t slot = video_schedule_slot(&schedule_, now);
    if (now < slot)
        sleep_until(slot);
    const int64_t published = mono_us();
    last_slot_ = slot;
    // Failed frames keep the pace too: retrying at once would only add to the pressure.
    video_schedule_advance(&schedule_);

    int64_t tsf;
    if (!tsf_.now(&tsf))
        return false;
    // A PC picture is stamped with its slot, not with the moment this thread woke up, so the
    // GamePad sees an even clock.
    const uint32_t timestamp = uint32_t(pc ? tsf - (mono_us() - slot) : tsf - 1250);

    if (pc)
    {
        uint32_t bytes = 0;
        if (picture)
        {
            bytes = DRH_RECORD_OVERHEAD;
            for (const auto size : picture->sizes)
                bytes += size;
        }
        video_tx_begin(&stats_.tx, stream_.sequence, bytes, idr, published);
        stats_.late_max = std::max(stats_.late_max, published - slot);
        if (stats_.last_format)
            stats_.gap_max = std::max(stats_.gap_max, published - stats_.last_format);
        stats_.last_format = published;
    }

    // Only datagrams the socket refuses are retried. A lost picture costs a full recovery picture,
    // which is far worse than one that leaves a few milliseconds late.
    int64_t budget = pc ? 8000 : 0;
    uint8_t format[32];
    if (pc)
        video_format(format, timestamp);
    else
        standby_format(format, timestamp);
    if (!send_datagram(audio_socket_, PAD_AUDIO_PORT, format, sizeof(format), &budget, pc))
        return false;
    if (!picture)
        return true;

    // Large pictures are spread over the frame, so a burst cannot fill the radio's queue. Ordinary
    // ones go out at once, for the lowest lag.
    const bool spread = pc && packets_of(*picture) > SPREAD_PACKET_THRESHOLD;
    const bool init = pc ? stats_.sent == 0 : idr;
    uint8_t packet[16 + MAX_VIDEO_PACKET_PAYLOAD];
    for (unsigned chunk = 0; chunk < DRH_CHUNK_COUNT; ++chunk)
    {
        if (!pc)
            sleep_until(published + 5000 + CHUNK_OFFSETS_US[chunk]);
        else if (spread)
            sleep_until(published + CHUNK_OFFSETS_US[chunk]);
        for (uint16_t offset = 0; offset < picture->sizes[chunk];)
        {
            const uint16_t size = vstrm_fragment(packet, sequence_, timestamp, picture->chunks[chunk],
                                                 picture->sizes[chunk], offset, chunk, idr, init);
            if (!send_datagram(video_socket_, PAD_VIDEO_PORT, packet, 16 + size, &budget, pc))
                return false;
            offset = uint16_t(offset + size);
            sequence_ = (sequence_ + 1) & 1023;
        }
    }
    recover(idr ? VIDEO_SUBMITTED_IDR : VIDEO_SUBMITTED_P, pc);
    if (pc)
        stats_.submit_max = std::max(stats_.submit_max, mono_us() - published);
    return true;
}

bool Video::send_checked(bool pc, const drh_picture_t* picture)
{
    bool sent = send_frame(pc, picture);
    if (sent && picture->idr && !pc)
        sent = send_frame(false, nullptr); // standby rests for one slot after its full picture
    if (!sent)
    {
        if (pc)
            ++stats_.failures;
        recover(VIDEO_LOCAL_FAILURE, pc);
        if (pc)
            notify_idr_needed(mono_ms());
    }
    return sent;
}

void Video::notify_idr_needed(uint32_t now_ms)
{
    last_notice_ms_ = now_ms;
    link_.send(BRIDGE_IDR_REQUEST, 0, nullptr, 0);
}

void Video::set_ready(bool ready)
{
    if (ready_ == ready)
        return;
    recover(ready ? VIDEO_READY_GAINED : VIDEO_READY_LOST, false);
    ready_ = ready;
    log_line(TAG, ready ? "GamePad is ready for video" : "GamePad is gone; video paused");
    link_.send_state();
}

void Video::request_idr()
{
    ++idr_requests_;
    const uint32_t now = mono_ms();
    const bool pc = video_pc_active(now, last_pc_ms_);
    if (!video_recovery_accept_request(pc, recovering_))
        return;
    const bool pending = need_idr_.exchange(true);
    if (pc && video_recovery_notify(pending, now, last_notice_ms_))
        notify_idr_needed(now);
}

void Video::begin_stream(const Record& record)
{
    const uint8_t* p = record.payload.data();
    stream_ = {};
    if (record.sequence != VIDEO_STREAM_PROFILE || record.payload.size() != LOOP_HEADER ||
        memcmp(p, LOOP_MAGIC, sizeof(LOOP_MAGIC)) || drh_read_u32(p + 16) != VIDEO_WIDTH ||
        drh_read_u32(p + 20) != VIDEO_HEIGHT || drh_read_u32(p + 24) != VIDEO_FPS || !drh_read_u32(p + 28))
    {
        link_.send_error("stream header rejected");
        return;
    }
    stream_.expected = drh_read_u32(p + 28);
    stream_.valid = true;
    stats_ = {};
    next_report_ = mono_us() + REPORT_US;
    last_notice_ms_ = 0;
    started_ = false;
    need_idr_ = true;
    last_pc_ms_ = mono_ms();
    schedule_.next_deadline = mono_us();
    in_standby_ = false;
    audio_.set_active(true);
    log_line(TAG, "PC stream started");
    link_.send(BRIDGE_STREAM_READY, record.sequence, nullptr, 0);
}

void Video::end_stream()
{
    audio_.set_active(false);
    last_pc_ms_ = 0;
    if (!stream_.valid)
        return;
    stream_.valid = false;
    log_stats();
    log_line(TAG, "PC stream ended after %u pictures", stream_.parsed);
}

void Video::receive_picture(Record& record)
{
    drh_picture_t picture;
    const auto error = drh_parse_picture(record.payload.data(), record.payload.size(), &picture, nullptr);
    if (error != DRH_RECORD_OK || record.sequence != stream_.parsed || record.sequence >= stream_.expected ||
        (record.sequence == 0 && !picture.idr))
    {
        stream_.valid = false;
        link_.send_error(error == DRH_RECORD_OK ? "video frame out of order" : "video frame malformed");
        return;
    }
    ++stream_.parsed;
    last_pc_ms_ = mono_ms();
    if (!ready_)
    {
        ++stats_.skipped;
        return;
    }
    stream_.sequence = record.sequence;
    // After a local failure nothing may refer to the lost picture: wait for a full one.
    if (!video_recovery_can_submit(picture.idr, started_))
    {
        ++stats_.skipped;
        send_frame(true, nullptr);
    } else if (send_checked(true, &picture))
    {
        ++stats_.sent;
        if (picture.idr)
            link_.send(BRIDGE_IDR_SENT, record.sequence, nullptr, 0);
    }
    record.early_us = int32_t(std::clamp<int64_t>(last_slot_ - record.received, -1000000, 1000000));
    stats_.early_sum += record.early_us;
    if (mono_us() >= next_report_)
        log_stats();
}

void Video::receive(Record& record)
{
    if (record.type == STREAM_BEGIN)
        begin_stream(record);
    else if (record.type == STREAM_END)
        end_stream();
    else if (record.type == VIDEO_FRAME && stream_.valid)
        receive_picture(record);
}

// The clip plays once, then its last picture (which changes nothing) repeats. The pad switches
// itself off after about 75 s without video, so standby has to keep sending.
void Video::show_standby()
{
    if (!in_standby_)
    {
        in_standby_ = true;
        standby_next_ = 0;
        next_report_ = mono_us() + REPORT_US;
        idr_requests_ = 0;
        stats_.standby = 0;
        log_line(TAG, "no picture from the PC; showing standby");
    }
    if (need_idr_)
    {
        standby_next_ = 0;
        need_idr_ = false; // answered by this full picture; Toffee's rule leaves it set only for PC video
    }
    if (send_checked(false, &standby_[standby_next_]))
    {
        ++stats_.standby;
        if (standby_next_ + 1 < standby_.size())
            ++standby_next_;
    } else
        standby_next_ = 0;
    if (mono_us() >= next_report_)
    {
        log_line(TAG, "STANDBY_STATS:pictures=%u idr_requests=%u", stats_.standby, idr_requests_.exchange(0));
        stats_.standby = 0;
        next_report_ = mono_us() + REPORT_US;
    }
}

void Video::log_stats()
{
    const auto& s = stats_;
    log_line(TAG,
             "PC_VIDEO_STATS:sent=%u skipped=%u failed=%u held=%u clock_only=%u idr=%u idr_requests=%u "
             "early_avg_us=%lld late_max_us=%lld clock_gap_max_us=%lld submit_max_us=%lld retries=%u "
             "retry_exhausted=%u packets_max=%u/%u",
             s.sent, s.skipped, s.failures, s.held, s.clock_only, s.tx.idr_frames, idr_requests_.load(),
             (long long)(s.sent ? s.early_sum / s.sent : 0), (long long)s.late_max, (long long)s.gap_max,
             (long long)s.submit_max, s.retries, s.exhausted, s.tx.idr_packets_max, s.tx.p_packets_max);
    stats_.late_max = stats_.gap_max = stats_.submit_max = 0;
    next_report_ = mono_us() + REPORT_US;
}

void Video::run()
{
    name_thread("video", 50);
    Record record;
    while (true)
    {
        if (link_.take(&record, 0))
        {
            receive(record);
            link_.complete(std::move(record));
            record = {};
            continue;
        }
        const int64_t now = mono_us();
        const bool pc = video_pc_active(mono_ms(), last_pc_ms_);
        int64_t clock;
        if (ready_ && !pc && tsf_.now(&clock))
        {
            show_standby();
            continue;
        }
        if (pc)
            in_standby_ = false;
        const int64_t give_up = schedule_.next_deadline + config_.slot_grace_us;
        if (ready_ && pc && schedule_.next_deadline && now >= give_up)
        {
            // The PC has nothing for this slot. Keep the pad's clock and picture going.
            if (config_.hold_frames && video_hold_allowed(started_, need_idr_))
            {
                if (send_checked(true, &hold_))
                    ++stats_.held;
            } else if (send_frame(true, nullptr))
                ++stats_.clock_only;
            continue;
        }
        int64_t until = now + 20000;
        if (ready_ && pc && schedule_.next_deadline)
            until = std::min(until, give_up);
        if (link_.take(&record, until))
        {
            receive(record);
            link_.complete(std::move(record));
            record = {};
        }
    }
}
