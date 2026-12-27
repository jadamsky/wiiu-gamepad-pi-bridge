#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
# Pairing follows drc (https://github.com/ben4shot/drc), AGPL-3.0, by ben4shot.
"""The Wi-Fi side of padbridge: makes the Pi look like a Wii U's access point.

    padap.py pair [CODE]   pair a GamePad; CODE is four digits 0-3 (0=spade 1=heart 2=diamond 3=club)
    padap.py run           run the access point for the paired GamePad (padbridge-ap.service)
    padap.py status        show what is paired

Pairing follows drc's rust/drcd/src/vincular.rs, which was worked out on real GamePads. Runs as root.
"""
import argparse, json, os, secrets, signal, socket, struct, subprocess, sys, threading, time

CONFIG = "/etc/padbridge.conf"
STATE = "/var/lib/padbridge/pairing.json"   # holds the Wi-Fi key: root only
WORK = "/run/padbridge-ap"                  # root only
RUN = "/run/padbridge"                      # shared with the padbridge service
CONTROL = "/var/run/hostapd"
CONSOLE_IP, PAD_IP = "192.168.1.10", "192.168.1.11"
SYMBOLS, NAMES = "♠♥♦♣", ("spade", "heart", "diamond", "club")
PAIR_SECONDS = 180
RADIO_CHECK_SECONDS = 2


def log(text):
    print(text, flush=True)


def settings(path=CONFIG):
    values = dict(IFACE="wlan0", COUNTRY="US", CHANNEL="36", HOSTAPD="/usr/local/lib/padbridge/hostapd")
    if os.path.exists(path):
        for line in open(path):
            line = line.split("#")[0].strip()
            if "=" in line:
                key, value = line.split("=", 1)
                values[key.strip()] = value.strip().strip('"')
    return values


def write_private(path, data):
    os.makedirs(os.path.dirname(path), mode=0o700, exist_ok=True)
    fd = os.open(path + ".new", os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
    with os.fdopen(fd, "wb") as f:
        f.write(data if isinstance(data, bytes) else data.encode())
    os.replace(path + ".new", path)


def show_code(code):
    """Tell the padbridge service, and through it the PC app, which symbols to show; None = not pairing."""
    path = f"{RUN}/pairing"
    if os.path.lexists(path):
        os.remove(path)
    if code is not None and os.path.isdir(RUN):
        # That folder belongs to a less trusted user: O_EXCL never follows a link it may have left there.
        with os.fdopen(os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o644), "w") as f:
            f.write(f"{code}\n")


# --- What the GamePad expects ------------------------------------------------------------------

def parse_code(text):
    """'0123', '0,1,2,3' or the symbols themselves -> [0, 1, 2, 3]"""
    digits = [("0123".find(c) if c in "0123" else SYMBOLS.find(c)) for c in text if c not in ", \ufe0e\ufe0f"]
    if len(digits) != 4 or any(d not in range(4) for d in digits):
        raise ValueError("a pairing code is four symbols, for example 0123")
    return digits


def byte_of(digits):
    return digits[0] << 6 | digits[1] << 4 | digits[2] << 2 | digits[3]


def digits_of(byte):
    return [byte >> shift & 3 for shift in (6, 4, 2, 0)]


def network(base_mac, digits):
    """The names and PIN that follow from our MAC and the four symbols."""
    text = base_mac.lower().replace(":", "")
    if len(text) != 12 or any(c not in "0123456789abcdef" for c in text):
        raise ValueError(f"bad MAC address: {base_mac}")
    text = f"{text[:10]}{byte_of(digits):02x}"
    return dict(mac=":".join(text[i:i + 2] for i in range(0, 12, 2)), ssid="WiiU" + text,
                pairing_ssid=f"WiiU{text[:11]}{text}_STA1", pin="".join(map(str, digits)) + "5678")


def credential(net, psk):
    """The WPS attribute holding the normal network: this is what the GamePad remembers."""
    def field(kind, value):
        return struct.pack(">HH", kind, len(value)) + value
    inside = (field(0x1026, b"\1") + field(0x1045, net["ssid"].encode()) + field(0x1003, b"\0\x20") +
              field(0x100F, b"\0\x08") + field(0x1027, psk.encode()) + field(0x1020, bytes.fromhex(net["mac"].replace(":", ""))))
    return field(0x100E, inside)


