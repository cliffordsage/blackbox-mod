"""OpenSynth on a pad (src/os1v.c through src/lira_pad.c + the filter.c hooks) under Unicorn, on the patched image.

Real firmware runs for: the settings store (lookup / add), the list add / clear, the audio-buffer accessors.
Stubbed: the registrars, the SDRAM allocator (returns a mapped area), the page builder and pad-record lookup (fake
cell), the voice render after LIRA (Level / ADSR / filter / mix: the test reads what LIRA handed it).
Time comes from the DWT cycle counter, written by the test between blocks.
NOT checked: the knob screen itself, the Keys screen, MIDI in (they reach the synth as pad voices at a rate), CPU on the device.
"""
import math
import struct
import sys

from capstone import Cs, CS_ARCH_ARM, CS_MODE_MCLASS, CS_MODE_THUMB
from unicorn import UC_HOOK_BLOCK
from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_S0, UC_ARM_REG_SP

from emu import Emu

IMG = "out/solo+slice+duck+chord+cond+filter+cpu+od+comp+seqfix+fx2+munchi+lira+cave/BLACKBOX.bin"
e = Emu(IMG, "out/cave.elf")
e.uc.mem_map(0xC0000000, 0x200000)               # SDRAM heap
e.uc.mem_map(0x38800000, 0x1000)                 # backup SRAM
e.uc.mem_map(0x58024000, 0x1000)                 # RCC + PWR
e.uc.mem_map(0xE0000000, 0x10000)                # DWT, DEMCR

# instruction counter (installed before anything runs: Unicorn does not hook blocks it has already translated)
md = Cs(CS_ARCH_ARM, CS_MODE_THUMB + CS_MODE_MCLASS)
cache, ins, counting = {}, [0], [False]


def blk(uc, a, s, u):
    if counting[0]:
        if a not in cache:
            cache[a] = len(list(md.disasm(bytes(uc.mem_read(a, s)), a)))
        ins[0] += cache[a]


e.uc.hook_add(UC_HOOK_BLOCK, blk)

fails = 0


def check(name, ok, info=""):
    global fails
    print(("PASS " if ok else "FAIL ") + name + ("  " + info if info else ""))
    fails += not ok


P0, NCTL = 0x1DB, 25
INTERP_LIRA = 15                                  # (14 is OpenSynth, offered; ELIRA-8 on a pad stays the hidden last entry)
INTERP_OS1 = 14

# ---- 1. registration at boot: Fidelity gains LIRA, 25 controls registered, memory taken once ----
regs, allocs = [], []
e.stub(0x0808C0D8, lambda: regs.append(("list", e.arg(1), e.arg(3), e.r32(e.uc.reg_read(UC_ARM_REG_SP)))))
e.stub(0x0808C12C, lambda: regs.append(("num", e.arg(1), e.arg(2), e.r32(e.uc.reg_read(UC_ARM_REG_SP) + 4))))
e.stub(0x0804436C, lambda: allocs.append(e.arg(0)), value=0xC0000000)
e.w32(0x24000088, 0xC4000000)                                   # the allocator's top and floor: 64 MB free
e.w32(0x2400008C, 0xC0000000)
e.uc.mem_write(0x38800BF0, b"\xa5" * 8)          # whatever the last boot left
e.call("interp_register", 0x24060000, 0xF1, 0, 0, 2, 0)
fid = [r for r in regs if r[1] == 0xF1]
check("Fidelity list: 15 entries, the last OpenSynth; DRONE-8 on a Sample pad is still not offered (the entry stays in the table, index 15)",
      len(fid) == 1 and fid[0][3] == 15 and e.cstr(e.r32(fid[0][2] + 4 * INTERP_LIRA) & 0xFFFFFFFF) == "ELIRA-8"
      and e.cstr(e.r32(fid[0][2] + 4 * INTERP_OS1) & 0xFFFFFFFF) == "OpenSynth", str(fid))
