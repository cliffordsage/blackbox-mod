"""The card loader (src/b2load.c) under Unicorn, whole: a unit that holds another build's payload starts with this build's two files on the card. The real loader reads the
file (FatFs stubbed), erases and programs a flash that behaves like flash (an erase sets a sector to ones, a word is programmed once, eight words at a time), checks it and restarts;
the next boot finds it paired. Then: a boot that dies half way, the tries running out, and what the version box says (b2_report). NOT checked: the flash's timing and ECC, the kernel."""
import os
import struct
import subprocess
import sys

from unicorn import UC_HOOK_MEM_WRITE

from emu import Emu

SETS = "solo slice duck chord cond filter cpu od comp tools color seqfix savexml fx2 munchi b2 looper clkmon lira lirarec lirasave crash cave".split()
subprocess.run([sys.executable, "patch.py"] + SETS, check=True, capture_output=True)
D = "out/" + "+".join(SETS)
PAY = open(D + "/BBEXTRA.BIN", "rb").read()
B2, END = 0x08100000, 0xE0000
CR2, KEYR2, LOG = 0x5200210C, 0x52002104, 0x388003A8
e = Emu(D + "/BLACKBOX.bin", "out/cave.elf")
uc = e.uc
for a, n in ((0x38800000, 0x1000), (0xE0000000, 0x100000), (0x58024000, 0x1000)):
    uc.mem_map(a, n)
fails = 0


def check(label, cond, detail=""):
    global fails
    print(("PASS " if cond else "FAIL ") + label + (f"  [{detail}]" if not cond else ""))
    fails += not cond


u32 = lambda a: e.r32(a) & 0xFFFFFFFF
log, words = [], [0]
die_at = [None]                       # stop dead at this many programmed words (the power, a fault, the watchdog)


def regs(uc_, _t, addr, _s, v, _u):
    if addr == CR2 and v & 0x84 == 0x84:
        log.append(("erase", v >> 8 & 7))
        uc.mem_write(B2 + 0x20000 * (v >> 8 & 7), b"\xff" * 0x20000)
    if addr == KEYR2 and v & 0xFFFFFFFF == 0xCDEF89AB:
        e.w32(CR2, 0)


def program(uc_, _t, addr, _s, v, _u):
    if bytes(uc.mem_read(addr, 4)) != b"\xff" * 4 or not e.r32(CR2) & 2:
        log.append(("bad write", hex(addr)))
    words[0] += 1
    if words[0] == die_at[0]:
        log.append("died")
        uc.emu_stop()


def reset(uc_, _t, _a, _s, v, _u):
    log.append("restart")
    uc.emu_stop()


uc.hook_add(UC_HOOK_MEM_WRITE, regs, begin=0x52002100, end=0x5200211F)
uc.hook_add(UC_HOOK_MEM_WRITE, program, begin=B2, end=B2 + END - 1)
uc.hook_add(UC_HOOK_MEM_WRITE, reset, begin=0xE000ED0C, end=0xE000ED0F)
card, pos = [PAY], [0]


def f_open():
    pos[0] = 0
    e.calls.append("open")


def f_read():
    d = card[0][pos[0]:pos[0] + e.arg(2)]
    pos[0] += len(d)
    uc.mem_write(e.arg(1), d)
    e.w32(e.arg(3), len(d))


e.stub(0x08086534, f_open, 0)
e.stub(0x08086866, f_read, 0)
e.stub(0x08086D76, None, 0)


def boot(rsr=0, die=None):
    log.clear()
    words[0], die_at[0] = 0, die
    uc.mem_write(0x100, b"\xee" * 32)
    e.w32(CR2, 1)
    e.w32(0x580244D0, rsr << 16)
    e.call("b2_boot")
    uc.mem_write(0x240021B9, b"\1")                 # stock has found the card
    try:
        e.call("b2_load_poll", count=60_000_000)
    except AssertionError:                          # it restarted, or died
        pass
    return list(log)


def report():
    out = []
    for i in range(3):
        e.call("b2_report", i, 0x24060000)
        out.append(e.cstr(0x24060000))
    return out


other = bytearray(PAY)
other[0x2000] ^= 0x55
other[12:16] = struct.pack("<I", sum(struct.unpack(f"<{len(PAY) // 4 - 8}I", bytes(other[32:]))) & 0xFFFFFFFF)


def unit():                                         # as another build left it
    uc.mem_write(0x38800000, b"\xa5" * 0x1000)
    uc.mem_write(B2, b"\xff" * END)
    uc.mem_write(B2, bytes(other))
    uc.mem_write(B2 + 0xC0000, struct.pack("<8I", 0x43324242, 0xFFFFFFFF ^ 0x43324242, 1, 0, 0, 0, 0, 0))


bank = lambda: bytes(uc.mem_read(B2, len(PAY)))
unit()
r = boot()
check("another build's payload: six sectors erased, all written, checked, one restart", r == [("erase", i) for i in range(6)] + ["restart"] and bank() == PAY, r)
r = boot()
check("the next boot: paired, nothing written, no restart, no report", r == [] and u32(0x100) == 0x42325041 and report() == ["", "", ""] and not u32(0x104) & 4, (r, report()))

unit()
r = boot(die=100_000)
check("a boot that dies half way leaves no valid payload", r[-1] == "died" and bank()[:32] == b"\xff" * 32, r[-2:])
e.w32(0x38800B38, 0x31435243)                       # crash.c's record: a bus fault at 0x080fb6e0
uc.mem_write(0x38800B38 + 12, bytes([3, 1]))
e.w32(0x38800B38 + 20, 0x080FB6E0)
r = boot(rsr=0x0440, die=100_000)
r = boot(rsr=0x1000, die=100_000)
r = boot(rsr=0x1000)
check("three deaths, the fourth try gets through", r[-1] == "restart" and bank() == PAY, r[-2:])

unit()
for i in range(4):
    boot(rsr=0x1000 + i, die=100_000)
e.w32(0x38800B38, 0x31435243)
uc.mem_write(0x38800B38 + 12, bytes([3, 1]))
e.w32(0x38800B38 + 20, 0x080FB6E0)
r = boot(rsr=0x0440)
check("four deaths: it leaves the flash alone and does not restart any more", r == [], r)
check("... and says why: 4 tries, the file is good, it died writing; a bus fault, its flags; the address", report() == ["141141%", "230440%", "30FB6E0%"], report())
boot(rsr=0x0040)
check("the report stays over later boots", report() == ["141141%", "230440%", "30FB6E0%"], report())
card[0] = PAY[:-64]
unit()
boot()
check("a file cut short: nothing erased, the report says so", log == [] and report()[0] == "103101%", (log, report()))
print(f"\n{fails} failure(s)")
sys.exit(1 if fails else 0)
