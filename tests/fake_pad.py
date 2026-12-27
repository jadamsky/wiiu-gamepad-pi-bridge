# SPDX-License-Identifier: GPL-2.0-only
# Based on Vanilla (https://github.com/vanilla-wiiu/vanilla), GPL-2.0, by its contributors.
"""A pretend Wii U GamePad, written from Vanilla's packet formats (lib/gamepad/*.c).

It answers the console's commands, sends 180 input reports a second, checks every video and sound
packet, asks for a full picture when it cannot decode, and saves what it would have shown.

    python fake_pad.py --console 127.0.0.10 --pad 127.0.0.11 --seconds 12 --video pad.h264 --report pad.json
"""
import argparse, json, random, select, socket, struct, time
from gamepad_h264 import Rebuilder

EEPROM_REPLY = 0x304


def raw_us():
    return time.clock_gettime_ns(time.CLOCK_MONOTONIC_RAW) // 1000


def signed32(v):
    return (v + 0x80000000) % 0x100000000 - 0x80000000


class Pad:
    def __init__(self, a):
        self.a = a
        self.rng = random.Random(a.seed)
        self.sock = {}
        for port in (50110, 50120, 50121, 50122, 50123, 50125):
            s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1 << 20)
            s.bind((a.pad, port))
            s.setblocking(False)
            self.sock[port] = s
        self.video = open(a.video, "wb") if a.video else None
        self.rebuild = Rebuilder()
        self.r = dict(commands=0, uvc_byte3_nonzero=0, brightness=[], formats=0, standby_formats=0, audio=0, vibrate=0,
                      audio_gaps=0, video_packets=0, dropped=0, sequence_gaps=0, pictures=0, idrs=0, broken=0,
                      undecodable=0, idr_requests=0, bad_packets=0, inputs=0, largest_payload=0)
        self.errors, self.format_times, self.format_stamps, self.shown = [], [], [], []
        self.sequence = self.audio_sequence = None
        self.chunks, self.whole, self.idr, self.stamp = [], False, False, None
        self.have_reference = False
        self.last_request = 0
        self.loudest = self.tone_samples = self.crossings = self.last_sample = 0
        self.all_stamps, self.picture_stamps = set(), []

    def send(self, port, data):
        self.sock[port].sendto(data, (self.a.console, port - 100))

    def request_idr(self):
        now = raw_us()
        if now - self.last_request > 16000:  # the real pad repeats it every frame until it can decode
            self.last_request = now
            self.r["idr_requests"] += 1
            self.send(50110, b"\1\0\0\0")

    def command(self, d):
        kind, query, size, seq = struct.unpack_from("<4H", d)
        body = d[8:]
        if kind != 0:
            return
        self.r["commands"] += 1
        if len(body) != size:
            self.r["bad_packets"] += 1
            return
        self.send(50123, struct.pack("<4H", 1, query, 0, seq))
        if query == 1:
            if body[3]:
                self.r["uvc_byte3_nonzero"] += 1  # a real GamePad would now be stuck in Wii mode
            reply = bytes.fromhex("0080008000800000" "0000000000000100")
        elif query == 0:
            head = bytes([0x7E, 1, 0, 0, 0, 9, body[6], body[7], 0, 0])
            payload = b""
            if body[6:8] == b"\5\6":
                payload = bytes(EEPROM_REPLY)
            elif body[6:8] == b"\5\x14":
                self.r["brightness"].append(body[12])
            reply = head + struct.pack(">H", len(payload)) + payload
        else:
            reply = b""
        self.send(50123, struct.pack("<4H", 2, query, len(reply), seq) + reply)

    def sound(self, d):
        now = raw_us()
        if d[0] & 4:  # format packet: this is the pad's video clock
            stamp = struct.unpack_from("<I", d, 8)[0]
            if len(d) != 32:
                self.r["bad_packets"] += 1
            if d[4] == 0x11:
                self.r["standby_formats"] += 1
            else:
                self.format_times.append(now)
                self.format_stamps.append(stamp)
            self.r["formats"] += 1
            self.all_stamps.add(stamp)
            self.errors.append(signed32(now - stamp))
            return
        seq = (d[0] & 3) << 8 | d[1]
        if len(d) != 968 or struct.unpack_from(">H", d, 2)[0] != 960:
            self.r["bad_packets"] += 1
        if self.audio_sequence is not None and seq != (self.audio_sequence + 1) & 1023:
            self.r["audio_gaps"] += 1
        self.audio_sequence = seq
        self.r["audio"] += 1
        self.r["vibrate"] += bool(d[0] & 8)
        left = struct.unpack_from("<480h", d, 8)[::2] if len(d) == 968 else ()
        self.loudest = max(self.loudest, *map(abs, left), 0)
        if any(left):  # rising zero crossings per second of sound: the pitch of a plain tone
            self.tone_samples += len(left)
            self.crossings += sum(a < 0 <= b for a, b in zip((self.last_sample, *left), left))
        self.last_sample = left[-1] if left else 0

    def picture_done(self):
        now = raw_us()
        idr = self.idr
        if idr or self.have_reference:
            self.have_reference = True
            self.r["pictures"] += 1
            self.r["idrs"] += idr
            self.shown.append((now, len(b"".join(self.chunks))))
            if self.video:
                self.video.write(self.rebuild.picture(idr, b"".join(self.chunks)))
        else:
            self.r["undecodable"] += 1
            self.request_idr()

    def picture_packet(self, d):
        if self.a.drop and self.rng.random() < self.a.drop:
            self.r["dropped"] += 1
            return
        self.r["video_packets"] += 1
        seq, flags = (d[0] & 3) << 8 | d[1], d[2]
        size, stamp = (flags & 7) << 8 | d[3], struct.unpack_from(">I", d, 4)[0]
        payload = d[16:]
        self.r["largest_payload"] = max(self.r["largest_payload"], len(payload))
        if d[0] >> 2 != 0x3C or len(payload) != size or d[8:11] != b"\x83\x85\6":
            self.r["bad_packets"] += 1
            return
        gap = self.sequence is not None and seq != (self.sequence + 1) & 1023
        self.sequence = seq
        if gap:
            self.r["sequence_gaps"] += 1
            self.whole = False
        if flags & 0x40:
            self.chunks, self.whole = [b""], True
            self.idr, self.stamp = 0x80 in d[11:16], stamp
            self.picture_stamps.append(stamp)
        if not self.whole or stamp != self.stamp:
            if self.have_reference:
                self.r["broken"] += 1
            self.have_reference = False
            self.request_idr()
            return
        self.chunks[-1] += payload
        if flags & 0x10:
            if len(self.chunks) != 5 or not flags & 0x20:
                self.r["bad_packets"] += 1
            self.picture_done()
            self.whole = False
        elif flags & 0x20:
            self.chunks.append(b"")

    def run(self):
        start = raw_us()
        next_input, count = start, 0
        handlers = {50123: self.command, 50121: self.sound, 50120: self.picture_packet}
        by_socket = {s: handlers[p] for p, s in self.sock.items() if p in handlers}
        off = [tuple(float(x) for x in span.split("-")) for span in self.a.off]
        while (now := raw_us()) < start + self.a.seconds * 1e6:
            t = (now - start) / 1e6
            asleep = any(a <= t < b for a, b in off)
            if now >= next_input:
                if not asleep:
                    # Byte 0-1 sequence; bytes 100-107 carry our send time so the PC can measure input lag.
                    report = bytearray(128)
                    struct.pack_into(">H", report, 0, count & 0xFFFF)
                    struct.pack_into("<Q", report, 100, raw_us())
                    self.send(50122, bytes(report))
                    count += 1
                next_input = max(next_input + 5556, now - 20000)
            for s in select.select(by_socket, [], [], max(0, (next_input - raw_us()) / 1e6))[0]:
                try:
                    while True:
                        d = s.recv(4096)
                        if not asleep:
                            by_socket[s](d)
                except BlockingIOError:
                    pass
        self.r["inputs"] = count
        self.r.update(loudest=self.loudest, tone_hz=round(self.crossings * 24000 / max(self.tone_samples, 1)))
        # Every picture needs a clock packet with the same time. They come through different sockets, so
        # their order here says nothing; the last one may still be on its way.
        self.r["pictures_without_clock"] = sum(s not in self.all_stamps for s in self.picture_stamps[:-1])
        if self.video:
            self.video.close()
        gaps = sorted(b - a for a, b in zip(self.format_stamps, self.format_stamps[1:]))
        late = sorted(b - a for a, b in zip(self.format_times, self.format_times[1:]))
        errors = sorted(self.errors)
        pick = lambda v, q: v[min(len(v) - 1, int(len(v) * q))] if v else None
        self.r.update(stamp_step_us=[pick(gaps, q) for q in (0.01, 0.5, 0.99)],
                      arrival_step_us=[pick(late, q) for q in (0.01, 0.5, 0.99)],
                      stamp_error_us=[pick(errors, q) for q in (0, 0.5, 0.99, 1)])
        if self.a.report:
            with open(self.a.report, "w") as f:
                json.dump({**self.r, "shown": self.shown}, f)
        return self.r


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--console", default="127.0.0.10")
    ap.add_argument("--pad", default="127.0.0.11")
    ap.add_argument("--seconds", type=float, default=12)
    ap.add_argument("--video")
    ap.add_argument("--report")
    ap.add_argument("--drop", type=float, default=0, help="chance of losing each video packet")
    ap.add_argument("--off", action="append", default=[], help="switched off from-to seconds, e.g. 4-8")
    ap.add_argument("--seed", type=int, default=1)
    print(json.dumps(Pad(ap.parse_args()).run()))
