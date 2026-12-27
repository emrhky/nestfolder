#!/usr/bin/env python3
"""Kaldirirken ust klasorun simgesinden ic klasorun silinmesini dener.
Kullanim: test_icon.py <test_main> <gecici klasor>"""
import os, sqlite3, struct, subprocess, sys
import make_db

CENTERS = [(24, 30), (64, 30), (104, 30), (4, 64), (44, 64), (84, 64), (124, 64), (24, 98), (64, 98), (104, 98)]

def pixels(slots, stray=False):
    px = [[0] * 128 for _ in range(128)]
    for s in slots:
        cx, cy = CENTERS[s]
        for y in range(128):
            for x in range(128):
                if (x + .5 - cx) ** 2 + (y + .5 - cy) ** 2 < 256: px[y][x] = s + 1
    if stray: px[2][2] = 1
    return px

def dds(px):
    out = bytearray(b"DDS " + struct.pack("<7I", 124, 0x21007, 128, 128, 0, 0, 1) + bytes(44) +
                    struct.pack("<2I", 32, 4) + b"DXT5" + bytes(20) + struct.pack("<I", 0x401008) + bytes(16))
    assert len(out) == 128
    for by in range(32):
        for bx in range(32):
            bits = 0; c = 0
            for i in range(16):
                v = px[by * 4 + i // 4][bx * 4 + i % 4]
                if v: c = v * 5000
                bits |= (0 if v else 1) << (3 * i)
            out += bytes([255, 0]) + bits.to_bytes(6, "little") + struct.pack("<HHI", c, c, 0)
    return bytes(out) + bytes(128)       # Shell arkada fazladan bayt birakir

def run(name, before, changed):
    db = os.path.join(sys.argv[2], "icon.db")
    if os.path.exists(db): os.remove(db)
    make_db.make(db)
    c = sqlite3.connect(db)
    c.execute("UPDATE tbl_appinfo_icon SET reserved05=? WHERE title='Test A'", (before,)); c.commit(); c.close()
    out = subprocess.run([sys.argv[1], "unnest", db], capture_output=True, text=True).stdout
    c = sqlite3.connect(db)
    got = c.execute("SELECT reserved05 FROM tbl_appinfo_icon WHERE title='Test A'").fetchone()[0]
    c.close()
    # Test A: 0 ve 2 ic klasor, 1 uygulama. Geride yalnizca uygulama kalmali.
    want = before
    if changed:
        w = bytearray(before)
        for i in range(1024):
            bx, by = i % 32, i // 32
            if 3 <= by < 12 and (2 <= bx < 10 or 22 <= bx < 30): w[128 + i * 16:144 + i * 16] = bytes(16)
        want = bytes(w)
    ok = "r=0 moved=2" in out and got == want
    print("ok   " if ok else "FAIL ", "simge:", name)
    return ok

full = dds(pixels([0, 1, 2]))
r = [run("ic klasorler silinir, uygulama kalir", full, True),
     run("yerlesim disi resim: dokunulmaz", dds(pixels([0, 1, 2], True)), False),
     run("icerikle ortusmeyen resim: dokunulmaz", dds(pixels([1, 7])), False),
     run("kisa resim: dokunulmaz", full[:5000], False),
     run("DXT5 degil: dokunulmaz", full.replace(b"DXT5", b"DXT1"), False)]
sys.exit(0 if all(r) else 1)
