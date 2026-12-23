#!/usr/bin/env python3
"""Build the full app image for the first serial write: your ESPHome build + a signature (RBL) where Uascent's bootloader keeps it.
usage: make_image.py <your backup.bin> <image_bk7231n_app.0x011000.crc> <out.bin>"""
import struct, sys, zlib
APP, END = 0x11000, 0x143000
def strip(b): return b"".join(b[i:i+32] for i in range(0, len(b)//34*34, 34))
def fnv(b, h=0x811C9DC5):
    for x in b: h = ((h ^ x) * 0x01000193) & 0xFFFFFFFF
    return h
def crc16(b):
    c = 0xFFFF
    for x in b:
        c ^= x << 8
        for _ in range(8): c = ((c << 1) ^ 0x8005 if c & 0x8000 else c << 1) & 0xFFFF
    return c.to_bytes(2, "big")
def trailer(h, enc, ver=None):
    h = bytearray(h)
    if ver: h[28:52] = ver.ljust(24, b"\0")
    struct.pack_into("<4I", h, 76, zlib.crc32(enc), fnv(enc), len(enc), len(enc))
    struct.pack_into("<I", h, 92, zlib.crc32(bytes(h[:92])))
    return b"".join(bytes(h[i:i+32]) + crc16(h[i:i+32]) for i in (0, 32, 64))
dump, app = (open(p, "rb").read() for p in sys.argv[1:3])
if len(dump) != 0x200000: raise SystemExit("the backup must be the full 2 MiB")
old = dump[END-102:END]; head = strip(old); n = struct.unpack_from("<I", head, 84)[0]
if head[:4] != b"RBL\0" or trailer(head, strip(dump[APP:END])[:n]) != old:
    raise SystemExit("this backup's signature is not where / what we expect: a different firmware layout. Stop and open an issue.")
img = bytearray(b"\xff" * (END-APP))
if len(app) > len(img)-102: raise SystemExit("build too big")
img[:len(app)] = app; img[-102:] = trailer(head, strip(app), b"esphome")
open(sys.argv[3], "wb").write(img); print("ok:", sys.argv[3], hex(len(img)))