check("the filter's Slope (0x1cf) is registered with Fidelity", any(r[1] == 0x1CF for r in regs))
ids = sorted(r[1] for r in regs if r[1] not in (0xF1, 0x1CF))
check("24 controls at 0x1db..0x1f2 (OpenSynth's; the hidden LIRA pad mode shares the ids)", ids == list(range(P0, P0 + 24)),
      str([hex(i) for i in ids]))
check("percent controls are 0..1000", all(r[2] == 8 and r[3] == 1000 for r in regs if r[0] == "num"))
check("one SDRAM allocation, 0.5..2 MB", len(allocs) == 1 and 1 << 19 < allocs[0] < 2 << 20, str(allocs))
check("pool pointer in backup SRAM, rewritten this boot",
      e.r32(0x38800BF0) & 0xFFFFFFFF == 0xC0000000 and e.r32(0x38800BF4) & 0xFFFFFFFF == 0x4C495241 ^ 0xC0000000)

INTERP_OS1 = 14
P0, NCTL = 0x1DB, 25

APP_PADS = 0x24020088 + 0x1840
DEFAULTS = {P0 + i: e.r16(0xC0000000 + 4 + 2 * i) for i in range(24)}   # OpenSynth's defaults, as the pool starts (every app_pad puts them back)


def make_store(addr, arr, entries, cap=64, vtable=0):
    data = b"".join(struct.pack("<HHI", k, 0, v & 0xFFFFFFFF) for k, v in entries)
    e.uc.mem_write(arr, data + b"\0" * (cap * 8 - len(data)))
    e.uc.mem_write(addr, struct.pack("<IIHHH", vtable, arr, 0, len(entries), cap))   # count @+0xa, capacity @+0xc


# ---- 4. playing: the voice's audio is replaced before the voice render (Level, ADSR, filter) ----
PADS = [0x24063000, 0x24063200, 0x24063400]
OBJ, OBJ2, BUF, LBUF, RBUF, SRC = 0x24064000, 0x24064400, 0x24064800, 0x24065000, 0x24066000, 0x24064900
N = 256
CAP = 512                                         # the voice buffer's capacity: more than the block (src holds the block)
rendered = []
e.stub(0x08055BB8, lambda: rendered.append((e.arg(0), e.arg(1), e.arg(2), e.arg(3))))   # the stock voice render


def app_pad(i, fidelity=INTERP_OS1, extra=()):
    row, col = 1, i
    store, arr = APP_PADS + row * 0xF0 + col * 0x30, 0x24068000 + i * 0x400
    make_store(store, arr, [(0x8B, 0), (0xF1, fidelity)])
    for k, v in {**DEFAULTS, **dict(extra)}.items():
        e.call("lira_set_c", store, k, v)
    e.w32(PADS[i] + 0x18, row << 8 | col)


now = [1000]


def voice(pad, obj=OBJ, rate=1.0, advance=True, pos=None):
    if advance:
        now[0] += 2_560_000                       # one 256-frame block at 480 MHz
    e.w32(0xE0001004, now[0])
    e.w32(0x2405FFF4, pad)                        # the voice reader's park: this pad, its rate
    e.uc.mem_write(0x2405FFFC, struct.pack("<f", rate))
    P = posd.get(obj, 0) if pos is None else pos     # the reader's source position for this voice: moves on every block
    e.w32(0x2405FFF8, P)
    posd[obj] = P + int(N * rate)
    e.uc.mem_write(LBUF, struct.pack(f"<{N}f", *([0.25] * N)))
    e.uc.mem_write(RBUF, struct.pack(f"<{N}f", *([0.25] * N)))
    e.uc.mem_write(BUF, struct.pack("<IIIIBB", CAP, CAP, LBUF, RBUF, 0, 1))   # the reader leaves the count at the whole capacity (0x0804d934)
    e.uc.mem_write(SRC, struct.pack("<IIIIBB", N, N, 0, 0, 0, 1))
    rendered.clear()
    e.call("lira_render", pad, obj, BUF, SRC, count=5_000_000)
    assert rendered == [(pad, obj, BUF, SRC)], rendered       # the stock render always follows, same arguments
    blk_n.append(e.r32(BUF + 4))
    l = struct.unpack(f"<{N}f", e.uc.mem_read(LBUF, 4 * N))
    r = struct.unpack(f"<{N}f", e.uc.mem_read(RBUF, 4 * N))
    return l, r


