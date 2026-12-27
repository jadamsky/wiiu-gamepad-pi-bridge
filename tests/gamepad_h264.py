# SPDX-License-Identifier: GPL-2.0-only
# Based on Vanilla (https://github.com/vanilla-wiiu/vanilla), GPL-2.0, by its contributors.
"""Turns the GamePad's bare video chunks back into a normal H.264 stream.

The GamePad has the SPS, PPS and slice headers built in, so they are never sent. These are the ones
Vanilla uses (lib/gamepad/video.c).
"""
import struct


class Bits:
    def __init__(self):
        self.bits = ""

    def u(self, value, count):
        self.bits += format(value, f"0{count}b")

    def ue(self, value):
        body = format(value + 1, "b")
        self.bits += "0" * (len(body) - 1) + body

    def done(self):
        self.bits += "1"
        self.bits += "0" * (-len(self.bits) % 8)
        return bytes(int(self.bits[i:i + 8], 2) for i in range(0, len(self.bits), 8))


def _sps():
    b = Bits()
    b.u(0x67, 8); b.u(100, 8); b.u(0, 8); b.u(0x20, 8)
    for v in (0, 1, 0, 0): b.ue(v)
    b.u(0, 2)
    for v in (4, 2, 1): b.ue(v)
    b.u(1, 1)
    b.ue(53); b.ue(29)
    b.u(0b111, 3)
    for v in (0, 5, 0, 0): b.ue(v)
    b.u(1, 1); b.u(0, 8); b.u(0b11, 2)
    for v in (2, 1, 16, 16, 0, 1): b.ue(v)
    return b.done()


START = b"\0\0\0\1"
HEADERS = START + _sps() + bytes.fromhex("0000000168ee060ce8")


def escape(data):
    out, zeros = bytearray(data[:2]), 0  # as Vanilla does, the first two bytes are never escaped
    zeros = 2 if data[:2] == b"\0\0" else 1 if data[1:2] == b"\0" else 0
    for byte in data[2:]:
        if zeros >= 2 and byte <= 3:
            out.append(3)
            zeros = 0
        out.append(byte)
        zeros = zeros + 1 if byte == 0 else 0
    return bytes(out)


class Rebuilder:
    """Feed whole pictures (their five chunks joined) in order; returns Annex-B bytes."""

    def __init__(self):
        self.number = 0

    def picture(self, idr, data):
        self.number = 0 if idr else (self.number + 1) & 0xFF
        header = 0x25B804FF if idr else 0x21E003FF | (self.number << 13)
        return (HEADERS if idr else b"") + START + struct.pack(">I", header) + escape(data)


def read_record(record):
    """One Toffee picture record -> (idr, [five chunks])."""
    idr, count = record[0], struct.unpack_from("<I", record, 1)[0]
    assert idr in (0, 1) and count == 5, "not a picture record"
    chunks, at = [], 5
    for _ in range(5):
        size = struct.unpack_from("<I", record, at)[0]
        chunks.append(record[at + 4:at + 4 + size])
        at += 4 + size
    assert at == len(record), "trailing bytes"
    return bool(idr), chunks


def read_drh(path):
    """All pictures of a .drh file, as raw records."""
    data, at, out = open(path, "rb").read(), 0, []
    while at < len(data):
        size = struct.unpack_from("<I", data, at)[0]
        out.append(data[at + 4:at + 4 + size])
        at += 4 + size
    return out