def radio_settings(channel):
    """Measured on a real Wii U."""
    return f"""hw_mode=a
channel={channel}
beacon_int=100
dtim_period=3
macaddr_acl=0
auth_algs=3
wmm_enabled=1
uapsd_advertisement_enabled=1
wmm_ac_be_acm=0
wmm_ac_be_aifs=2
wmm_ac_be_cwmin=4
wmm_ac_be_cwmax=5
wmm_ac_be_txop_limit=47
wmm_ac_bk_acm=0
wmm_ac_bk_aifs=7
wmm_ac_bk_cwmin=4
wmm_ac_bk_cwmax=10
wmm_ac_bk_txop_limit=0
wmm_ac_vi_acm=0
wmm_ac_vi_aifs=3
wmm_ac_vi_cwmin=4
wmm_ac_vi_cwmax=5
wmm_ac_vi_txop_limit=94
wmm_ac_vo_acm=0
wmm_ac_vo_aifs=3
wmm_ac_vo_cwmin=4
wmm_ac_vo_cwmax=5
wmm_ac_vo_txop_limit=47
ieee80211n=1
"""


def common_settings(iface, channel, level):
    return f"""interface={iface}
driver=nl80211
logger_stdout=-1
logger_stdout_level={level}
ctrl_interface={CONTROL}
{radio_settings(channel)}"""


def pairing_conf(net, iface, channel, credential_path):
    return common_settings(iface, channel, 0) + f"""ssid={net['pairing_ssid']}
ieee8021x=1
eapol_version=1
eap_server=1
wps_state=2
skip_cred_build=1
extra_cred={credential_path}
wps_cred_processing=1
uuid=22210203-0405-0607-0809-0a0b0c0d0e0f
manufacturer=Broadcom
model_name=SoftAP
model_number=0
serial_number=0
device_type=6-a4c0e1f4-1
device_name={net['ssid']}
os_version=80000000
config_methods=label push_button
vendor_elements=dd0800904c0700513206dd09001018020100040000
"""


def normal_conf(ssid, psk, iface, channel):
    return common_settings(iface, channel, 2) + f"""ssid={ssid}
wpa_psk={psk}
ignore_broadcast_ssid=2
wpa=2
wpa_key_mgmt=WPA-PSK
wpa_pairwise=CCMP
"""


# --- The GamePad's address ---------------------------------------------------------------------

def dhcp_reply(request, server=CONSOLE_IP, client=PAD_IP):
    """An OFFER or ACK for the one address the GamePad may have, or None."""
    if len(request) < 240 or request[0] != 1 or request[236:240] != b"\x63\x82\x53\x63":
        return None
    kind, at = None, 240
    while at + 1 < len(request) and request[at] != 255:
        if request[at] == 0:
            at += 1
            continue
        size = request[at + 1]
        if request[at] == 53 and size >= 1 and at + 2 < len(request):
            kind = request[at + 2]
        at += 2 + size
    answer = {1: 2, 3: 5}.get(kind)
    if not answer:
        return None
    me, you = socket.inet_aton(server), socket.inet_aton(client)
    head = (b"\2" + request[1:3] + b"\0" + request[4:8] + b"\0\0" + request[10:12] + bytes(4) + you + me + bytes(4) +
            request[28:44] + bytes(192) + b"\x63\x82\x53\x63")
    options = (bytes([53, 1, answer, 54, 4]) + me + b"\x33\4" + struct.pack(">I", 86400) + b"\1\4\xff\xff\xff\0" +
               b"\3\4" + me + b"\xff")
    return (head + options).ljust(300, b"\0")


def serve_dhcp(iface):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
    s.setsockopt(socket.SOL_SOCKET, socket.SO_BINDTODEVICE, iface.encode() + b"\0")
    s.bind(("", 67))
    while True:
        request, _ = s.recvfrom(2048)
        reply = dhcp_reply(request)
        if reply:
            try:
                s.sendto(reply, ("255.255.255.255", 68))
            except OSError as error:  # the interface is restarting; the GamePad will ask again
                log(f"cannot answer the GamePad yet: {error}")
                continue
            if reply[242] == 5:
                log(f"GamePad {request[28:34].hex(':')} has its address")


# --- hostapd -----------------------------------------------------------------------------------

