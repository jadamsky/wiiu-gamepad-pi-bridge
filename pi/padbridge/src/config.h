// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <arpa/inet.h>
#include <cstdint>
#include <string>
#include <vector>

struct Config {
    // The PC's side
    std::string listen_address = "0.0.0.0";
    std::string listen_device;            // for example eth0; empty = any interface
    uint16_t listen_port = 50200;
    std::vector<in_addr_t> allowed;       // clients that may connect; empty = nobody

    // The GamePad's side. The addresses are fixed by the GamePad's firmware.
    std::string console_address = "192.168.1.10";
    std::string pad_address = "192.168.1.11";
    int tos = 0xa0;                       // Wi-Fi video queue (TID 5), as the console uses

    // Radio clock
    std::string tsf_path = "/sys/class/net/wlan0/tsf"; // "fake" = host clock, for tests
    int64_t tsf_cached_us = 100;          // faster reads come from the driver's cache: ignore them
    int64_t ts_offset_us = 0;             // added to every media timestamp

    // Sender
    int64_t slot_grace_us = 1000;         // how late a picture may be before its slot is given up
    unsigned audio_prime = 3;             // 10 ms chunks buffered before sound starts
    bool hold_frames = true;              // send an "unchanged" picture in a missed slot

    std::string run_dir = "/run/padbridge"; // pairing requests and state

    in_addr_t console_ip() const { return inet_addr(console_address.c_str()); }
    in_addr_t pad_ip() const { return inet_addr(pad_address.c_str()); }
};
