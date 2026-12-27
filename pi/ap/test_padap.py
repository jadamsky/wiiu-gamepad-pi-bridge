# SPDX-License-Identifier: AGPL-3.0-only
"""Checks padap's names, credential and address server. python3 -m unittest test_padap"""
import json, os, signal, stat, struct, sys, tempfile, threading, time, unittest
import padap

# Stands in for hostapd: same control socket, same answers. argv: directory, outcome, configuration.
FAKE_HOSTAPD = r"""
import os, signal, socket, sys, time
folder, outcome = sys.argv[1:3]
signal.signal(signal.SIGTERM, lambda *_: sys.exit(0))
if outcome == "crash":
    print("nl80211: could not configure driver mode"); sys.exit(1)
time.sleep(0.4)
s = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
s.bind(folder + "/wlan0")
started, pins = time.time(), 0
while True:
    data, who = s.recvfrom(4096)
    with open(folder + "/orders", "ab") as f: f.write(data + b"\n")
    if data == b"STATUS":
        s.sendto(b"state=ENABLED\n" if time.time() - started > 0.5 else b"state=COUNTRY_UPDATE\n", who)
    elif data.startswith(b"WPS_PIN any "):
        pins += 1
        s.sendto(data.split()[2], who)
        if outcome == "retry" and pins == 2: s.sendto(b"<3>WPS-REG-SUCCESS 00:22:AA:BB:CC:DD uuid", listener)
    elif data == b"ATTACH":
        listener = who
        s.sendto(b"OK\n", who)
        s.sendto(b"<3>AP-STA-CONNECTED 00:22:aa:bb:cc:dd", who)
        if outcome == "retry": s.sendto(b"<3>WPS-FAIL msg=8 config_error=18", who)
        if outcome == "good": s.sendto(b"<3>WPS-REG-SUCCESS 00:22:AA:BB:CC:DD uuid", who)
"""


class PadapTest(unittest.TestCase):
    def test_codes(self):
        for text in ("0123", "0,1,2,3", "♠♥♦♣", "♠ ♥ ♦ ♣", "♠\ufe0f♥\ufe0f♦\ufe0f♣\ufe0f"):
            self.assertEqual(padap.parse_code(text), [0, 1, 2, 3])
        for text in ("", "012", "01234", "0124", "abcd"):
            self.assertRaises(ValueError, padap.parse_code, text)
        for byte in range(256):
            self.assertEqual(padap.byte_of(padap.digits_of(byte)), byte)

    def test_names_match_drc(self):  # values from drc's own test, confirmed on a GamePad
        net = padap.network("F8:54:F6:7A:5C:00", [2, 2, 3, 2])
        self.assertEqual(net, dict(mac="f8:54:f6:7a:5c:ae", ssid="WiiUf854f67a5cae", pin="22325678",
                                   pairing_ssid="WiiUf854f67a5caf854f67a5cae_STA1"))
        self.assertLessEqual(len(net["pairing_ssid"]), 32)
        self.assertRaises(ValueError, padap.network, "f8:54", [0] * 4)

    def test_credential(self):
        net = padap.network("dc:a6:32:01:23:45", [0] * 4)
        c = padap.credential(net, "a" * 64)
        self.assertEqual(struct.unpack(">HH", c[:4]), (0x100E, len(c) - 4))
        self.assertIn(b"\x10\x03\0\2\0\x20", c)
        self.assertIn(b"\x10\x27\0\x40" + b"a" * 64, c)
        self.assertTrue(c.endswith(b"\x10\x20\0\6\xdc\xa6\x32\1\x23\0"))

    def test_settings_have_no_duplicates(self):
        net = padap.network("dc:a6:32:01:23:45", [0] * 4)
        for text in (padap.pairing_conf(net, "wlan0", 36, "/x"), padap.normal_conf(net["ssid"], "a" * 64, "wlan0", 36)):
            keys = [line.split("=")[0] for line in text.splitlines()]
            self.assertEqual(len(keys), len(set(keys)))
            self.assertTrue(all("=" in line for line in text.splitlines()))

    def request(self, kind):
        mac = bytes.fromhex("0022aabbccdd")
        return (b"\1\1\6\0" + b"XIDX" + bytes(2) + b"\x80\0" + bytes(16) + mac.ljust(16, b"\0") + bytes(192) +
                b"\x63\x82\x53\x63" + bytes([0, 12, 2, 65, 66, 53, 1, kind, 255]))

    def test_dhcp(self):
        for kind, answer in ((1, 2), (3, 5)):
            reply = padap.dhcp_reply(self.request(kind))
            self.assertEqual(len(reply), 300)
            self.assertEqual((reply[0], reply[4:8], reply[10:12]), (2, b"XIDX", b"\x80\0"))
            self.assertEqual(reply[16:20], bytes([192, 168, 1, 11]))
            self.assertEqual(reply[28:34].hex(), "0022aabbccdd")
            self.assertEqual(reply[236:243], b"\x63\x82\x53\x63\x35\1" + bytes([answer]))
        for bad in (b"", bytes(240), self.request(7), self.request(1)[:241]):
            self.assertIsNone(padap.dhcp_reply(bad))


