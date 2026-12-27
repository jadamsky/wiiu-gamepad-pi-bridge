# SPDX-License-Identifier: GPL-3.0-only
"""How large does a picture get when a lot changes at once?  python cuts.py path/to/encoder.exe [PICTURES.yuv]
Encodes B right after A at several quantizers, for desktop-, photo- and game-like pictures, next to the cost that
picture_cost.h computes from the two. Used to fit PictureSizeControl::qpFor. Nothing is shown on the screen."""
import glob, os, subprocess, sys
import numpy as np
from PIL import Image, ImageDraw, ImageFont

W, H = 864, 480
rng = np.random.default_rng(1)
FONT = r"C:\Windows\Fonts\segoeui.ttf"


def desktop(photo, windows, size):  # at 1280x720 like the PC's screen, then shrunk like the app does
    image = photo.resize((1280, 720)).copy()
    draw = ImageDraw.Draw(image)
    font = ImageFont.truetype(FONT, size)
    for x, y, w, h, dark in windows:
        ground, ink = ((32, 32, 32), (230, 230, 230)) if dark else ((250, 250, 250), (20, 20, 20))
        draw.rectangle((x, y, x + w, y + h), fill=ground, outline=(120, 120, 120))
        draw.rectangle((x, y, x + w, y + 32), fill=(70, 70, 90) if dark else (225, 230, 240))
        for line in range(y + 42, y + h - size, int(size * 1.6)):
            words = " ".join("".join(chr(97 + c) for c in rng.integers(0, 26, rng.integers(2, 10))) for _ in range(40))
            while draw.textlength(words, font) > w - 24:
                words = words[:-6]
            draw.text((x + 12, line), words, ink, font)
    return image


def i420(image):
    # RGB to limited-range YUV as in capture_converter.cpp
    a = np.asarray(image.convert("RGB").resize((W, H), Image.BILINEAR)).astype(int)
    r, g, b = a[..., 0], a[..., 1], a[..., 2]
    y = ((66 * r + 129 * g + 25 * b + 128) >> 8) + 16
    r, g, b = (c.reshape(H // 2, 2, W // 2, 2).sum((1, 3)) // 4 for c in (r, g, b))
    u, v = ((-38 * r - 74 * g + 112 * b + 128) >> 8) + 128, ((112 * r - 94 * g - 18 * b + 128) >> 8) + 128
    return np.concatenate([c.clip(0, 255).astype(np.uint8).ravel() for c in (y, u, v)])


def cost(now, before):  # as picture_cost.h
    a, b = (p[: W * H].reshape(H, W).astype(int) for p in (now, before))
    blocks = lambda d: np.abs(d).reshape(H // 16, 16, W // 16, 16).sum((1, 3))
    across, down = np.zeros_like(a), np.zeros_like(a)
    across[:, 1:], down[1:] = a[:, 1:] - a[:, :-1], a[1:] - a[:-1]
    return np.minimum(blocks(a - b), (blocks(across) + blocks(down)) // 2).sum() / (W * H)


photos = [Image.open(p) for p in sorted(glob.glob(r"C:\Windows\Web\Wallpaper\*\*.jpg"))[:40:4]]
pairs = []
for i, photo in enumerate(photos):
    other = photos[(i + 1) % len(photos)]
    pairs += [("photo to photo", photo, other)]
    if i < 5:
        big = [(60, 40, 1100, 620, i % 2)]
        pairs += [("window opens", photo, desktop(photo, big, 15)), ("small window", photo, desktop(photo, [(300, 200, 420, 260, i % 2)], 15)),
                  ("text to text", desktop(photo, big, 15), desktop(photo, big, 15)), ("large text", photo, desktop(photo, big, 26)),
                  ("window closes", desktop(photo, big, 15), photo)]
    pairs += [("photo moves", photo.resize((1300, 740)).crop((0, 0, 1280, 720)), photo.resize((1300, 740)).crop((9, 4, 1289, 724)))]
env = dict(os.environ, TOFFEE_ENCODER_QP="8", TOFFEE_ENCODER_PRESET="veryfast")
encoder = subprocess.Popen([sys.argv[1]], stdin=subprocess.PIPE, stdout=subprocess.PIPE, env=env, creationflags=0x08000000)


def encode(pixels, qp, idr=0):
    encoder.stdin.write(bytes([qp << 1 | idr]) + pixels.tobytes()); encoder.stdin.flush()
    record = encoder.stdout.read(int.from_bytes(encoder.stdout.read(4), "little"))
    return len(record), record[0]


QPS = range(8, 45, 4)
print(f"{'':15} cost " + "".join(f"{'QP' + str(q):>7}" for q in QPS) + "   KB; * = too large, sent as a full picture")
rows = []
for name, a, b in pairs:
    a, b = i420(a), i420(b)
    sizes = []
    for qp in QPS:
        encode(a, 0, 1)
        for q in (24, 12, 8, 8):
            encode(a, q)
        size, full = encode(b, qp)
        sizes.append(None if full else size / 1024)
    c = cost(b, a)
    rows.append((c, sizes))
    print(f"{name:15}{c:5.1f} " + "".join(f"{'*' if s is None else format(s, '.1f'):>7}" for s in sizes))
encoder.stdin.close()
if len(sys.argv) > 2:  # the same pictures for bench.exe
    with open(sys.argv[2], "wb") as out:
        for name, a, b in pairs[:30]:
            out.write(i420(a).tobytes() + i420(b).tobytes())