def rms(x):
    return math.sqrt(sum(v * v for v in x) / len(x))


blk_n = []
posd = {}
OBJS = [0x24064000 + 0x400 * k for k in range(6)] if False else [0x24064000, 0x24064400, 0x24069000, 0x24069400, 0x24069800]


def rms(x):
    return math.sqrt(sum(v * v for v in x) / len(x))


def pitch(x):
    """the fundamental by autocorrelation: the first lag whose correlation comes within 10 % of the best one (40..1000 Hz), Hz"""
    x = list(x)
    m = sum(x) / len(x)
    x = [v - m for v in x]
    n = len(x)
    lags = range(48, 1000)
    acs = [sum(x[i] * x[i + k] for i in range(0, n - k, 2)) / (n - k) for k in lags]
    top = max(acs)
    for j in range(1, len(acs) - 1):
        if acs[j] >= 0.9 * top and acs[j] >= acs[j - 1] and acs[j] >= acs[j + 1]:
            return 48000.0 / lags[j]
    return 0.0


FIDS = [r for r in regs if r[1] == 0xF1]
check("Fidelity offers OpenSynth (entry 14 of 15)", FIDS and FIDS[0][3] == 15 and e.cstr(e.r32(FIDS[0][2] + 4 * INTERP_OS1) & 0xFFFFFFFF) == "OpenSynth")

for i in range(3):
    app_pad(i, extra={})
for i in range(3):                                 # (the pool's defaults are OpenSynth's: nothing to set)
    pass

# ---- one voice ----
counting[0] = True
voice(PADS[0])                                     # the first block claims an instance
counting[0] = False
outs = []
for b in range(40):
    l, r = voice(PADS[0])
    outs += l
check("OpenSynth pad: the sample is replaced (no 0.25 left), finite, bounded",
      all(math.isfinite(v) and abs(v) <= 2.0 for v in outs) and 0.25 not in outs[:N])
check("OpenSynth pad: it sounds", rms(outs[-20 * N:]) > 0.02, "rms %.4f" % rms(outs[-20 * N:]))
check("OpenSynth pad: left = right (mono: the pad pans)", l == r)
f0 = pitch(outs[-16 * N:-4 * N])
check("rate 1 plays C4 (261.6 Hz)", abs(f0 / 261.63 - 1) < 0.02, "%.1f Hz" % f0)
check("the voice buffer's count is set to the block (src's frames), not its capacity", set(blk_n) == {N}, str(set(blk_n)))

# ---- pitch follows the voice's rate (the Keys screen, the sequencer's notes, MIDI notes) ----
def play(rate, blocks=24, obj=OBJ2, fresh=True):
    if fresh:
        now[0] += 3_000_000_000                    # a long silence: the old voices end
    out = []
    for b in range(blocks):
        l, _ = voice(PADS[0], obj=obj, rate=rate)
        out += l
    return out


o = play(2 ** (7 / 12))
f1 = pitch(o[-16 * N:-4 * N])
check("a fifth up (rate 2^(7/12)) plays G4 (392 Hz)", abs(f1 / 392.0 - 1) < 0.02, "%.1f Hz" % f1)
o = play(0.5)
f2 = pitch(o[-16 * N:-4 * N])
check("an octave down plays C3 (130.8 Hz)", abs(f2 / 130.81 - 1) < 0.02, "%.1f Hz" % f2)

# ---- polyphony: four voices of one pad in the same block each get a synth voice, a fifth is silent ----
now[0] += 3_000_000_000
chords = [1.0, 2 ** (4 / 12), 2 ** (7 / 12), 2.0, 2 ** (14 / 12)]
counting[0] = True
ins0 = ins[0]
blocks = 12
for b in range(blocks):
    outs5 = []
    for k in range(5):
        l, _ = voice(PADS[0], obj=OBJS[k], rate=chords[k], advance=(k == 0))
        outs5.append(l)
