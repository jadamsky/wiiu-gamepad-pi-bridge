# Play PC games on a Wii U GamePad, through a Raspberry Pi 4

Turn on the GamePad and your gaming PC appears on it: picture, sound, buttons, sticks, touch and rumble. A Raspberry Pi 4 takes
the place of the Wii U. No console is needed, and the GamePad itself is not modified.

> **This project was put together by [Claude Code](https://claude.com/claude-code), Anthropic's coding agent.** A person set the
> goal, made the decisions and tested it on a real GamePad. It is built on the work of others, above all
> [Toffee](https://github.com/Gavwalsh15/toffee_wiiu), [drc](https://github.com/ben4shot/drc),
> [Vanilla](https://github.com/vanilla-wiiu/vanilla) and Mema Hacking's libdrc. See [CREDITS.md](CREDITS.md).

**Status:** works, on one setup. A real game has been played on it, but nobody else has tried it yet. Expect to use a command line.

## What it does

- Shows your PC on the GamePad at its full 854x480 and 60 pictures a second, over the Pi's **built-in Wi-Fi**
- Appears to Windows as an **Xbox 360 controller**, with rumble, so games need no setup
- **HOME opens Steam**, Big Picture, and the overlay in a game
- The **touchscreen** moves the mouse or works as Windows touch
- Connects by itself when you turn the GamePad on, and shows a standby picture when the PC is off
- Makes the PC's screen 1280x720 while you play, so text is readable, and puts it back afterwards
- Leaves the graphics card to the game: the video is encoded on one CPU thread

## How it works

```mermaid
flowchart LR
    PC["Gaming PC<br/>Toffee, with our changes"] <-->|"Ethernet, TCP"| Pi["Raspberry Pi 4<br/>padbridge"]
    Pi <-->|"5 GHz Wi-Fi, as a Wii U"| Pad["Wii U GamePad"]
```

The PC captures the screen and encodes it straight into the GamePad's own video format. The Pi never touches the picture. It adds
timestamps from its radio's clock, sends every packet at the right moment, and passes the buttons back. It also tells the PC how
early each picture arrived, so the PC can capture the next one as late as possible.

More in [docs/PROTOCOL.md](docs/PROTOCOL.md) and [docs/NOTES.md](docs/NOTES.md).

## What you need

| | |
|---|---|
| **Wii U GamePad** | With its normal firmware |
| **Raspberry Pi 4** | On Ethernet, with an SD card you can erase. Other models will not work: the Wi-Fi patches are for this chip |
| **Windows 10 or 11 gaming PC** | On the same network, best on Ethernet too. Tried on Windows 11 with an i7-12700K |
| **To build the app** | Git for Windows, Python 3.9+, CMake 3.22+, and MinGW 13.1 and Ninja from the [Qt installer](https://www.qt.io/download-qt-installer) (under Developer and Designer Tools, in `C:\Qt`) |

## Read this first

- **Pairing here unpairs the GamePad from your Wii U.** To go back, sync it with the Wii U again.
- **The Pi needs one exact system image** (2026-04-21). The Wi-Fi patches fit only its kernel and firmware. The setup freezes those
  packages; do not upgrade them.
- **Your network must not use 192.168.1.x.** The GamePad needs that range for itself. The setup stops if it finds it.
- **The Pi's Wi-Fi belongs to the GamePad** from then on.
- The connection between PC and Pi is not encrypted, and the Pi knows your PC only by its address. Use it in a network you trust.
- The Wi-Fi settings are for the **US** (channel 36). Elsewhere, set `COUNTRY` in `/etc/padbridge.conf` on the Pi.
- If you change the code: some commands can damage a GamePad for good. They are listed under
  [Never send](docs/PROTOCOL.md#never-send). This project does not send them.

## Setup

### 1. Prepare the Raspberry Pi

Write [Raspberry Pi OS Lite 64-bit, 2026-04-21](https://downloads.raspberrypi.com/raspios_lite_arm64/images/raspios_lite_arm64-2026-04-21/)
to the SD card with [Raspberry Pi Imager](https://www.raspberrypi.com/software/) (choose "Use custom"). Do not set up Wi-Fi.

You need to reach the Pi with ssh, as a user who can use `sudo` without a password. One way is to replace the file `user-data`
on the card's small boot partition before the first start:

```yaml
#cloud-config
hostname: padbridge
users:
- name: pi
  groups: users,adm,sudo
  shell: /bin/bash
  lock_passwd: true
  sudo: ALL=(ALL) NOPASSWD:ALL
  ssh_authorized_keys:
  - ssh-ed25519 AAAA... put your own public key here
ssh_pwauth: false
package_update: false
package_upgrade: false
runcmd:
- systemctl enable --now ssh
```

Plug the Pi into your network and start it. Give it a fixed address in your router.

### 2. Get the code

In Git Bash:

```bash
git clone https://github.com/jadamsky/wiiu-gamepad-pi-bridge
cd wiiu-gamepad-pi-bridge
./get-upstream.sh            # the projects this is built on, at the right versions
cp local.env.example local.env
```

Put your PC's and your Pi's addresses into `local.env`.

### 3. Set up the bridge

```bash
pi/setup/deploy.sh
```

This copies everything to the Pi and builds it there: the Wi-Fi driver, the firmware patch, the access point and padbridge. Each
step can be repeated, for example `pi/setup/deploy.sh status`.

### 4. Pair the GamePad

```bash
ssh pi@YOUR-PI padbridge-pair
```

It shows four symbols. Press the red SYNC button on the back of the GamePad and enter them. A standby picture means it worked.

### 5. Build and install the PC app

In PowerShell, in the project folder:

```powershell
cd pc\toffee
powershell -ExecutionPolicy Bypass -File .\build.ps1 -NoFirmware
```

Then in a PowerShell window **opened as administrator**, again in the project folder:

```powershell
powershell -ExecutionPolicy Bypass -File pc\install.ps1 -Bridge ADDRESS-OF-YOUR-PI
```

It installs the app and the ViGEmBus controller driver, starts the app together with Windows, and gives the Xbox button to Steam
instead of the Game Bar. If you do not want all of that, run single steps: `app`, `driver`, `settings`, `autostart`, `home`. If you
build on another computer, `pc/deploy.sh` does the same over ssh.

### 6. Play

Open "Toffee (GamePad)" from the Start menu and turn on the GamePad.

## Using it

| To | Do this |
|---|---|
| Open Steam, Big Picture or the overlay | HOME |
| Change the brightness | HOME with + or −, or Settings > GamePad output |
| Change the PC's screen size while playing | Settings > GamePad output > PC screen size while streaming |
| Make the buttons match an Xbox pad's positions | Inputs > Game controller > Xbox button positions |
| Use touch as a finger instead of a mouse | Inputs > Touchscreen |
| Pair another GamePad | `padbridge-pair` on the Pi |
| Use it with the Wii U again | Sync it with the Wii U as usual |

## What we measured

| | |
|---|---|
| Encoding one picture (i7-12700K, 99% of busy pictures) | 2.7 ms |
| From capture to the radio, test without a real GamePad (median) | 5.6 ms |
| Waiting on the Pi with a real GamePad (average) | 5.5 ms |
| Best stretch of a real game | 2 repair pictures in 8 minutes |
| **Total lag from button to picture** | **not measured yet** |

## Limits

- **Range.** The Pi's antenna is small. It works best in the same room; farther away the picture stutters in bursts.
- 854x480 at 59.94 Hz is all the GamePad's screen can do. A higher frame rate in the game still helps a little, because each
  picture is newer.
- Not supported: the GamePad's headphone jack, camera, microphone and NFC reader.
- Motion controls work in programs that support DSU, such as Cemu (see
  [Toffee's guide](https://github.com/Gavwalsh15/toffee_wiiu/blob/master/docs/framework.md)). We have not tried them with this bridge.
- ViGEmBus is no longer developed. It still works on Windows 11.

## When something is wrong

| Problem | Try |
|---|---|
| Only the standby picture | Is Toffee open, with the Pi's address under Settings > Raspberry Pi bridge, and "Stream by itself" on? Is `PC` in `/etc/padbridge.conf` on the Pi your PC's address? |
| The GamePad does not connect | `pi/setup/deploy.sh status`. The clock must be "readable" |
| Stutters | Move closer to the Pi, and move the Pi away from metal and other electronics |
| HOME does nothing in Steam | Windows Settings > Gaming > Game Bar must be off for the controller button |
| A game does not see the controller | Inputs > Game controller shows its state. Many games use only player 1, so unplug other controllers |

[docs/NOTES.md](docs/NOTES.md) explains the logs.

## Removing it

```bash
pi/setup/deploy.sh undo
```

```powershell
powershell -ExecutionPolicy Bypass -File pc\install.ps1 undo
```

The Pi gets its original driver and firmware back; no packaged file was ever changed. On the PC this removes the app, its settings
and ViGEmBus. Other controller programs may also use ViGEmBus, so install it again if you need it.

## What is where

| Folder | Contents |
|---|---|
| `pi/padbridge/` | The bridge, in C++20 |
| `pi/ap/` | Access point and pairing |
| `pi/setup/`, `pi/systemd/` | Setup and services |
| `pc/` | Our changes to Toffee as a patch, and the installer |
| `tests/` | A pretend GamePad and a pretend PC, end-to-end tests, encoder timing |
| `docs/` | [Protocol](docs/PROTOCOL.md), [measurements and lessons](docs/NOTES.md), [upstream versions](docs/VENDOR.md) |

The bridge's tests need no Pi and no GamePad, only Linux or WSL with g++, make, rsync and ffmpeg. They use a short test stream
from the app's own encoder, so build the app first:

```bash
python tests/make_stream.py pc/toffee/build/pc/encoder.exe test.drh
wsl bash tests/test.sh test.drh
```

## License

[GPL-3.0](LICENSE), except for the pairing code (AGPL-3.0) and part of the tests (GPL-2.0), which follow the projects they are
based on. [CREDITS.md](CREDITS.md) says who made what and which license covers which file.

This project is not connected with Nintendo, and contains no Nintendo software, keys or firmware.
