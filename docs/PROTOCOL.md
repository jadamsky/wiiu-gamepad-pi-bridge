# How the pieces talk

```
PC (Toffee) --TCP 50200--> Pi (padbridge) --UDP over 5 GHz--> GamePad
```

## PC and bridge

Toffee's own USB protocol (version 4), sent over TCP instead. Every record has a 20-byte header, little-endian:

| Bytes | Meaning |
|---|---|
| 0-3 | `TVU1` from the PC, `TVB1` from the bridge |
| 4 | type |
| 5-7 | zero |
| 8-11 | sequence number |
| 12-15 | payload length |
| 16-19 | CRC-32 of the payload |

| Type | From the PC | | Type | From the bridge |
|---|---|---|---|---|
| 1 | start (stream profile 5) | | 0x10 | hello: protocol version, boot number. Every second |
| 2 | picture: full or not, then five H.264 pieces | | 0x11 | state: GamePad ready, pairing, pairing code |
| 3 | end | | 0x12 | picture done |
| 6 | rumble, in ms | | 0x13 | ready for pictures |
| 7 | sound, 10 ms of ADPCM | | 0x14 | the GamePad needs a full picture |
| 8 | pair a GamePad, with the code to use | | 0x15 | a full picture went out |
| 9 | brightness, 1-5 | | 0x16 | error text |
| | | | 0x17 | input report, 128 bytes, about 180 a second |

At most three pictures may be on their way at once.

**Our one addition:** "picture done" carries 4 bytes: how many microseconds before its turn the picture had arrived.
The PC uses it to time its captures (`pc/toffee/src/stream/capture_steering.h`):

- It aims for 2.5 ms. A picture that waits longer was captured too early, so it is older than it had to be.
- Small errors are corrected by at most 0.5 ms per picture.
- More than half a period too early means the picture waits behind another one, so the PC skips ahead at once. Without
  that, one hiccup would leave a whole extra frame of lag for the rest of the session.
- After such a miss the PC keeps 0.5 ms more distance, and slowly takes it back.

The original app ignores these bytes, and our app still works with an ESP32 bridge that does not send them.

## Bridge and GamePad

The GamePad's firmware fixes all of this. Console 192.168.1.10, GamePad 192.168.1.11.

| | GamePad port | Our port |
|---|---|---|
| Messages | 50110 | 50010 |
| Video | 50120 | 50020 |
| Sound, and the clock for the video | 50121 | 50021 |
| Input | 50122 | 50022 |
| Commands | 50123 | 50023 |

- 864x480 (854x480 visible), one picture every 16,683 us.
- H.264 without headers: one slice cut into five pieces, and no planar prediction. Ordinary encoders cannot produce it.
- Timestamps are the **radio's own clock** (TSF). An error of about 1 ms makes the GamePad restart its video.
- It switches itself off after about 75 s without video, so the bridge sends a standby picture when no PC streams.

### Never send

- A UVC/UAC query with byte 3 not zero: the GamePad goes into Wii mode until it is power-cycled.
- Commands that write firmware or settings: service 0 methods 2-5 and 0x0b-0x0f; (5,0x0c); (4,0x01), (4,0x19), (4,0x1a).
- The infrared command (5,0x11).
- Do not fix the radio's rates with `iw ... set bitrates`, and do not change the timestamp offset during a session.

### Pairing

Four symbols: spade 0, heart 1, diamond 2, club 3. The WPS PIN is the four digits plus `5678`. The last byte of our MAC
address is the four digits, two bits each. Pairing uses a temporary network named `WiiU` + first 11 hex digits of the MAC
+ all 12 + `_STA1` on channel 36, and hands over the real network's name and key inside a WPS credential. The real network is
hidden, WPA2 with the Wii U's own key derivation, so it needs the patched hostapd.