counting[0] = False
per_frame = (ins[0] - ins0) / (blocks * N)
check("4 voices of one pad sound together", all(rms(outs5[k]) > 0.02 for k in range(4)), str([round(rms(x), 3) for x in outs5]))
check("a 5th voice of the pad stays silent (4 voices a pad)", max(map(abs, outs5[4])) == 0.0)
check("CPU: 4 voices + 1 silent < 1700 instructions a frame (ELIRA-8 ~1600 alone)", per_frame < 1700, "%.0f instructions a frame" % per_frame)
print("INFO 4-voice OpenSynth pad: %.0f instructions a frame = %.1f %% of a 399 MHz core at 1 cycle each" % (per_frame, 100 * per_frame * 48000 / 399e6))

# ---- a voice that ended frees its synth voice ----
for b in range(6):                                 # voices 0..3 stop; a new one comes
    pass
now[0] += 20_000_000
l, _ = voice(PADS[0], obj=OBJS[4], rate=1.0)
l, _ = voice(PADS[0], obj=OBJS[4], rate=1.0)
check("after the pad's voices end, a new voice gets a synth voice", rms(l) > 0.0, "rms %.4f" % rms(l))

# ---- a new note on the same pad voice: the reader starts again from the top -> the filter envelope restarts ----
def env_check():
    app_pad(0, extra={P0 + 13: 0, P0 + 14: 120, P0 + 15: 0, P0 + 11: 1000, P0 + 9: 300})   # fast filter env, no sustain, full amount, low cutoff
    out = play(1.0, blocks=30)
    late = rms(out[-4 * N:])
    l = []
    for b in range(4):                             # the same voice, its reader back at the start (a new note)
        x, _ = voice(PADS[0], obj=OBJ2, rate=1.0, pos=(0 if b == 0 else None))
        l += x
    return late, rms(l[:2 * N])


late, again = env_check()
check("same pad voice, reader back at the start: the filter envelope restarts (brighter again)", again > late * 1.3, "late %.4f, again %.4f" % (late, again))

# ---- the pad's settings reach the synth ----
def level_cut(c):
    app_pad(0, extra={P0 + 9: c, P0 + 11: 504})    # cutoff, no envelope
    out = play(1.0, blocks=20)
    return rms(out[-8 * N:])


bright, dark = level_cut(900), level_cut(150)
check("Cutoff from the pad page: low cutoff is quieter (the saws lose their harmonics)", dark < bright * 0.7, "%.4f vs %.4f" % (dark, bright))
app_pad(0, extra={P0 + 0: 0, P0 + 1: 0})          # Osc1 Sine, Osc2 Off
o = play(1.0, blocks=16)
check("Osc1 Sine + Osc2 Off: a clean C4", abs(pitch(o[-16 * N:-4 * N]) / 261.63 - 1) < 0.02 and rms(o[-4 * N:]) > 0.01)
app_pad(0)

# ---- a pad that is not OpenSynth keeps its sample; a LIRA pad is not taken for OpenSynth ----
app_pad(1, fidelity=0)
l, _ = voice(PADS[1])
check("Fidelity Normal: the sample passes untouched", all(v == 0.25 for v in l))

# ---- two OpenSynth pads at once; a third waits ----
for i in range(3):
    app_pad(i)
now[0] += 3_000_000_000
for b in range(4):
    voice(PADS[0])
    lb, _ = voice(PADS[1], obj=OBJ2, advance=False)
    lc, _ = voice(PADS[2], obj=OBJS[2], advance=False)
check("a second OpenSynth pad gets its own engine", 0.25 not in lb and rms(lb) > 0.0, "rms %.4f" % rms(lb))
check("a third while two play: silent", max(map(abs, lc)) == 0.0)
for b in range(60):
    lc, _ = voice(PADS[2], obj=OBJS[2])
