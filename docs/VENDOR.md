# Upstream code

The projects this one is built on are not in this repository. [`get-upstream.sh`](../get-upstream.sh) fetches them at the
versions below. Who made them, and under which license, is in [CREDITS.md](../CREDITS.md).

| Folder | Project and commit | Used for |
|---|---|---|
| `vendor/drc` | [ben4shot/drc](https://github.com/ben4shot/drc) `aa62c886a3adfc3fa740479cfb610bdf0ac7f48e` | hostapd with the Wii U's changes. Its pairing steps (`rust/drcd/src/vincular.rs`) are behind `pi/ap/padap.py` |
| `vendor/drc-wifi-drivers` | [ben4shot/drc-wifi-drivers](https://github.com/ben4shot/drc-wifi-drivers) `85d7e214b3605bc1b8a14c40674a55f38fad741d` | Patches for the Pi 4's Wi-Fi driver and firmware |
| `pc/toffee` | [Gavwalsh15/toffee_wiiu](https://github.com/Gavwalsh15/toffee_wiiu) `c40fd9112cec1b5f525030b926c1054ae809d975` plus `pc/padbridge.patch` | The PC app |
| `vendor/toffee` | the same, unchanged | Reference. `pi/padbridge` is a port of its ESP32 firmware |
| `vendor/vanilla` | [vanilla-wiiu/vanilla](https://github.com/vanilla-wiiu/vanilla) `9f205694e2f940278ae335adb370c8b660aa7195` | Reference: packet formats, seen from the GamePad's side. Basis of `tests/fake_pad.py` and `tests/gamepad_h264.py` |

## After changing the PC app

In `pc/toffee`: `git add -N` any new file, then `git -c core.safecrlf=false diff --binary > ../padbridge.patch`. Check it with
`git -C ../../vendor/toffee apply --check ../../pc/padbridge.patch`.
