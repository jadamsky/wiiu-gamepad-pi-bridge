# SPDX-License-Identifier: GPL-2.0-only
"""End-to-end tests of padbridge on one Linux machine: fake PC -> padbridge -> fake GamePad.

    python3 run_tests.py PADBRIDGE TEST.drh [names...]

Each test has its own loopback addresses, so they can all run at once.
"""
import json, os, random, struct, subprocess, sys, tempfile, time
from concurrent.futures import ThreadPoolExecutor
import fake_pc
from gamepad_h264 import escape, read_drh, read_record

HERE = os.path.dirname(os.path.abspath(__file__))
BRIDGE, STREAM = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2])
RECORDS = read_drh(STREAM)


class Rig:
    """One padbridge and, on request, one fake GamePad."""

    def __init__(self, index, *options):
        self.dir = tempfile.mkdtemp(prefix="padbridge-")
        self.net = f"127.0.{index}."
        self.port = 50200
        self.log_path = self.dir + "/log"
        self.log_file = open(self.log_path, "w")
        self.process = subprocess.Popen(
            [BRIDGE, "--allow", self.net + "2", "--listen", self.net + "1", "--tsf", "fake", "--console", self.net + "10",
             "--pad", self.net + "11", "--run-dir", self.dir, *options], stderr=self.log_file)
        for _ in range(100):
            if "waiting for the PC" in self.log():
                return
            time.sleep(0.02)
        raise RuntimeError("padbridge did not start:\n" + self.log())

    def log(self):
        return open(self.log_path).read()

    def pad(self, seconds, *options):
        self.report, self.video = self.dir + "/pad.json", self.dir + "/pad.h264"
        return subprocess.Popen([sys.executable, HERE + "/fake_pad.py", "--console", self.net + "10", "--pad", self.net + "11",
                                 "--seconds", str(seconds), "--video", self.video, "--report", self.report, *options],
                                stdout=subprocess.DEVNULL)

    def pc(self, last=2):
        return fake_pc.FakePc(self.net + "1", self.port, f"{self.net}{last}")

    def result(self, pad):
        assert pad.wait(60) == 0, "fake pad failed"
        return json.load(open(self.report))

    def stop(self):
        alive = self.process.poll() is None
        self.process.terminate()
        self.process.wait(5)
        assert alive, "padbridge crashed:\n" + self.log()


def packet_payload(record):
    return b"".join(read_record(record)[1])


def h264_pictures(path):
    """Slices of an Annex-B file, headers removed: enough to compare content bit for bit."""
    return [nal[4:] for nal in open(path, "rb").read().split(b"\0\0\0\1")[1:] if nal[0] & 31 in (1, 5)]