def quiet(*command):
    return subprocess.run(command, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode == 0


def prepare_radio(conf, mac):
    iface = conf["IFACE"]
    if not os.path.exists(f"/sys/class/net/{iface}"):
        raise SystemExit(f"{iface} does not exist: is the Wi-Fi driver loaded?")
    quiet("rfkill", "unblock", "wifi")
    quiet("iw", "reg", "set", conf["COUNTRY"])
    quiet("ip", "link", "set", iface, "down")
    if not quiet("ip", "link", "set", iface, "address", mac):
        raise SystemExit(f"cannot give {iface} the address {mac}")
    quiet("sysctl", "-qw", f"net.ipv6.conf.{iface}.disable_ipv6=1")  # the GamePad only knows IPv4
    quiet("ip", "link", "set", iface, "up")
    quiet("iw", "dev", iface, "set", "power_save", "off")


def radio_is_on(iface):
    """False once anything switched the radio off; hostapd itself does not notice."""
    try:
        return bool(int(open(f"/sys/class/net/{iface}/flags").read(), 16) & 1)
    except OSError:
        return False


def factory_mac(iface):
    # The first line stays the factory address, whatever address the interface has now.
    return open(f"/sys/class/net/{iface}/phy80211/addresses").readline().strip()


class Control:
    """hostapd's control socket."""

    def __init__(self, iface, name):
        self.path = f"{WORK}/control-{name}-{os.getpid()}"
        if os.path.exists(self.path):
            os.remove(self.path)
        self.s = socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM)
        self.s.bind(self.path)
        try:
            self.s.connect(f"{CONTROL}/{iface}")
        except OSError:
            self.close()
            raise

    def receive(self, seconds):
        self.s.settimeout(seconds)
        try:
            return self.s.recv(4096).decode(errors="replace")
        except (socket.timeout, OSError):
            return ""

    def ask(self, text):
        self.s.send(text.encode())
        return self.receive(1)

    def close(self):
        self.s.close()
        os.remove(self.path)


def is_up(iface):
    try:
        control = Control(iface, "status")
    except OSError:
        return False
    try:
        return "state=ENABLED" in control.ask("STATUS")
    except OSError:
        return False
    finally:
        control.close()


def stop(process):
    if process.poll() is None:
        process.terminate()  # hostapd says goodbye to the GamePad and puts the interface back
        try:
            process.wait(5)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()


def pair(conf, digits):
    iface, channel = conf["IFACE"], 36  # GamePads were only ever seen pairing on 36
    net = network(factory_mac(iface), digits)
    psk = secrets.token_hex(32)
    os.makedirs(WORK, mode=0o700, exist_ok=True)
    credential_path, conf_path, log_path = (f"{WORK}/{n}" for n in ("credential", "pairing.conf", "pairing.log"))
    write_private(credential_path, credential(net, psk))
    write_private(conf_path, pairing_conf(net, iface, channel, credential_path))
    write_private(log_path, "")
    prepare_radio(conf, net["mac"])
    if os.path.exists(f"{CONTROL}/{iface}"):
        os.remove(f"{CONTROL}/{iface}")

    with open(log_path, "wb") as output:
        hostapd = subprocess.Popen([conf["HOSTAPD"], "-dd", conf_path], stdout=output, stderr=output)
    controls = []
    try:
        deadline = time.monotonic() + 20
        while not is_up(iface):
            if hostapd.poll() is not None:
                tail = open(log_path, errors="replace").read().splitlines()[-15:]
                raise SystemExit("hostapd stopped:\n" + "\n".join(tail))
            if time.monotonic() > deadline:
                raise SystemExit(f"the pairing access point did not start; see {log_path}")
            time.sleep(0.2)
        orders = Control(iface, "orders")
        controls.append(orders)
        pin = f"WPS_PIN any {net['pin']} 600"
        answer = orders.ask(pin).strip()
        if answer != "OK" and net["pin"] not in answer:
            raise SystemExit(f"hostapd refused the symbols ({answer or 'no answer'}); see {log_path}")
        events = Control(iface, "events")
        controls.append(events)
        events.ask("ATTACH")

        show_code(byte_of(digits))
        log(f"\nPress the red SYNC button on the back of the GamePad and enter:\n\n    "
            f"{'  '.join(SYMBOLS[d] for d in digits)}    ({', '.join(NAMES[d] for d in digits)})\n")
        deadline = time.monotonic() + PAIR_SECONDS
        while time.monotonic() < deadline:
            event = events.receive(0.5)
            if "WPS-REG-SUCCESS " in event:
                pad = event.split("WPS-REG-SUCCESS ")[1].split()[0].lower()
                break
            if "WPS-FAIL" in event or "WPS-TIMEOUT" in event:
                log("That did not work. Check the symbols and try again.")
                orders.ask(pin)  # a failed attempt may use up the PIN
            if hostapd.poll() is not None:
                raise SystemExit(f"hostapd stopped; see {log_path}")
        else:
            raise SystemExit(f"no GamePad paired within {PAIR_SECONDS} seconds; see {log_path}")
        if os.path.exists(STATE):
            write_private(STATE + ".previous", open(STATE, "rb").read())
        write_private(STATE, json.dumps(dict(mac=net["mac"], ssid=net["ssid"], psk=psk, channel=channel, pad=pad), indent=1))
        log(f"Paired with GamePad {pad}.")
        time.sleep(0.5)  # let the last handshake packet out
    finally:
        for control in controls:
            control.close()
        stop(hostapd)
        os.remove(credential_path)
        show_code(None)


