# What we measured and learned

Notes for anyone who wants to build something similar or change this. All of it comes from one setup: a Raspberry Pi 4 with its
built-in Wi-Fi, one GamePad, and a Windows 11 PC with an i7-12700K, in December 2026.

## The radio

- **The built-in Wi-Fi is good enough**, with drc's driver and firmware patches. Ten minutes of the standby picture: no
  dropouts, 182 input reports a second, 100 of 217,333 packets lost for good.
- **While streaming, losses come in bursts.** In the first game, the GamePad asked for 2 repair pictures in eight minutes (28,700
  pictures), then for 267 in the next 80 seconds. An average hides this. The bursts got worse with distance, and the
  GamePad's own input reports paused at the same time (up to 0.46 s), so the link fades in both directions.
- **Retry limits made no difference.** 7/4 and 20/20 swapped every 10 s for 20 minutes: 1 and 0 lost packets of 383,000 each.
- **Timestamps must be the radio's own clock (TSF).** An error of about 1 ms makes the GamePad restart its video. Reading the
  clock takes 0.36 ms with traffic, but 3.5 ms when the radio is quiet, because the chip dozes. `tsf.h` drops the slow
  reads and smooths the rest.
- Raspberry Pi OS keeps Wi-Fi off until it is set up. hostapd does not notice when something switches the radio off, and the
  radio clock then stands still. `padap.py` watches for that.
- The GamePad cannot join normal Wi-Fi: its key derivation and its security identifiers are Nintendo's own.

## The encoder

- The GamePad needs H.264 without headers, one slice cut into five pieces, and no planar prediction. NVENC and Intel Quick
  Sync cannot make that, so a patched x264 does it on the CPU and the graphics card is left to the game.
- 99% of busy pictures at the same size: 5.8 ms with x264's `fast`, 2.7 ms with `veryfast`. We use `veryfast`. No game was running.
- **A sudden change, like a window opening, used to cost 10 to 18 ms.** The picture came out over 64 KB and had to be encoded
  again. `picture_cost.h` now predicts the size first. In the bench, pictures encoded twice fell from 8 to 2 of 690, and
  those over 6 ms from 16 to 3.

## Timing

- **Two free-running clocks cost up to a whole picture of lag.** So the Pi tells the PC how early each picture arrived, and the PC
  moves its next capture (`capture_steering.h` in the patch).
- The first version kept more distance after every late picture, and one lost packet was enough to make pictures wait 7.7 ms
  instead of 2.5. Now only a miss that more distance would have prevented counts.
- In the test without a radio: 5.6 ms from capture to handing the picture to the radio (median). With a real GamePad, pictures still
  wait about 5.5 ms on the Pi, so there is something left to gain.
- **Not measured: the total lag** from pressing a button to seeing the result. A phone filming both screens at 240 fps would show it.

## Windows

- GamePad input does not count as activity, so the screen saver starts in the middle of a game. The app holds it off.
- 2560x1440 is unreadable on a screen this small. The app switches the main display to 1280x720 while the GamePad is on. Windows
  treats the change as temporary, so the old size comes back even when the app is killed.
- The virtual Xbox controller is plugged in only while the GamePad is on. Otherwise it would hold player 1 all day.
- **HOME arrives as the Xbox button.** Steam ignores that button while Windows' Game Bar uses it, which is the default
  (`steamui.txt` in Steam's logs says so). `install.ps1 home` switches that off; Steam notices without a restart.
- With a static MinGW and Qt build, a plain `std::thread` that touches Qt could crash as it ended. Use `worker_thread.h`.

## Looking for a problem

- PC: `%LOCALAPPDATA%\Toffee\Toffee\logs\session-*.log`. Each late picture has a `LATE` line with the time every step took.
- Pi: `journalctl -u padbridge`. In the `PC_VIDEO_STATS` line, `idr_requests` counts requests for a repair picture,
  `retry_exhausted` lost packets, and `early_avg_us` how long pictures wait.

## Open points

1. Measure the total lag, then lower the waiting time on the Pi.
2. A long session with a demanding game, to see whether the encoder keeps its times.
3. 48 kHz sound. It is 24 kHz now, which Toffee chose for its slower USB link.
4. Longer range: a USB Wi-Fi adapter with an antenna. drc-wifi-drivers has a patch for the TP-Link Archer TX20U Plus; we have
   not tried it.