def quantiles(values):
    v = sorted(values)
    return [v[len(v) // 2], v[len(v) * 99 // 100], v[-1]]


def check_format(r):
    assert r["bad_packets"] == 0, f"malformed packets: {r['bad_packets']}"
    assert r["pictures_without_clock"] == 0, r["pictures_without_clock"]
    assert r["uvc_byte3_nonzero"] == 0, "a query that would put the GamePad into Wii mode"
    assert r["largest_payload"] <= 1400
    assert -2500 < r["stamp_error_us"][0] and r["stamp_error_us"][2] < 20000, r["stamp_error_us"]


def test_stream(i):
    """600 pictures arrive complete, in order, bit for bit, on an even 59.94 Hz clock."""
    rig = Rig(i)
    pad = rig.pad(12.5)
    pc = rig.pc()
    assert pc.gamepad.wait(5), "GamePad never became ready"
    pc.begin()
    sent = pc.stream(RECORDS, vibrate_at=100)
    time.sleep(0.3)
    pc.end()
    r = rig.result(pad)
    rig.stop()
    check_format(r)
    assert not pc.errors, pc.errors
    assert pc.version == 4
    assert sent == pc.counts["frames_done"] == len(RECORDS)
    assert r["broken"] == r["sequence_gaps"] == r["undecodable"] == 0, r
    got = h264_pictures(rig.video)
    # Skip standby and "unchanged" pictures: what remains must be the sent pictures, in order.
    wanted = [escape(packet_payload(x)) for x in RECORDS]
    at = 0
    for picture in got:
        if at < len(wanted) and picture == wanted[at]:
            at += 1
    assert at == len(wanted), f"only {at} of {len(wanted)} pictures arrived in order"
    assert 9000 < r["stamp_step_us"][0] and abs(r["stamp_step_us"][1] - 16683) <= 2, r["stamp_step_us"]
    assert r["audio"] > 900 and r["audio_gaps"] == 0, r
    assert 25 <= r["vibrate"] <= 40, f"300 ms of rumble gave {r['vibrate']} packets"
    # Lag from the PC's send to the GamePad's last packet of that picture.
    arrivals = {size: [] for _, size in r["shown"]}
    for t, size in r["shown"]:
        arrivals[size].append(t)
    lags = []
    for t, index in pc.sent_at:
        later = [x for x in arrivals.get(len(packet_payload(RECORDS[index])), []) if 0 <= x - t < 60000]
        if later:
            lags.append(later[0] - t)
    settled = lags[len(lags) // 3:]
    assert quantiles(settled)[0] < 6000, f"pictures wait too long: {quantiles(settled)}"
    return f"picture lag us {quantiles(settled)}, input lag us {quantiles(pc.input_lag)}, inputs {pc.counts['inputs']}/{r['inputs']}, stamp step {r['stamp_step_us']}"


def test_clog(i):
    """The network holds three pictures back and then delivers all at once. The lag must not stay."""
    rig = Rig(i)
    pad = rig.pad(7)
    pc = rig.pc()
    assert pc.gamepad.wait(5)
    pc.begin()
    pc.stream(RECORDS, 300, clog_at=150)
    pc.end()
    r = rig.result(pad)
    rig.stop()
    check_format(r)
    assert r["broken"] == r["undecodable"] == 0, r
    worst, after = max(pc.early[150:160]), quantiles(pc.early[-100:])
    assert worst > fake_pc.PERIOD, f"the pictures never queued up: {worst}"
    assert after[0] < 4000, f"the lag stayed: pictures wait {after} us"
    return f"waited up to {worst} us, later {after} us"


def test_decodes(i):
    """ffmpeg decodes what the GamePad received without one error, including pictures sent late."""
    rig = Rig(i)
    pad = rig.pad(8)
    pc = rig.pc()
    assert pc.gamepad.wait(5)
    pc.begin()
    rng = random.Random(4)
    pc.stream(RECORDS, 300, jitter=lambda: rng.choice([0, 0, 0, 3000, 9000, 25000]), steer=False)
    pc.end()
    r = rig.result(pad)
    rig.stop()
    check_format(r)
    assert r["broken"] == 0 and r["pictures"] > 300, r
    return f"{r['pictures']} pictures, video at {rig.video}"


def test_loss(i):
    """With 1% of packets lost, every break is repaired by a full picture."""
    rig = Rig(i)
    pad = rig.pad(12, "--drop", "0.01")
    pc = rig.pc()
    assert pc.gamepad.wait(5)
    pc.begin()
    pc.stream(RECORDS, 500)
    pc.end()
    r = rig.result(pad)
    rig.stop()
    check_format(r)
    assert r["broken"] >= 5 and pc.counts["idr_requests"] >= 5, (r["broken"], pc.counts)
    assert r["pictures"] > 250, r
    return f"{r['broken']} breaks, {pc.counts['idr_requests']} requests passed to the PC, {r['pictures']} pictures shown"


def test_standby(i):
    """Without a PC the GamePad keeps getting the standby picture, at an even pace."""
    rig = Rig(i)
    r = rig.result(rig.pad(10))
    rig.stop()
    check_format(r)
    assert r["idrs"] <= 2 and r["pictures"] > 500 and r["broken"] == 0, r
    assert r["idr_requests"] <= 1, r
    return f"{r['pictures']} pictures in 10 s, {r['idrs']} full"


def test_power_cycle(i):
    """The GamePad switches off for 5 s and comes back; the bridge notices both."""
    rig = Rig(i)
    pad = rig.pad(13, "--off", "3-8")
    pc = rig.pc()
    assert pc.gamepad.wait(5)
    time.sleep(6)
    assert not pc.gamepad.is_set(), "still 'ready' although the GamePad is off"
    assert pc.gamepad.wait(5), "did not come back"
    r = rig.result(pad)
    rig.stop()
    check_format(r)
    assert r["idrs"] >= 2, r
    return "off noticed, back again"


def test_reconnect(i):
    """The PC vanishes in mid-picture; standby takes over and a new connection streams again."""
    rig = Rig(i)
    pad = rig.pad(11)
    pc = rig.pc()
    assert pc.gamepad.wait(5)
    pc.begin()
    pc.stream(RECORDS, 60)
    pc.write(fake_pc.packet(fake_pc.FRAME, 60, RECORDS[60])[:900])  # half a picture, then silence
    pc.close()
    time.sleep(1.5)
    assert "showing standby" in rig.log()
    again = rig.pc()
    assert again.gamepad.wait(3)
    again.begin()
    again.stream(RECORDS, 120)
    # A second PC connection takes over at once, even though the first is still open.
    third = rig.pc()
    assert again.closed.wait(2), "the old connection stayed open"
    assert third.gamepad.wait(3)
    third.begin()
    assert third.stream(RECORDS, 60) == 60
    third.end()
    r = rig.result(pad)
    rig.stop()
    check_format(r)
    assert not again.errors and not third.errors
    assert r["idrs"] >= 4, r
    return "survived a cut connection and a takeover"


def test_refuses(i):
    """Only the allowed address may connect; broken input never crashes the bridge."""
    rig = Rig(i)
    try:
        stranger = rig.pc(last=3)
        assert stranger.closed.wait(2), "a stranger was let in"
    except (ConnectionError, OSError):
        pass
    pc = rig.pc()
    pc.write(os.urandom(200000))
    pc.write(fake_pc.packet(fake_pc.BEGIN, 9, fake_pc.BEGIN_PAYLOAD))  # wrong profile
    pc.write(fake_pc.packet(fake_pc.FRAME, 0, RECORDS[0], crc=1))
    pc.write(fake_pc.packet(fake_pc.BEGIN, 5, fake_pc.BEGIN_PAYLOAD))
    assert pc.ready.wait(3), "no recovery after rubbish"
    pc.write(fake_pc.packet(fake_pc.FRAME, 0, b"\1" + struct.pack("<I", 5) + struct.pack("<I", 0xFFFFFF) + bytes(40)))
    time.sleep(0.5)
    assert any("checksum" in e for e in pc.errors) and any("header" in e for e in pc.errors) and any("malformed" in e for e in pc.errors), pc.errors
    rig.stop()
    return f"errors reported: {pc.errors}"


def test_controls(i):
    """Brightness reaches the GamePad, and pairing requests and codes pass through."""
    rig = Rig(i)
    pad = rig.pad(6)
    pc = rig.pc()
    assert pc.gamepad.wait(5)
    pc.write(fake_pc.packet(fake_pc.BRIGHTNESS, 0, struct.pack("<I", 4)))
    pc.write(fake_pc.packet(fake_pc.PAIR, 0, struct.pack("<I", 0x52494150) + bytes([0b00011011, 0, 0, 0])))
    time.sleep(0.5)
    assert open(rig.dir + "/pair-request").read() == "27\n"
    with open(rig.dir + "/pairing", "w") as f:
        f.write("27\n")
    time.sleep(1.3)
    assert pc.state == (1, 1, 27, 0), pc.state
    r = rig.result(pad)
    rig.stop()
    assert r["brightness"] == [4], r["brightness"]
    return "brightness and pairing pass through"


if __name__ == "__main__":
    tests = {k[5:]: f for k, f in list(globals().items()) if k.startswith("test_")}
    chosen = sys.argv[3:] or list(tests)
    # The two that measure timing run by themselves; the rest share the machine.
    alone = [n for n in chosen if n in ("stream", "clog")]
    failed = 0

    def run(pair):
        index, name = pair
        try:
            return name, True, tests[name](index)
        except Exception as error:
            return name, False, f"{type(error).__name__}: {error}"

    with ThreadPoolExecutor(8) as pool:
        for group in (alone, [n for n in chosen if n not in alone]):
            for name, ok, note in pool.map(run, [(20 + list(tests).index(n), n) for n in group]):
                print(f"{'ok  ' if ok else 'FAIL'} {name}: {note}", flush=True)
                failed += not ok
    raise SystemExit(failed)