def pair_command(conf, text):
    request = f"{RUN}/pair-request"
    if text == "requested":  # from the PC app, through padbridge-pair.path
        try:
            with open(request) as f:
                text = f.read(16)
        finally:
            os.remove(request)  # whatever it says, or systemd would start us again and again
        digits = digits_of(int(text) & 255)
    else:
        digits = parse_code(text) if text else [secrets.randbelow(4) for _ in range(4)]
    quiet("systemctl", "stop", "padbridge-ap.service")
    try:
        pair(conf, digits)
    finally:
        if os.path.exists(STATE):  # also after a failure: back to the GamePad we had
            quiet("systemctl", "start", "--no-block", "padbridge-ap.service")


def run(conf):
    if not os.path.exists(STATE):
        raise SystemExit("no GamePad is paired yet: run padbridge-pair")
    paired, iface = json.load(open(STATE)), conf["IFACE"]
    channel = int(conf["CHANNEL"] or paired["channel"])
    write_private(f"{WORK}/ap.conf", normal_conf(paired["ssid"], paired["psk"], iface, channel))
    prepare_radio(conf, paired["mac"])
    quiet("ip", "address", "replace", f"{CONSOLE_IP}/24", "dev", iface)
    threading.Thread(target=serve_dhcp, args=(iface,), daemon=True).start()
    hostapd = subprocess.Popen([conf["HOSTAPD"], f"{WORK}/ap.conf"])
    signal.signal(signal.SIGTERM, lambda *_: hostapd.terminate())  # it says goodbye to the GamePad, then exits
    deadline = time.monotonic() + 20
    while hostapd.poll() is None and not is_up(iface):
        if time.monotonic() > deadline:
            stop(hostapd)
            raise SystemExit("the access point did not start")
        time.sleep(0.2)
    # hostapd restarts the interface, which drops the address: put it back.
    quiet("ip", "address", "replace", f"{CONSOLE_IP}/24", "dev", iface)
    quiet("ip", "neighbour", "replace", PAD_IP, "lladdr", paired["pad"], "dev", iface, "nud", "permanent")
    log(f"access point {paired['ssid']} is up on channel {channel}")
    while True:
        try:
            raise SystemExit(hostapd.wait(RADIO_CHECK_SECONDS))
        except subprocess.TimeoutExpired:
            if not radio_is_on(iface):
                stop(hostapd)
                raise SystemExit("something switched the radio off; starting again")  # systemd restarts us


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("command", choices=("pair", "run", "status"))
    ap.add_argument("code", nargs="?", help="four digits 0-3 for pairing (default: random)")
    a = ap.parse_args()
    if os.geteuid():
        raise SystemExit("run this with sudo")
    if a.command == "pair":
        pair_command(settings(), a.code)
    elif a.command == "run":
        run(settings())
    elif os.path.exists(STATE):
        paired = json.load(open(STATE))
        print(f"paired with GamePad {paired['pad']}, network {paired['ssid']}, channel {paired['channel']}")
    else:
        print("no GamePad is paired")


if __name__ == "__main__":
    main()
