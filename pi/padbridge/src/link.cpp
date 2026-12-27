// SPDX-License-Identifier: GPL-3.0-only
#include "link.h"
#include <chrono>
#include <cstdlib>
#include <net/if.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <random>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

namespace {
constexpr const char* TAG = "link";

// Same result as toffee_crc32, but by table: that one works bit by bit, which costs the Pi about
// 0.1 ms for every 10 KB picture.
uint32_t crc32_fast(const uint8_t* data, size_t length)
{
    static const auto table = [] {
        std::array<std::array<uint32_t, 256>, 4> t{};
        for (uint32_t i = 0; i < 256; ++i)
        {
            uint32_t c = i;
            for (int bit = 0; bit < 8; ++bit)
                c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1u)));
            t[0][i] = c;
        }
        for (uint32_t i = 0; i < 256; ++i)
            for (int k = 1; k < 4; ++k)
                t[k][i] = (t[k - 1][i] >> 8) ^ t[0][t[k - 1][i] & 255];
        return t;
    }();
    uint32_t crc = 0xffffffffu;
    for (; length >= 4; data += 4, length -= 4)
    {
        crc ^= record_get_u32(data);
        crc = table[3][crc & 255] ^ table[2][(crc >> 8) & 255] ^ table[1][(crc >> 16) & 255] ^ table[0][crc >> 24];
    }
    while (length--)
        crc = (crc >> 8) ^ table[0][(crc ^ *data++) & 255];
    return ~crc;
}
} // namespace

Link::Link(const Config& config, Handlers handlers) : config_(config), handlers_(std::move(handlers))
{
    if (crc32_fast(reinterpret_cast<const uint8_t*>("123456789"), 9) != 0xcbf43926u)
        abort();
    boot_id_ = std::random_device{}();
    parser_.context = this;
    parser_.reserve = reserve;
    parser_.finish = finish;
    buffers_.resize(SLOTS);
    for (auto& buffer : buffers_)
        buffer.reserve(MAX_USB_PAYLOAD);
}

bool Link::start()
{
    listener_ = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    const int on = 1;
    setsockopt(listener_, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on));
    if (!config_.listen_device.empty() &&
        setsockopt(listener_, SOL_SOCKET, SO_BINDTODEVICE, config_.listen_device.c_str(),
                   socklen_t(config_.listen_device.size() + 1)) != 0)
    {
        log_line(TAG, "cannot listen on %s only: %s", config_.listen_device.c_str(), strerror(errno));
        return false;
    }
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(config_.listen_port);
    address.sin_addr.s_addr = inet_addr(config_.listen_address.c_str());
    if (bind(listener_, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0 || listen(listener_, 2) != 0)
    {
        log_line(TAG, "cannot listen on %s:%u: %s", config_.listen_address.c_str(), config_.listen_port, strerror(errno));
        return false;
    }
    log_line(TAG, "waiting for the PC on %s port %u", config_.listen_device.empty() ? config_.listen_address.c_str() : config_.listen_device.c_str(), config_.listen_port);
    std::thread([this] { serve(); }).detach();
    std::thread([this] { announce(); }).detach();
    return true;
}

void Link::attach(int fd, const char* name)
{
    const int on = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));
    // Notice within a few seconds when the PC vanishes without closing (crash, unplugged cable).
    setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof(on));
    const int idle = 2, interval = 1, count = 3, timeout = 4000;
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof(idle));
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, &interval, sizeof(interval));
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT, &count, sizeof(count));
    setsockopt(fd, IPPROTO_TCP, TCP_USER_TIMEOUT, &timeout, sizeof(timeout));
    record_reset(&parser_);
    {
        std::lock_guard lock(send_mutex_);
        client_ = fd;
    }
    log_line(TAG, "PC connected from %s", name);
    send_state();
}

void Link::detach(const char* why)
{
    int fd;
    {
        std::lock_guard lock(send_mutex_);
        fd = client_.exchange(-1);
    }
    if (fd < 0)
        return;
    close(fd);
    log_line(TAG, "PC disconnected (%s)", why);
    // Unplayed pictures are useless now. End the stream so the GamePad gets the standby picture.
    std::lock_guard lock(mutex_);
    if (receiving_.payload.capacity())
    {
        buffers_.push_back(std::move(receiving_.payload));
        --in_use_;
    }
    receiving_ = {};
    for (auto& record : queue_)
        if (record.payload.capacity())
        {
            buffers_.push_back(std::move(record.payload));
            --in_use_;
        }
    queue_.clear();
    Record end;
    end.type = STREAM_END;
    queue_.push_back(std::move(end));
    ready_.notify_one();
}

void Link::serve()
{
    name_thread("pc-receive", 40);
    static uint8_t buffer[65536];
    while (true)
    {
        const int client = client_.load();
        pollfd watch[2] = {{listener_, POLLIN, 0}, {client, POLLIN, 0}};
        if (poll(watch, client >= 0 ? 2 : 1, 1000) <= 0)
            continue;
        if (watch[0].revents)
        {
            sockaddr_in peer{};
            socklen_t size = sizeof(peer);
            const int fd = accept4(listener_, reinterpret_cast<sockaddr*>(&peer), &size, SOCK_CLOEXEC);
            if (fd >= 0)
            {
                char name[INET_ADDRSTRLEN];
                inet_ntop(AF_INET, &peer.sin_addr, name, sizeof(name));
                bool allowed = false;
                for (const auto address : config_.allowed)
                    allowed |= address == peer.sin_addr.s_addr;
                if (allowed)
                {
                    detach("replaced by a new connection");
                    attach(fd, name);
                } else
                {
                    log_line(TAG, "refused a connection from %s", name);
                    close(fd);
                }
                continue;
            }
        }
        if (client >= 0 && watch[1].revents)
        {
            const ssize_t n = recv(client, buffer, sizeof(buffer), 0);
            if (n > 0)
                record_feed(&parser_, buffer, size_t(n));
            else if (n == 0)
                detach("closed by the PC");
            else if (errno != EINTR && errno != EAGAIN)
                detach(strerror(errno));
        }
    }
}

