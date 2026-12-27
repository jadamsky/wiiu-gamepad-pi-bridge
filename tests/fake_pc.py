# SPDX-License-Identifier: GPL-2.0-only
"""A pretend PC app: streams a .drh file to padbridge the way Toffee does, and measures the answers."""
import json, socket, struct, threading, time, zlib
from gamepad_h264 import read_drh

BEGIN, FRAME, END, VIBRATE, AUDIO, PAIR, BRIGHTNESS = 1, 2, 3, 6, 7, 8, 9
HELLO, STATE, FRAME_DONE, READY, IDR_REQUEST, IDR_SENT, ERROR, INPUT = range(0x10, 0x18)
PERIOD = 16683
EARLY = 2500


def raw_us():
    return time.clock_gettime_ns(time.CLOCK_MONOTONIC_RAW) // 1000


def packet(kind, sequence, payload=b"", crc=None):
    return b"TVU1" + bytes([kind, 0, 0, 0]) + struct.pack("<III", sequence, len(payload), crc if crc is not None else zlib.crc32(payload)) + payload


BEGIN_PAYLOAD = b"TOFFEE-DRH-LOOP\0" + struct.pack("<IIII", 864, 480, 60, 0xFFFFFFFF)


class FakePc:
    def __init__(self, host, port, source="127.0.0.2"):
        self.s = socket.create_connection((host, port), 3, (source, 0))
        self.s.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.s.settimeout(None)
        self.events, self.input_lag, self.state = [], [], None
        self.version = None
        self.done = threading.Semaphore(3)
        self.ready, self.gamepad, self.closed = threading.Event(), threading.Event(), threading.Event()
        self.idr_wanted = threading.Event()
        self.counts = {k: 0 for k in ("inputs", "idr_requests", "idr_sent", "frames_done")}
        self.errors, self.sent_at = [], []
        self.early, self.phase, self.settled_through, self.newest = [], 0, -1, 0
        self.lock = threading.Lock()
        threading.Thread(target=self.receive, daemon=True).start()

    def write(self, data):
        with self.lock:
            self.s.sendall(data)

    def exactly(self, n):
        out = b""
        while len(out) < n:
            part = self.s.recv(n - len(out))
            if not part:
                raise ConnectionError
            out += part
        return out

    def receive(self):
        try:
            while True:
                head = self.exactly(20)
                assert head[:4] == b"TVB1", head
                kind = head[4]
                sequence, size, crc = struct.unpack_from("<III", head, 8)
                body = self.exactly(size)
                assert zlib.crc32(body) == crc
                if kind == HELLO:
                    self.version = struct.unpack_from("<H", body)[0]
                elif kind == STATE:
                    self.state = tuple(body)
                    (self.gamepad.set if body[0] else self.gamepad.clear)()
                elif kind == FRAME_DONE:
                    self.counts["frames_done"] += 1
                    self.steer(sequence, struct.unpack("<i", body)[0])
                    self.done.release()
                elif kind == READY:
                    self.ready.set()
                elif kind == IDR_REQUEST:
                    self.counts["idr_requests"] += 1
                    self.idr_wanted.set()
                elif kind == IDR_SENT:
                    self.counts["idr_sent"] += 1
                elif kind == ERROR:
                    self.errors.append(body.decode())
                elif kind == INPUT:
                    self.counts["inputs"] += 1
                    self.input_lag.append(raw_us() - struct.unpack_from("<Q", body, 100)[0])
        except (ConnectionError, OSError):
            self.closed.set()

    def steer(self, sequence, early):
        """Moves our picture clock until pictures reach the bridge EARLY us before their turn. The same
        rule as CaptureSteering in the PC app, without its growing safety distance."""
        self.early.append(early)
        if sequence <= self.settled_through:
            return
        error = early - EARLY
        if error > PERIOD // 2:  # it waits behind another picture, or missed its turn: skip ahead
            self.settled_through = self.newest
            self.phase += min(error, 3 * PERIOD)
        else:
            self.phase += max(-500, min(500, error // 8))

    def begin(self):
        self.write(packet(BEGIN, 5, BEGIN_PAYLOAD))
        assert self.ready.wait(2), "no STREAM_READY"

    def stream(self, records, count=None, audio=True, vibrate_at=None, jitter=None, steer=True, clog_at=None):
        """Sends pictures at 59.94 Hz with at most three outstanding. When the pad asks for a full
        picture, skips ahead to the next one in the file, since a file cannot be re-encoded.
        clog_at: hold that picture and the two after it back, then send all three at once."""
        stop = threading.Event()
        if audio:
            threading.Thread(target=self.sound, args=(stop,), daemon=True).start()
        self.idr_wanted.clear()
        number, at, deadline = 0, 0, raw_us()
        self.settled_through, held = -1, b""
        while at < len(records) and (count is None or number < count):
            deadline += PERIOD + (self.phase if steer else 0)
            self.phase = 0
            extra = jitter() if jitter else 0
            time.sleep(max(0, (deadline + extra - raw_us()) / 1e6))
            if self.idr_wanted.is_set() and not records[at][0]:
                while at < len(records) and not records[at][0]:
                    at += 1
                if at >= len(records):
                    break
            if records[at][0]:
                self.idr_wanted.clear()
            if vibrate_at == number:
                self.write(packet(VIBRATE, 0, struct.pack("<I", 300)))
            if not self.done.acquire(timeout=2):
                raise RuntimeError("the bridge stopped confirming pictures")
            self.sent_at.append((raw_us(), at))
            held += packet(FRAME, number, records[at])
            if clog_at is None or not clog_at <= number < clog_at + 2:
                self.write(held)
                held = b""
            number += 1
            self.newest = number
            at += 1
        stop.set()
        return number

    def sound(self, stop):
        block, deadline = bytes(8 + 240), raw_us()
        while not stop.is_set():
            deadline += 10000
            time.sleep(max(0, (deadline - raw_us()) / 1e6))
            try:
                self.write(packet(AUDIO, 0, block))
            except OSError:
                return

    def end(self):
        self.write(packet(END, 0))

    def close(self):
        self.s.close()
