#!/usr/bin/env python3
"""Write the image from make_image.py. Only touches 0x11000-0x143000 (not the bootloader or the Wi-Fi calibration).
Every block is checked; correct blocks are skipped; after a contact slip it reconnects and continues.
usage: write_flash.py <port> <image.bin> [--c3]      --c3 = through tools/esp32c3_bridge"""
import sys, time, serial
from bk7231tools.serial import BK7231Serial
from bk7231tools.serial.base import EraseSize
port, img, c3 = sys.argv[1], open(sys.argv[2], "rb").read(), "--c3" in sys.argv
A, N = 0x11000, len(img)//4096
if len(img) != 0x132000: raise SystemExit("wrong image size: use make_image.py")
say = lambda *a: print(time.strftime("%T"), *a, flush=True)
def wait_c3():
    s = serial.Serial(port, 115200, timeout=1); t = last = 0
    while True:
        l = s.readline().decode(errors="replace").strip()
        if "LINKED" in l: s.close(); return
        if l.startswith("G4"):
            if time.time()-last > 3: say("no contact yet:", l); last = time.time()
        elif time.time()-t > 2: s.write(b"!!RELINK!!"); s.flush(); t = time.time()
i = skipped = slips = fails = 0
while i < N:
    k = None
    try:
        if c3: wait_c3()
        else: say("waiting for the chip: power-cycle the board now")
        k = BK7231Serial(port, 115200, link_timeout=20, cmnd_timeout=1.0); k.info = k.warn = lambda *a: None
        k.connect(); k.flash_unprotect(); say("linked, block", i, "of", N)
        while i < N:
            p, ad = img[i*4096:i*4096+4096], A+i*4096
            try: k.check_crc(ad, p); i += 1; skipped += 1; continue
            except ValueError as e:
                if "No response" in str(e): raise
            k.flash_erase_block(ad, EraseSize.SECTOR_4K)
            if not p.strip(b"\xff"): k.check_crc(ad, p)
            elif fails < 2: k.flash_write_4k(ad, p, crc_check=True)
            else:   # big packets keep failing: use small ones
                for o in range(0, 4096, 256): k.flash_write_bytes(ad+o, p[o:o+256], crc_check=True)
            i += 1; fails = 0
            if i % 28 == 0: say(f"{100*i//N}%")
        k.reboot_chip()
    except (ValueError, RuntimeError, TimeoutError, OSError) as e:
        slips += 1; fails += 1; say("lost contact at block", i, "-", str(e)[:80]); time.sleep(.3)
    finally:
        if k: k.serial.close()
say("ALL WRITTEN AND CHECKED. Already right:", skipped, "slips:", slips, "- restarted; look for it on your Wi-Fi")
