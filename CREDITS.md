# Credits and licenses

This project combines and extends other people's work. The hard discoveries are theirs: how the GamePad talks, how it pairs,
and how to make ordinary Wi-Fi hardware pass for a Wii U.

## Whose work this is built on

| Who | What | How it is used here | License |
|---|---|---|---|
| **Gavin Walsh** ([Gavwalsh15](https://github.com/Gavwalsh15)) and contributors | [Toffee](https://github.com/Gavwalsh15/toffee_wiiu): streams a Windows PC to a GamePad through an ESP32-C5 | The PC app is Toffee with our patch. `pi/padbridge` is a port of its ESP32 firmware to Linux, and includes some of its files and its standby picture | GPL-3.0 |
| **[ben4shot](https://github.com/ben4shot)** | [drc](https://github.com/ben4shot/drc): the GamePad as screen and controller for Linux PCs and the Raspberry Pi | Its patched hostapd is our access point. `pi/ap/padap.py` follows its pairing | AGPL-3.0 |
| **[ben4shot](https://github.com/ben4shot)** | [drc-wifi-drivers](https://github.com/ben4shot/drc-wifi-drivers) | The patches that make the Pi 4's built-in Wi-Fi work with the GamePad. Without them this project would need other hardware | GPL-2.0 for the drivers, as its README says |
| **[MattKC](https://github.com/itsmattkc)** and the [Vanilla contributors](https://github.com/vanilla-wiiu/vanilla/graphs/contributors) | [Vanilla](https://github.com/vanilla-wiiu/vanilla): turns a computer into a GamePad for a real Wii U | Reference for every packet the GamePad sends and expects. Our pretend GamePad for testing is based on it | GPL-2.0 |
| **Mema Hacking** | libdrc ([copy of the original](https://github.com/GaryOderNichts/libdrc), [documentation](https://garyodernichts.github.io/libdrc/docs/re/index.html)), and the first changes to hostapd and x264 for the GamePad | The original reverse engineering, shown by delroth and shuffle2 in [their 2013 talk at 30C3](https://media.ccc.de/v/30C3_-_5322_-_en_-_saal_g_-_201312292030_-_reverse_engineering_the_wii_u_gamepad_-_delroth). All of the projects above rest on it | BSD-2-Clause (libdrc) |

These reach us through the projects above:

| Who | What | License |
|---|---|---|
| Jouni Malinen and contributors | [hostapd](https://w1.fi/hostapd/), the access point | BSD-3-Clause |
| [rolandoislas](https://github.com/rolandoislas), kordariffic, [ywh233](https://github.com/ywh233), [thefloppydriver](https://github.com/thefloppydriver) | Kept libdrc, its hostapd and its x264 alive and improved them; drc names them as its sources | see drc |
| [OpenCMA](https://github.com/opencma) | [drc-x264](https://github.com/opencma/drc-x264), the encoder Toffee uses | GPL-2.0 or later |
| VideoLAN and the x264 developers | [x264](https://www.videolan.org/developers/x264.html) | GPL-2.0 or later |
| The Linux kernel developers and Broadcom | brcmfmac, the Wi-Fi driver of the Pi 4 | ISC and GPL-2.0 |
| [Nefarius](https://github.com/nefarius) | [ViGEmBus](https://github.com/nefarius/ViGEmBus) and [ViGEmClient](https://github.com/nefarius/ViGEmClient), the virtual Xbox controller | BSD-3-Clause, MIT |
| The Qt Company and contributors | [Qt 6](https://www.qt.io/), the PC app's interface | LGPL-3.0 |
| [VirtualDrivers](https://github.com/VirtualDrivers) | [Virtual Display Driver](https://github.com/VirtualDrivers/Virtual-Display-Driver), Toffee's optional extra monitor | MIT |

In 2020 [ywh233](https://github.com/ywh233/libdrc-streaming) already tried the same layout as this project: a Windows PC that
encodes, a Raspberry Pi on Ethernet, and the GamePad. We found it only after ours worked, but the idea was there first.

If you are missing here, or something is described wrongly, please open an issue.

## Who wrote the rest

**[Claude Code](https://claude.com/claude-code), Anthropic's coding agent, put this project together**: the research, the port
to the Raspberry Pi, the changes to Toffee, the setup scripts, the tests and these texts. A person set the goal, made the
decisions, set up the hardware and tried it with a real GamePad.

## Which license covers which file

Every source file names its license in the first lines (`SPDX-License-Identifier`). The full texts are in
[LICENSES/](LICENSES).

| Files | License | Why |
|---|---|---|
| Everything not listed below, including `pi/padbridge/` and `pc/padbridge.patch` | [GPL-3.0-only](LICENSE) | Ported from Toffee, or changes to it |
| `pi/padbridge/third_party/toffee/`, `pi/padbridge/assets/` | [GPL-3.0-only](LICENSE), Copyright (C) 2026 Gavin Walsh | Unchanged copies from Toffee |
| `pi/ap/` | [AGPL-3.0-only](LICENSES/AGPL-3.0-only.txt) | Follows drc's pairing code |
| `tests/fake_pad.py`, `tests/gamepad_h264.py`, `tests/fake_pc.py`, `tests/run_tests.py` | [GPL-2.0-only](LICENSES/GPL-2.0-only.txt) | Based on Vanilla, or used together with those parts |

The other projects are fetched from their own addresses and keep their own licenses. This repository contains no software, keys
or firmware from Nintendo, and no Wi-Fi firmware: the setup patches the copy that is already on your Raspberry Pi.

There is no warranty; see sections 15 and 16 of the license.

"Wii U", "GamePad" and "Nintendo" are trademarks of Nintendo. "Xbox" and "Windows" are trademarks of Microsoft, "Steam" of
Valve, "Raspberry Pi" of Raspberry Pi Ltd. This project has no connection with any of them, nor with the projects credited here.