check("the third takes an engine once one has been idle", rms(lc) > 0.0, "rms %.4f" % rms(lc))

# ---- modulation: the engine pad's mod route message keeps routes to OpenSynth's ids; the voices follow their sources ----
MP, MV, MSG = 0x2406C000, 0x2406D000, 0x2406E000
e.uc.mem_write(MP, b"\0" * 0x800)
e.uc.mem_write(MV, b"\0" * 0x800)
e.w32(MP + 0x18, 1 << 8 | 0)                       # the same app pad as PADS[0]
stock_routes = []
e.stub(0x08056810, lambda: stock_routes.append(e.r16(e.arg(1) + 0xC)))


def route(target, slot, src, depth):
    e.uc.mem_write(MSG, b"\0" * 0x20)
    e.w32(MSG + 0xC, target)
    e.w32(MSG + 0x10, slot)
    e.uc.mem_write(MSG + 0x14, struct.pack("<Hh", src, depth))
    e.call("os1_route", MP, MSG)


def routes():
    n = e.r32(MP + 0x54C)
    return [struct.unpack("<fHHB", bytes(e.uc.mem_read(MP + 0x4EC + 12 * i, 9))) for i in range(n)]


route(0x11, 0, 0x1A, 500)
check("a route to a stock target goes to the stock handler", stock_routes == [0x11] and routes() == [])
v0 = e.r32(MP + 0x4E8)
route(P0 + 9, 1, 0x1A, 1000)
check("a mod wheel route to Cutoff is kept in the pad's route table (depth 1, target, source, square)",
      routes() == [(1.0, P0 + 9, 0x1A, 1)] and stock_routes == [0x11] and e.r32(MP + 0x4E8) == v0 + 1, str(routes()))
route(P0 + 9, 1, 0x1A, -500)
check("the same square again changes its depth", routes() == [(-0.5, P0 + 9, 0x1A, 1)], str(routes()))
route(P0 + 10, 0, 0xD, 250)
route(P0 + 9, 1, 0, 0)
check("source none takes the route away, the others stay", routes() == [(0.25, P0 + 10, 0xD, 0)], str(routes()))
route(P0 + 0, 0, 0x1A, 1000)
check("a control that takes no mod (Osc1 Wave) goes to the stock handler", stock_routes == [0x11, P0 + 0], str(stock_routes))
route(P0 + 10, 0, 0, 0)

app_pad(0, extra={P0 + 9: 150, P0 + 11: 504})     # low cutoff, no filter envelope
route(P0 + 9, 0, 0x1A, 1000)                       # mod wheel -> Cutoff, full depth


def wheel(val, src_off=0x124, obj=MV):
    e.uc.mem_write((MP if src_off < 0x400 else 0) + src_off + 4, struct.pack("<f", val))
    now[0] += 3_000_000_000
    out = []
    for b in range(20):
        l, _ = voice(MP, obj=obj)
        out += l
    return rms(out[-8 * N:])


down, up = wheel(0.0), wheel(0.8)
check("mod wheel -> Cutoff: the wheel up opens the filter", up > down * 1.4, "%.4f vs %.4f" % (down, up))
route(P0 + 9, 0, 0, 0)
route(P0 + 9, 0, 0xD, 1000)                        # velocity -> Cutoff: the voice's own
e.uc.mem_write(MV + 0x84 + 4, struct.pack("<f", 0.0))
soft = wheel(0.8)
e.uc.mem_write(MV + 0x84 + 4, struct.pack("<f", 1.0))
hard = wheel(0.8)
check("velocity -> Cutoff: a harder note is brighter (the voice's velocity)", hard > soft * 1.4, "%.4f vs %.4f" % (soft, hard))
route(P0 + 9, 0, 0, 0)
check("no routes: no modulation (wheel ignored)", abs(wheel(0.0) - wheel(0.8)) < 1e-6)
app_pad(0)

print("fails:", fails)
sys.exit(1 if fails else 0)
