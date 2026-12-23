#!/usr/bin/env python3
"""Fix ltchiptool's division by zero with Uascent's key (libretiny-eu/ltchiptool issue 78). Run once, after the first build failed."""
import glob, os
hits = glob.glob(os.path.expanduser("~/.platformio/penv/.libretiny/lib/python3*/site-packages/ltchiptool/soc/bk72xx/util/crypto.py"))
if not hits: raise SystemExit("ltchiptool not found: run `esphome compile` once first (it will fail, that's expected)")
old = "                (0, 0),\n                (2**8, 2**24),"
for p in hits:
    t = open(p).read()
    if old not in t: print("already patched or a different version:", p); continue
    os.unlink(p)   # it can be hard-linked to a shared package cache: replace the file, don't edit it in place
    open(p, "w").write(t.replace(old, "                (1, 0),  # was (0, 0)\n                (2**8, 2**24),"))
    print("patched", p)
