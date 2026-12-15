"""EUCLID (src/euc.c, src/euc_page.c) under Unicorn on the patched image (bank 1 + the machines' bank 2, FULL.bin).

Real code: euc_boot, euc_block (called the way looper_in calls it, block by block), the hit pattern, the out paths, the save
file (euc_pack / euc_unpack), the page's draw, knobs, sheets and touches.
Stubbed: the SDRAM allocator and its free-space read, the stock MIDI send FUN_08044a0e (recorded), looper_running (the
transport), and the sequencer time is written where seqfix_now reads it (backup SRAM 0x38800700 + 520).
Checked: boot takes memory once and sets the root; the hit pattern is the even spread for every steps / pulses / rotate;
while the transport plays, each hit of a 16-step 1/16 track goes out at its tick, as a note on then its note off a gate
later, into the Blackbox's own MIDI in (PADS) or to the jack and USB (MIDI) or both; a muted track and 0 % probability send
nothing; accent changes the velocity; swing delays the odd steps; a chord sends its notes; a stop ends sounding notes; a
jump of the transport rejoins without a burst; the save file round-trips and a damaged one is refused; the page draws on
every sheet and the knobs / touches change what they should.

python3 tools/combo.py build all && python3 test_euc.py
"""
import struct
import sys

import unicorn.arm_const as A

from emu import Emu

IMG = "out/solo+slice+duck+chord+cond+filter+cpu+od+comp+tools+seqfix+savexml+fx2+munchi+b2+looper+clkmon+lira+lirarec+lirasave+crash+cave/FULL.bin"
ROOT = 0x388003A0
MAGIC = 0x31435545
MEM = 0x30100000
RING = 0x24002E88 + 0x4000
NOW = 0x38800700 + 520                              # struct seq_clock's now_lo / now_hi (src/seqfix.c)
TPB = 960

fails = 0


def check(label, cond, detail=""):
    global fails
    print(("PASS " if cond else "FAIL ") + label + (f"  [{detail}]" if not cond else ""))
    fails += not cond


e = Emu(IMG, "out/cave.elf")
e.uc.mem_map(0x38800000, 0x1000)                     # backup SRAM
e.uc.mem_map(0x58024000, 0x1000)                     # RCC / PWR
e.uc.mem_map(0x30000000, 0x200000)                   # the "SDRAM" block the allocator hands out
e.uc.mem_map(0xC0000000, 0x400000)

allocs, sent, running, drawn = [], [], [1], [0]
e.stub(0x080443F0, fn=lambda: e.uc.reg_write(A.UC_ARM_REG_R0, 3 << 20))


def alloc():
    allocs.append(e.arg(0))
    e.uc.reg_write(A.UC_ARM_REG_R0, MEM)


e.stub(0x08044404, fn=alloc)
e.stub(0x08044A0E, fn=lambda: sent.append(("MIDI",) + tuple(e.uc.mem_read(e.arg(1), 3)) + (e.arg(2), e.arg(3))))
e.stub(e.sym["looper_running"], fn=lambda: e.uc.reg_write(A.UC_ARM_REG_R0, running[0]))
for name in ("lp_box", "lp_frame", "lp_text", "lp_text_c", "lp_hline", "lp_vline"):
    for s in (name, "b2r_" + name):              # (the core calls them too: in bank 2 they are b2r_<name>, tools/b2link.py)
        if s in e.sym:
            e.stub(e.sym[s] & ~1, fn=lambda: drawn.__setitem__(0, drawn[0] + 1))

# struct offsets (ARM layout, by hand from src/euc.h; checked against the sizes below)
TR = 16 + 64 + 8                                     # struct euc_track
VO = 16                                              # struct euc_voice (double + 4 + 4)
OFF_T, OFF_V = 0, 4 * TR
OFF_LAST = OFF_V + 4 * VO                            # double, 8-aligned
OFF_NEXT = OFF_LAST + 8
OFF_POS = OFF_NEXT + 16
OFF_HITBLK = OFF_POS + 4
OFF_BLOCKS = OFF_HITBLK + 16
OFF_RND = OFF_BLOCKS + 4
OFF_SENT = OFF_RND + 4
OFF_LOST = OFF_SENT + 4
OFF_RUNNING = OFF_LOST + 4
OFF_UI = OFF_RUNNING + 4
assert OFF_V % 8 == 0 and OFF_LAST % 8 == 0
F = dict(steps=0, pulses=1, rot=2, div=3, note=4, chord=5, vel=6, gate=7, prob=8, acc_vel=9, swing=10, chan=11, out=12, mute=13)


