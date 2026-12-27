// SPDX-License-Identifier: GPL-3.0-only
// padbridge: makes a Raspberry Pi look like a Wii U to a GamePad, and streams a PC to it.
#include "audio.h"
#include "config.h"
#include "link.h"
#include "pad.h"
#include "tsf.h"
#include "video.h"
#include <csignal>
#include <cstdlib>
#include <fstream>
#include <getopt.h>
#include <sys/mman.h>
#include <unistd.h>

namespace {
void usage()
{
    puts("padbridge [options]\n"
         "  --allow ADDRESS        PC that may connect (repeat for more; required)\n"
         "  --listen ADDRESS       address to listen on (default 0.0.0.0)\n"
         "  --device NAME          listen on this network device only, for example eth0\n"
         "  --port N               TCP port (default 50200)\n"
         "  --tsf PATH             radio clock file (default /sys/class/net/wlan0/tsf; 'fake' for tests)\n"
         "  --tsf-cached-us N      ignore clock reads faster than this (default 100)\n"
         "  --ts-offset-us N       shift all media timestamps (default 0)\n"
         "  --slot-grace-us N      wait this long for a late picture (default 1000)\n"
         "  --audio-prime N        10 ms sound chunks to buffer (default 3)\n"
         "  --no-hold              do not send 'unchanged' pictures in missed slots\n"
         "  --console ADDRESS      our address on the GamePad's network (default 192.168.1.10)\n"
         "  --pad ADDRESS          the GamePad's address (default 192.168.1.11)\n"
         "  --run-dir PATH         pairing requests and state (default /run/padbridge)\n"
         "  --probe-tsf SECONDS    test the radio clock and exit");
}

// The pairing tool leaves its code here while it runs; the PC app shows it as four symbols.
int pairing_code(const std::string& run_dir)
{
    std::ifstream file(run_dir + "/pairing");
    int code = -1;
    return file >> code && code >= 0 && code <= 255 ? code : -1;
}

// systemd watches for this file and starts the pairing tool, which needs more rights than we have.
void request_pairing(const std::string& run_dir, uint8_t code)
{
    const std::string path = run_dir + "/pair-request", temporary = path + ".new";
    {
        std::ofstream file(temporary);
        file << int(code) << '\n';
        if (!file.flush())
        {
            log_line("main", "cannot write %s", temporary.c_str());
            return;
        }
    }
    if (rename(temporary.c_str(), path.c_str()) == 0)
        log_line("main", "the PC asked to pair a GamePad");
}
} // namespace

int main(int argc, char** argv)
{
    Config config;
    int probe = 0;
    enum { ALLOW = 1, LISTEN, DEVICE, PORT, TSF, CACHED, OFFSET, GRACE, PRIME, NO_HOLD, CONSOLE, PAD, RUN_DIR, PROBE, HELP };
    const option options[] = {{"allow", 1, nullptr, ALLOW},          {"listen", 1, nullptr, LISTEN},
                              {"device", 1, nullptr, DEVICE},        {"port", 1, nullptr, PORT},
                              {"tsf", 1, nullptr, TSF},              {"tsf-cached-us", 1, nullptr, CACHED},
                              {"ts-offset-us", 1, nullptr, OFFSET},  {"slot-grace-us", 1, nullptr, GRACE},
                              {"audio-prime", 1, nullptr, PRIME},    {"no-hold", 0, nullptr, NO_HOLD},
                              {"console", 1, nullptr, CONSOLE},      {"pad", 1, nullptr, PAD},
                              {"run-dir", 1, nullptr, RUN_DIR},      {"probe-tsf", 1, nullptr, PROBE},
                              {"help", 0, nullptr, HELP},            {}};
    for (int choice; (choice = getopt_long(argc, argv, "", options, nullptr)) != -1;)
        switch (choice)
        {
        case ALLOW:
        {
            in_addr address;
            if (!inet_aton(optarg, &address))
            {
                fprintf(stderr, "bad address: %s\n", optarg);
                return 2;
            }
            config.allowed.push_back(address.s_addr);
            break;
        }
        case LISTEN: config.listen_address = optarg; break;
        case DEVICE: config.listen_device = optarg; break;
        case PORT: config.listen_port = uint16_t(atoi(optarg)); break;
        case TSF: config.tsf_path = optarg; break;
        case CACHED: config.tsf_cached_us = atoll(optarg); break;
        case OFFSET: config.ts_offset_us = atoll(optarg); break;
        case GRACE: config.slot_grace_us = atoll(optarg); break;
        case PRIME: config.audio_prime = unsigned(std::clamp(atoi(optarg), 1, 5)); break;
        case NO_HOLD: config.hold_frames = false; break;
        case CONSOLE: config.console_address = optarg; break;
        case PAD: config.pad_address = optarg; break;
        case RUN_DIR: config.run_dir = optarg; break;
        case PROBE: probe = atoi(optarg); break;
        case HELP: usage(); return 0;
        default: usage(); return 2;
        }

    TsfClock tsf(config.tsf_path, config.tsf_cached_us, config.ts_offset_us);
    if (probe > 0)
        return tsf.probe(probe);
    if (config.allowed.empty())
    {
        fputs("--allow is required: say which PC may connect\n", stderr);
        return 2;
    }

    // Block these before any thread starts, so only sigwait below sees them.
    sigset_t signals;
    sigemptyset(&signals);
    sigaddset(&signals, SIGINT);
    sigaddset(&signals, SIGTERM);
    pthread_sigmask(SIG_BLOCK, &signals, nullptr);
    if (mlockall(MCL_CURRENT | MCL_FUTURE) != 0)
        log_line("main", "memory is not locked (%s); rare hitches are possible", strerror(errno));

    // The parts refer to each other, so the callbacks look them up through these pointers.
    static Audio audio(config, tsf);
    static Video* video = nullptr;
    static Pad* pad = nullptr;
    static Link link(config, {
        .audio = [](const uint8_t* block, size_t length) { audio.push_adpcm(block, length); },
        .vibrate = [](uint32_t ms) { audio.vibrate(ms); },
        .brightness = [](uint32_t level) { pad->set_brightness(level); },
        .pair = [&config](uint8_t code) { request_pairing(config.run_dir, code); },
        .state = [&config]() -> std::array<uint8_t, 4> {
            const int code = pairing_code(config.run_dir);
            return {uint8_t(video->ready()), uint8_t(code >= 0), uint8_t(code >= 0 ? code : 0), 0};
        },
    });
    static Video the_video(config, link, audio, tsf);
    static Pad the_pad(config, link, the_video);
    video = &the_video;
    pad = &the_pad;

    const int video_socket = udp_bind(config, 50020), audio_socket = udp_bind(config, 50021);
    if (video_socket < 0 || audio_socket < 0)
        return 1;
    // The GamePad's replies on these two ports are not needed; keep their queues tiny.
    const int tiny = 2048;
    setsockopt(video_socket, SOL_SOCKET, SO_RCVBUF, &tiny, sizeof(tiny));
    setsockopt(audio_socket, SOL_SOCKET, SO_RCVBUF, &tiny, sizeof(tiny));

    tsf.start();
    if (!the_video.start(video_socket, audio_socket))
    {
        log_line("main", "the built-in standby picture is damaged");
        return 1;
    }
    audio.start(audio_socket, the_video.ready_flag());
    if (!the_pad.start() || !link.start())
        return 1;

    int signal = 0;
    sigwait(&signals, &signal);
    log_line("main", "stopping");
    _exit(0); // threads hold only sockets, which the kernel closes
}
