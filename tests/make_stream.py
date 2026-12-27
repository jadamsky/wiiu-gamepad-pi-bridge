# SPDX-License-Identifier: GPL-3.0-only
"""Makes a GamePad-format test stream (.drh) with Toffee's real encoder, and times the encoder.

    python make_stream.py path/to/encoder.exe out.drh [--seconds 10] [--idr-every 60]

A .drh file is a list of [u32 size][Toffee picture record]. Runs on Windows.
"""
import argparse, os, struct, subprocess, tempfile

W, H = 864, 480
FRAME = W * H * 3 // 2

ap = argparse.ArgumentParser()
ap.add_argument("encoder")
ap.add_argument("out")
ap.add_argument("--seconds", type=int, default=10)
ap.add_argument("--idr-every", type=int, default=60)
ap.add_argument("--preset", default="veryfast")
a = ap.parse_args()

source = subprocess.Popen(
    ["ffmpeg", "-v", "error", "-f", "lavfi", "-i", f"testsrc2=size={W}x{H}:rate=60:duration={a.seconds}",
     "-pix_fmt", "yuv420p", "-f", "rawvideo", "-"], stdout=subprocess.PIPE)
trace = os.path.join(tempfile.gettempdir(), f"encoder-trace-{os.getpid()}.csv")
encoder = subprocess.Popen([a.encoder], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                           env={**os.environ, "TOFFEE_ENCODER_PRESET": a.preset, "TOFFEE_ENCODER_PROFILE": trace})
sizes = []
with open(a.out, "wb") as out:
    while len(pixels := source.stdout.read(FRAME)) == FRAME:
        encoder.stdin.write(bytes([len(sizes) % a.idr_every == 0]) + pixels)
        encoder.stdin.flush()
        size = encoder.stdout.read(4)
        record = encoder.stdout.read(struct.unpack("<I", size)[0])
        out.write(size + record)
        sizes.append(len(record))
encoder.stdin.close()
if encoder.wait() or not sizes:
    raise SystemExit("the encoder failed")
with open(trace) as f:
    rows = [line.strip().split(",") for line in f][1:]
os.remove(trace)
times = sorted(int(r[7]) for r in rows)
print(f"{len(sizes)} pictures, average {sum(sizes)//len(sizes)} bytes, largest {max(sizes)}; "
      f"encode time ms: median {times[len(times)//2]/1000:.2f}, 99% {times[len(times)*99//100]/1000:.2f}, max {times[-1]/1000:.2f}")
