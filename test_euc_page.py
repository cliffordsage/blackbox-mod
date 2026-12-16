"""The EUCLID page inside the Looper page (src/euc_page.c, src/looper_page.c), under Unicorn: the SONG round, the footer sheets, the knobs, and a PNG of each sheet (out/euc_test/euc_*.png).\n\npython3 tools/combo.py build all && python3 test_euc_page.py\n"""
import os
import struct
import subprocess
import sys
import zlib

src = open("test_looper.py").read()
exec(compile(src[:src.index("f = draw(5)")], "test_looper.py (setup)", "exec"))   # noqa: S102 - our own test file

import unicorn.arm_const as A  # noqa: E402

fails = 0


def check(label, cond, detail=""):
    global fails
    print(("PASS " if cond else "FAIL ") + label + (f"  [{detail}]" if not cond else ""))
    fails += not cond



MEM = 0x30030000
e.stub(0x080443F0, fn=lambda: e.uc.reg_write(A.UC_ARM_REG_R0, 3 << 20))
e.stub(0x08044404, fn=lambda: e.uc.reg_write(A.UC_ARM_REG_R0, MEM))
e.call("euc_boot")
check("EUCLID has its memory", e.r32(0x388003A4) == MEM)
TR = 88
OFF_UI = 4 * TR + 4 * 16 + 8 + 16 + 4 + 16 + 4 + 4 + 4 + 4 + 4


def touch(kind, x_rel, d):
    e.uc.mem_write(PTA, struct.pack("<2i", 3 + x_rel, 224 - d))
    e.call({"down": "solo_touch_down", "move": "solo_touch_move", "up": "solo_touch_up"}[kind], VIEW, PTA, 0)


def tap(x, d):
    touch("down", x, d)
    touch("up", x, d)


MSG = 0x2403A000


def knob(i, counts):
    i = (1, 2, 0, 3)[i]
    i = i ^ 1 if i < 2 else i
    e.uc.mem_write(MSG, struct.pack("<H", 0x32) + bytes(10) + struct.pack("<h", i) + bytes(2) + struct.pack("<h", counts))
    e.call("looper_view_msg", VIEW, MSG)


# ---- the SONG round: ... DRONE-8, EUCLID, then the stock song screen
e.uc.mem_write(APP + 0x8CA4, b"\x2f")
screens.clear()
tabs = []
for _ in range(6):
    e.call("solo_song_pressed", APP, 0, 0, 0)
    if screens:
        break
    e.call("looper_page_tab")
    tabs.append(e.uc.reg_read(A.UC_ARM_REG_R0))
check("SONG round: SAMPLR, TRIG, DRONE-8, EUCLID, then the stock song screen", tabs == [5, 6, 7, 9] and screens == [0x2D], (tabs, screens))
e.call("looper_page_goto", VIEW, 9)
e.call("looper_page_tab")
check("the EUCLID page is up (tab 9)", e.uc.reg_read(A.UC_ARM_REG_R0) == 9)

# ---- a picture of the screen
fw = open("firmware/BLACKBOX-3.1.9.bin", "rb").read()
pal = [struct.unpack_from("<I", fw, 0x080F1D80 - 0x08040000 + 4 * i)[0] for i in range(48)]
W, H, S = 320, 224, 3


def png(path, w, h, data):
    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    open(path, "wb").write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) +
                           chunk(b"IDAT", zlib.compress(data, 9)) + chunk(b"IEND", b""))


def picture(name):
    f = draw(0)
    img = bytearray(b"\x00" * (W * H * 3))

    def put(x, y, c):
        if 0 <= x < W and 0 <= y < H:
            a = pal[c] if c < len(pal) else 0xFFFF00FF
            o = ((H - 1 - y) * W + x) * 3                    # fill space is y up
            img[o:o + 3] = bytes(((a >> 16) & 255, (a >> 8) & 255, a & 255))
    for x, y, w, h, c, _ in f:
        for yy in range(y, y + h):
            for xx in range(x, x + w):
                put(xx, yy, c)
    for x, y, c in pixels:
        put(x, y, c)
    big = b"".join(b"\x00" + b"".join(bytes(img[(r // S * W + c // S) * 3:(r // S * W + c // S) * 3 + 3]) for c in range(W * S))
                   for r in range(H * S))
    png(f"out/euc_test/euc_{name}.png", W * S, H * S, big)
    return f


def inside(f):
    return (all(x[0] >= 3 and x[0] + x[2] <= 317 and x[1] >= 0 and x[1] + x[3] <= 224 for x in f) and
            all(3 <= px < 317 and 0 <= py < 224 for px, py, _ in pixels))



os.makedirs("out/euc_test", exist_ok=True)
names = ["pattern", "sound", "feel", "step", "out"]
for i, n in enumerate(names):
    tap(3 + 51 * i + 10, 216)                                 # the footer's sheet
    check(f"footer tap: sheet {n}", e.r8(MEM + OFF_UI + 1) == i, e.r8(MEM + OFF_UI + 1))
    f = picture(n)
    check(f"sheet {n}: inside the screen, drawn", inside(f) and len(pixels) > 800, len(pixels))
for j, n in enumerate(["arp", "scale", "random"]):            # FX: each tap the next of its three
    tap(3 + 51 * 5 + 10, 216)
    check(f"FX tap {j + 1}: the {n} sheet", e.r8(MEM + OFF_UI + 1) == 5 + j, e.r8(MEM + OFF_UI + 1))
    f = picture("fx_" + n)
    check(f"sheet fx {n}: inside the screen, drawn", inside(f) and len(pixels) > 800, len(pixels))
tap(3 + 10, 216)
steps0 = e.r8(MEM)
knob(0, 160)
check("knob top-left on PATTERN through the page: STEPS +2", e.r8(MEM) == steps0 + 2, (steps0, e.r8(MEM)))
knob(1, 80)
check("knob top-right: PULSES +1", e.r8(MEM + 1) == 5, e.r8(MEM + 1))
picture("pattern2")
print(f"\n{'ALL PASS' if not fails else str(fails) + ' FAILED'}")
sys.exit(1 if fails else 0)