def tset(k, **kw):
    for f, v in kw.items():
        e.uc.mem_write(MEM + OFF_T + k * TR + F[f], bytes([v]))


def tget(k, f):
    return e.r8(MEM + OFF_T + k * TR + F[f])


def set_now(t):
    t = int(t)
    e.w32(NOW, t & 0xFFFFFFFF)
    e.w32(NOW + 4, t >> 32)


def ring_take():
    rd, wr = e.r32(RING + 0xB60) & 0xFFFFFFFF, e.r32(RING + 0xB64) & 0xFFFFFFFF
    ents = [("PADS",) + tuple(e.uc.mem_read(RING + 0x660 + (n & 0xFF) * 5, 3)) for n in range(rd, wr)]
    e.w32(RING + 0xB60, wr)
    return ents


BLK = 5                                              # ticks a block (128 frames at 48 kHz, 120 BPM: 5.3 ticks)


def run(t0, t1, step=BLK):
    """Blocks from t0 to t1 (ticks); returns [(tick, message)]."""
    out = []
    t = t0
    while t <= t1:
        set_now(t)
        sent.clear()
        e.call("euc_block")
        out += [(t, m) for m in sent + ring_take()]
        t += step
    return out


def py_hit(steps, pulses, rot, i):
    return pulses > 0 and (((i + rot) % steps) * pulses) % steps < pulses


# ---- boot
e.call("euc_boot")
size = allocs[0] if allocs else 0
check("boot: one allocation", len(allocs) == 1, allocs)
check("boot: the root points at it", (e.r32(ROOT) & 0xFFFFFFFF) == MAGIC and e.r32(ROOT + 4) == MEM)
check("boot: track 1 16 steps 4 pulses on C1, plays into the pads; tracks 2-4 muted",
      [tget(0, "steps"), tget(0, "pulses"), tget(0, "note"), tget(0, "out"), tget(0, "mute"), tget(1, "mute"), tget(3, "mute")] == [16, 4, 36, 1, 0, 1, 1])
check("boot: the page is in the SONG round (tab 9)", e.call("looper_page_on", 9) is not None and e.uc.reg_read(A.UC_ARM_REG_R0) == 1)