class FlowTest(unittest.TestCase):
    """pair and run, with everything that would touch the radio replaced."""

    def setUp(self):
        self.folder = tempfile.TemporaryDirectory()
        d = self.folder.name
        self.saved = {name: getattr(padap, name) for name in
                      ("STATE", "WORK", "RUN", "CONTROL", "quiet", "prepare_radio", "factory_mac", "log", "PAIR_SECONDS",
                       "serve_dhcp", "radio_is_on", "RADIO_CHECK_SECONDS")}
        for name, path in dict(STATE="state/pairing.json", WORK="work", RUN="run", CONTROL="control").items():
            setattr(padap, name, f"{d}/{path}")
        os.mkdir(padap.RUN), os.mkdir(padap.CONTROL)
        self.commands, self.lines = [], []
        padap.quiet = lambda *command: self.commands.append(command) or True
        padap.prepare_radio = lambda conf, mac: self.commands.append(("radio", mac))
        padap.factory_mac = lambda iface: "dc:a6:32:01:23:45"
        padap.serve_dhcp = lambda iface: None
        padap.log = self.lines.append
        padap.radio_is_on = lambda iface: True
        padap.PAIR_SECONDS = 2

    def tearDown(self):
        for name, value in self.saved.items():
            setattr(padap, name, value)
        self.folder.cleanup()

    def conf(self, outcome):
        script = f"{self.folder.name}/hostapd"
        with open(script, "w") as f:
            f.write(f'#!/bin/sh\nexec {sys.executable} "{script}.py" "{padap.CONTROL}" {outcome} "$@"\n')
        with open(script + ".py", "w") as f:
            f.write(FAKE_HOSTAPD)
        os.chmod(script, 0o755)
        return dict(IFACE="wlan0", COUNTRY="US", CHANNEL="36", HOSTAPD=script)

    def orders(self):
        return open(f"{padap.CONTROL}/orders").read().splitlines()

    def check_cleaned_up(self):
        self.assertEqual(os.listdir(padap.RUN), [])
        self.assertFalse(os.path.exists(f"{padap.WORK}/credential"))
        self.assertFalse([name for name in os.listdir(padap.WORK) if name.startswith("control-")])

    def test_pair(self):
        padap.pair_command(self.conf("good"), "0123")
        paired = json.load(open(padap.STATE))
        self.assertEqual((paired["pad"], paired["mac"], paired["ssid"], paired["channel"]),
                         ("00:22:aa:bb:cc:dd", "dc:a6:32:01:23:1b", "WiiUdca63201231b", 36))
        self.assertRegex(paired["psk"], "^[0-9a-f]{64}$")
        self.assertEqual(stat.S_IMODE(os.stat(padap.STATE).st_mode), 0o600)
        self.assertIn("WPS_PIN any 01235678 600", self.orders())
        self.assertEqual(self.commands, [("systemctl", "stop", "padbridge-ap.service"), ("radio", "dc:a6:32:01:23:1b"),
                                         ("systemctl", "start", "--no-block", "padbridge-ap.service")])
        self.assertIn("♠  ♥  ♦  ♣", "".join(self.lines))
        self.check_cleaned_up()

    def test_wrong_symbols_then_right(self):
        padap.pair_command(self.conf("retry"), "3210")
        self.assertEqual(self.orders().count("WPS_PIN any 32105678 600"), 2)
        self.assertTrue(os.path.exists(padap.STATE))
        self.check_cleaned_up()

    def test_nobody_answers_keeps_the_old_pairing(self):
        padap.write_private(padap.STATE, "old")
        shown = []
        watch = threading.Thread(target=lambda: [shown.append(open(f"{padap.RUN}/pairing").read()) if
                                                 os.path.exists(f"{padap.RUN}/pairing") else time.sleep(0.1)
                                                 for _ in range(15)])
        watch.start()
        with self.assertRaisesRegex(SystemExit, "no GamePad paired"):
            padap.pair_command(self.conf("silent"), "3333")
        watch.join()
        self.assertEqual(open(padap.STATE).read(), "old")
        self.assertEqual(self.commands[-1][:2], ("systemctl", "start"))
        self.assertIn("255\n", shown)
        self.check_cleaned_up()

    def test_hostapd_fails(self):
        with self.assertRaisesRegex(SystemExit, "could not configure driver mode"):
            padap.pair_command(self.conf("crash"), "0000")
        self.assertNotIn(("systemctl", "start", "--no-block", "padbridge-ap.service"), self.commands)  # nothing paired
        self.check_cleaned_up()

    def test_request_from_the_pc(self):
        request = f"{padap.RUN}/pair-request"
        open(request, "w").write("27\n")
        padap.pair_command(self.conf("good"), "requested")
        self.assertIn("WPS_PIN any 01235678 600", self.orders())
        open(request, "w").write("nonsense")
        self.assertRaises(ValueError, padap.pair_command, self.conf("good"), "requested")
        self.assertFalse(os.path.exists(request))

    def test_never_writes_through_a_link(self):
        victim = f"{self.folder.name}/victim"
        open(victim, "w").write("precious")
        os.symlink(victim, f"{padap.RUN}/pairing")
        padap.show_code(27)
        self.assertEqual(open(victim).read(), "precious")
        self.assertEqual(open(f"{padap.RUN}/pairing").read(), "27\n")

    def test_run_stops_quickly_when_asked(self):
        padap.write_private(padap.STATE, json.dumps(dict(mac="dc:a6:32:01:23:1b", ssid="WiiUdca63201231b", psk="ab" * 32,
                                                         channel=36, pad="00:22:aa:bb:cc:dd")))
        old = signal.getsignal(signal.SIGTERM)
        threading.Timer(2.5, os.kill, (os.getpid(), signal.SIGTERM)).start()
        started = time.monotonic()
        with self.assertRaises(SystemExit) as stopped:
            padap.run(self.conf("good"))
        signal.signal(signal.SIGTERM, old)
        self.assertIn("is up on channel 36", "".join(self.lines))
        self.assertEqual(stopped.exception.code, 0)
        self.assertLess(time.monotonic() - started, 3.5)
        self.assertIn(("ip", "neighbour", "replace", "192.168.1.11", "lladdr", "00:22:aa:bb:cc:dd", "dev", "wlan0",
                       "nud", "permanent"), self.commands)
        self.assertIn("ssid=WiiUdca63201231b\n", open(f"{padap.WORK}/ap.conf").read())

    def test_run_gives_up_when_the_radio_goes_off(self):  # NetworkManager did this 10 s after every start
        padap.write_private(padap.STATE, json.dumps(dict(mac="dc:a6:32:01:23:1b", ssid="WiiUdca63201231b", psk="ab" * 32,
                                                         channel=36, pad="00:22:aa:bb:cc:dd")))
        padap.RADIO_CHECK_SECONDS = 0.2
        off_at = time.monotonic() + 1.5
        padap.radio_is_on = lambda iface: time.monotonic() < off_at
        old = signal.getsignal(signal.SIGTERM)
        with self.assertRaises(SystemExit) as stopped:
            padap.run(self.conf("good"))
        signal.signal(signal.SIGTERM, old)
        self.assertIn("switched the radio off", str(stopped.exception.code))
        self.assertLess(time.monotonic(), off_at + 2)


if __name__ == "__main__":
    unittest.main()