uint8_t* Link::reserve(void* opaque, uint8_t type, uint32_t sequence, uint32_t length)
{
    auto& self = *static_cast<Link*>(opaque);
    self.is_small_ = type != STREAM_BEGIN && type != VIDEO_FRAME && type != STREAM_END;
    self.receiving_.type = type;
    self.receiving_.sequence = sequence;
    if (self.is_small_)
        return self.small_.data(); // record_feed limits these to at most ADPCM_BLOCK_BYTES
    std::unique_lock lock(self.mutex_);
    self.space_.wait(lock, [&] { return !self.buffers_.empty(); });
    self.receiving_.payload = std::move(self.buffers_.back());
    self.buffers_.pop_back();
    ++self.in_use_;
    self.receiving_.payload.resize(length);
    return self.receiving_.payload.data();
}

void Link::finish(void* opaque, uint32_t crc)
{
    auto& self = *static_cast<Link*>(opaque);
    const uint8_t* data = self.is_small_ ? self.small_.data() : self.receiving_.payload.data();
    const size_t length = self.is_small_ ? self.parser_.length : self.receiving_.payload.size();
    const bool intact = crc32_fast(data, length) == crc;
    if (self.is_small_)
    {
        if (!intact)
            return;
        switch (self.receiving_.type)
        {
        case AUDIO_DATA_ADPCM:
            self.handlers_.audio(data, length);
            break;
        case VIBRATE:
            self.handlers_.vibrate(record_get_u32(data));
            break;
        case GAMEPAD_BRIGHTNESS:
            self.handlers_.brightness(record_get_u32(data));
            break;
        case PAIR_RESET:
            if (record_get_u32(data) == PAIR_RESET_MAGIC)
                self.handlers_.pair(data[4]);
            break;
        }
        return;
    }
    if (!intact)
        self.send_error("picture checksum mismatch");
    std::lock_guard lock(self.mutex_);
    if (intact)
    {
        self.receiving_.received = mono_us();
        self.queue_.push_back(std::move(self.receiving_));
        self.ready_.notify_one();
    } else
    {
        self.buffers_.push_back(std::move(self.receiving_.payload));
        --self.in_use_;
    }
    self.receiving_ = {};
}

bool Link::take(Record* record, int64_t until)
{
    std::unique_lock lock(mutex_);
    if (queue_.empty() && until > mono_us())
        ready_.wait_until(lock, std::chrono::steady_clock::time_point(std::chrono::microseconds(until)),
                          [this] { return !queue_.empty(); });
    if (queue_.empty())
        return false;
    *record = std::move(queue_.front());
    queue_.pop_front();
    return true;
}

void Link::complete(Record&& record)
{
    if (record.payload.capacity())
    {
        std::lock_guard lock(mutex_);
        buffers_.push_back(std::move(record.payload));
        --in_use_;
        space_.notify_one();
    }
    if (record.type == VIDEO_FRAME)
    {
        // The original app ignores this payload, so it still works with this bridge.
        uint8_t early[4];
        record_put_u32(early, uint32_t(record.early_us));
        send(BRIDGE_FRAME_DONE, record.sequence, early, sizeof(early));
    }
}

void Link::send(uint8_t type, uint32_t sequence, const void* payload, size_t length)
{
    uint8_t record[RECORD_HEADER_SIZE + BRIDGE_MAX_PAYLOAD];
    const size_t size = bridge_encode(record, type, sequence, payload, length);
    std::lock_guard lock(send_mutex_);
    const int fd = client_.load();
    if (fd < 0 || !size)
        return;
    size_t sent = 0;
    const int64_t deadline = mono_us() + 20000;
    while (sent < size)
    {
        const ssize_t n = ::send(fd, record + sent, size - sent, MSG_NOSIGNAL | MSG_DONTWAIT);
        if (n > 0)
        {
            sent += size_t(n);
            continue;
        }
        if (n < 0 && errno == EINTR)
            continue;
        const bool full = n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK);
        if (full && !sent)
        {
            ++dropped_; // the PC is not reading: skip this whole record
            return;
        }
        if (!full || mono_us() > deadline)
        {
            shutdown(fd, SHUT_RDWR); // half a record would corrupt the stream; the receiver cleans up
            return;
        }
        pollfd room{fd, POLLOUT, 0};
        poll(&room, 1, 5);
    }
}

void Link::send_state()
{
    const auto state = handlers_.state();
    send(BRIDGE_STATE, 0, state.data(), state.size());
}

void Link::send_error(const char* message)
{
    log_line(TAG, "PC_STREAM_ERROR:%s", message);
    send(BRIDGE_ERROR, 0, message, strnlen(message, BRIDGE_MAX_PAYLOAD));
}

void Link::announce()
{
    name_thread("pc-announce", 0);
    uint8_t hello[8] = {BRIDGE_PROTOCOL_VERSION & 0xff, BRIDGE_PROTOCOL_VERSION >> 8, 0, 0};
    record_put_u32(hello + 4, boot_id_);
    while (true)
    {
        send(BRIDGE_HELLO, 0, hello, sizeof(hello));
        send_state();
        sleep_ms(BRIDGE_STATE_PERIOD_MS);
    }
}