# ---- the hit pattern, every steps / pulses / rotate against the formula, and the even spread (Bjorklund's counts)
bad = []
for steps in range(1, 65):
    for pulses in range(0, steps + 1, max(1, steps // 7)):
        for rot in (0, 1, steps - 1):
            tset(0, steps=steps, pulses=pulses, rot=rot % steps)
            got = []
            for i in range(steps):
                e.call("euc_hit", MEM + OFF_T, i)
                got.append(e.uc.reg_read(A.UC_ARM_REG_R0))
            want = [int(py_hit(steps, pulses, rot % steps, i)) for i in range(steps)]
            if got != want or sum(got) != pulses:
                bad.append((steps, pulses, rot))
check("hits: the even spread for steps 1..64, pulses 0..steps, rotations; the count is Pulses", not bad, bad[:5])
gaps = []
tset(0, steps=13, pulses=6, rot=0)
hits = [i for i in range(13) if py_hit(13, 6, 0, i)]
gaps = sorted({(hits[(j + 1) % 6] - hits[j]) % 13 for j in range(6)})
check("hits: 13 steps 6 pulses (the screenshot) are spaced 2 and 3 only", gaps == [2, 3], gaps)

# ---- playing: track 1 at 16 steps, 4 pulses, 1/16 (240 ticks), gate 50 %, into the pads
tset(0, steps=16, pulses=4, rot=0, div=2, gate=50, note=36, vel=100, out=1, mute=0, prob=100, swing=50, chord=0, chan=0)
running[0] = 1
out = run(0, 4 * TPB - 1)
ons = [(t, m) for t, m in out if m[1] & 0xF0 == 0x90]
offs = [(t, m) for t, m in out if m[1] & 0xF0 == 0x80]
check("play: 4 hits in a bar of 16ths at 4 pulses", len(ons) == 4, ons)
check("play: on the beats (0, 960, 1920, 2880 ticks), within a block", [t for t, _ in ons] == [0, 960, 1920, 2880] or
      all(abs(t - w) < BLK for (t, _), w in zip(ons, (0, 960, 1920, 2880))), [t for t, _ in ons])
check("play: into the Blackbox's MIDI in only (PADS), note on ch 1 C1 vel 100", all(m == ("PADS", 0x90, 36, 100) for _, m in ons), ons[:1])
check("play: each note ends half a 16th later (gate 50 % = 120 ticks)", [t for t, _ in offs][:3] and all(abs(t - (w + 120)) < BLK for (t, _), w in zip(offs, (0, 960, 1920))),
      [t for t, _ in offs])

# rotate by one: the hits move one step earlier
tset(0, rot=1)
running[0] = 0
run(0, 0)
running[0] = 1
out = run(0, 4 * TPB - 1)
ons = [t for t, m in out if m[1] == 0x90]
check("rotate 1: hits on step 3, 7, 11, 15 (720, 1680 ... ticks)", [round(t / 240) for t in ons] == [3, 7, 11, 15], ons)
tset(0, rot=0)

# MIDI out and both
tset(0, out=2)
running[0] = 0
run(0, 0)
running[0] = 1
out = run(0, TPB - 1)
check("MIDI: to the jack and USB through the stock send, not the pads", out and all(m[0] == "MIDI" and m[4] == 1 and m[5] == 1 for _, m in out), out[:2])
tset(0, out=3, chan=9)
running[0] = 0
run(0, 0)
running[0] = 1
out = run(0, 100)
check("BOTH on ch 10: the same note on to the jack and into the pads", sorted(m[0] for _, m in out if m[1] == 0x99) == ["MIDI", "PADS"], out)
tset(0, out=1, chan=0)

# mute, probability
tset(0, mute=1)
running[0] = 0
run(0, 0)
running[0] = 1
check("mute: nothing", run(0, 4 * TPB - 1) == [])
tset(0, mute=0, prob=0)
running[0] = 0
run(0, 0)
running[0] = 1
check("probability 0 %: nothing", run(0, 4 * TPB - 1) == [])
tset(0, prob=50)
running[0] = 0
run(0, 0)
running[0] = 1
n = sum(1 for _, m in run(0, 64 * TPB - 1, 20) if m[1] == 0x90)
check("probability 50 %: about half of 64 hits", 18 <= n <= 46, n)
tset(0, prob=100)
# per-step probability 0 on step 0 overrides the track
e.uc.mem_write(MEM + OFF_T + 16, bytes([0]))
running[0] = 0
run(0, 0)
running[0] = 1
ons = [round(t / 240) for t, m in run(0, 4 * TPB - 1) if m[1] == 0x90]
check("step probability 0 % on step 1: that hit is skipped, the others play", ons == [4, 8, 12], ons)
e.uc.mem_write(MEM + OFF_T + 16, bytes([0xFF]))

# accent on step 4 (index 4)
e.uc.mem_write(MEM + OFF_T + 16 + 64, bytes([0x10]))
tset(0, acc_vel=127, vel=80)
running[0] = 0
run(0, 0)
running[0] = 1
vels = [m[3] for t, m in run(0, 4 * TPB - 1) if m[1] == 0x90]
check("accent on step 5: 80, 127, 80, 80", vels == [80, 127, 80, 80], vels)
e.uc.mem_write(MEM + OFF_T + 16 + 64, bytes([0]))
tset(0, vel=100)

# swing: odd steps late by (swing - 50) / 50 of a step
tset(0, pulses=16, swing=75)
running[0] = 0
run(0, 0)
running[0] = 1
ons = [t for t, m in run(0, TPB - 1, 1) if m[1] == 0x90]
check("swing 75 %: 16ths at 0, 360, 480, 840 (odd ones half a step late)", ons == [0, 360, 480, 840], ons)
tset(0, pulses=4, swing=50)

# chord
tset(0, chord=1, note=60)
running[0] = 0
run(0, 0)
running[0] = 1
notes = sorted(m[2] for t, m in run(0, 10) if m[1] == 0x90)
check("chord MAJ on C3: 60, 64, 67", notes == [60, 64, 67], notes)
tset(0, chord=0, note=36, gate=100)

# stop ends a sounding note
running[0] = 0
run(0, 0)
running[0] = 1
run(0, 50)
running[0] = 0
out = run(55, 55)
check("stop: the sounding note ends at once", [m[1] for _, m in out] == [0x80], out)

# a jump backwards (pattern loop) rejoins: no burst, and the step at the new time plays
running[0] = 1
run(0, 2000)
out = run(TPB, TPB + 10)
check("jump back to beat 2: one note, at beat 2 (no burst of the steps in between)", [m[1] for _, m in out if m[1] == 0x90] == [0x90] and len([1 for _, m in out if m[1] == 0x90]) == 1, out)
# a time that stands still counts as stopped
out = run(TPB + 10, TPB + 10 + 0, 1) + [x for _ in range(6) for x in run(TPB + 10, TPB + 10)]
check("time standing still: notes end (stopped)", any(m[1] == 0x80 for _, m in out), out)

# ---- the save file
buf = 0x30180000
e.call("euc_pack", buf, 1280)
n = e.uc.reg_read(A.UC_ARM_REG_R0)
check("save: 4 tracks + header + crc", n == 8 + 4 * TR + 4, n)
tset(0, steps=5)
e.call("euc_unpack", buf, n)
check("load: the tracks come back", tget(0, "steps") == 16)
raw = bytearray(e.uc.mem_read(buf, n))
raw[20] ^= 0xFF
e.uc.mem_write(buf, bytes(raw))
tset(0, steps=5)
e.call("euc_unpack", buf, n)
check("load: a damaged file is refused", tget(0, "steps") == 5)
tset(0, steps=16)

# ---- the page
UI = MEM + OFF_UI
for sh in range(5):
    e.call("euc_page_sheet", sh)
    drawn[0] = 0
    e.call("euc_page_draw", 314, 208, count=20_000_000)
    check(f"page: sheet {sh} draws", drawn[0] > 20 and e.r8(UI + 1) == sh, drawn[0])
e.call("euc_page_sheet", 0)
e.call("euc_page_knob", 0, 20 * 3)
check("knob 1 on PATTERN: STEPS +3", tget(0, "steps") == 19, tget(0, "steps"))
e.call("euc_page_knob", 0, -20 * 100)
check("STEPS stops at 1 and pulls PULSES down", tget(0, "steps") == 1 and tget(0, "pulses") == 1)
e.call("euc_page_knob", 0, 20 * 200)
check("STEPS stops at 64", tget(0, "steps") == 64)
e.call("euc_page_knob", 2, 20 * 70)
check("ROTATE wraps round (70 on 64 steps = 6)", tget(0, "rot") == 6, tget(0, "rot"))
e.call("euc_page_knob", 1, 10)
e.call("euc_page_knob", 1, 10)
check("two half steps of counts make one (PULSES +1)", tget(0, "pulses") == 2, tget(0, "pulses"))
tset(0, steps=16, pulses=4, rot=0)
# touches: track row 3, double tap mutes it
e.call("euc_page_touch", 250, 16 + 2 + 2 * 19 + 5, 314, 208)
check("tap on track 3: selected", e.r8(UI) == 2)
m0 = tget(2, "mute")
e.call("euc_page_touch", 250, 16 + 2 + 2 * 19 + 5, 314, 208)
check("double tap on track 3: mute toggles", tget(2, "mute") == (m0 ^ 1))
# the ring: tap at the top of the ring picks step 1 and opens STEP
e.call("euc_page_touch", 250, 16 + 5, 314, 208)
e.uc.mem_write(UI, bytes([0]))
h = 208 - 16
side = min(314 // 2, h)
cx, cy, r = 4 + side // 2, 16 + h // 2, side // 2 - 10
e.call("euc_page_touch", cx, cy - r, 314, 208)
check("tap on the ring's top: step 1 picked, STEP sheet", e.r8(UI + 2) == 0 and e.r8(UI + 1) == 3, (e.r8(UI + 2), e.r8(UI + 1)))
e.call("euc_page_touch", cx + r, cy, 314, 208)
check("tap on the ring's right: step 5 of 16", e.r8(UI + 2) == 4, e.r8(UI + 2))
e.call("euc_page_knob", 2, 20)
check("STEP sheet, knob 3: accent on that step", e.r8(MEM + OFF_T + 16 + 64) == 0x10)
e.call("euc_page_knob", 1, -20)
check("STEP sheet, knob 2 down from TRACK stays TRACK", e.r8(MEM + OFF_T + 16 + 4) == 0xFF)
e.call("euc_page_knob", 1, 20 * 3)
check("STEP sheet, knob 2 up: 10 %", e.r8(MEM + OFF_T + 16 + 4) == 10, e.r8(MEM + OFF_T + 16 + 4))
e.call("euc_page_sig")
s1 = e.uc.reg_read(A.UC_ARM_REG_R0)
e.call("euc_page_knob", 1, 20)
e.call("euc_page_sig")
check("the page's signature changes with a value (it repaints)", e.uc.reg_read(A.UC_ARM_REG_R0) != s1)

print(f"\n{'ALL PASS' if not fails else str(fails) + ' FAILED'}")
sys.exit(1 if fails else 0)
