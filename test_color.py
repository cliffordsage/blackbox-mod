"""Interface colours (src/color.c, patches/color.py) under Unicorn: the colour maths, the DMA2D's CLUT at the moment a frame is presented, the settings' defaults
and room in the store, the stock Tools page builders with the fifth tab, and OpenSynth's coloured rows. NOT checked (hardware only): how the tab looks and the knobs feel."""
import colorsys
import os
import struct
import sys

from unicorn.arm_const import UC_ARM_REG_R0

from emu import Emu

IMG = "out/solo+comp+color+cave/BLACKBOX.bin"
e = Emu(IMG, "out/cave.elf")
STORE, ARR, HEAP = 0x24028D18, 0x24070000, 0x24060000
FG, BG, PAL = 0x52001400, 0x52001800, 0x080F1D80
ST, B2_STATE = 0x110, 0x104          # color.h COLOR_ST, b2.h B2_STATE (ITCM)
IDS = (0x1A9, 0x1AA, 0x1AB, 0x1AC)
e.uc.mem_map(0x38800000, 0x1000)
e.uc.mem_map(0x58024000, 0x1000)          # RCC / PWR (bkp_enable)
fails = 0


def check(label, cond, detail=""):
    global fails
    print(("PASS " if cond else "FAIL ") + label + (f"  [{detail}]" if not cond else ""))
    fails += not cond


u32 = lambda a: e.r32(a) & 0xFFFFFFFF
clut = lambda base=FG: [u32(base + 4 * i) for i in range(34)]
stock = [u32(PAL + 4 * i) for i in range(34)]
gclut = lambda base=FG: [u32(base + 4 * i) for i in range(34, 40)]      # OpenSynth's six groups, after stock's colours
GROUPS = [0xFF2C58A0, 0xFF186E6E, 0xFF96541A, 0xFF48742A, 0xFF963434, 0xFF6A48A4]


def store(values):
    """The global settings: some others first, then the given ones."""
    ent = [(0xBA, 800), (0xB4, 1)] + list(values)
    e.uc.mem_write(ARR, b"".join(struct.pack("<HHi", i, 0, v) for i, v in ent))
    e.w32(STORE + 4, ARR)
    e.uc.mem_write(STORE + 10, struct.pack("<HH", len(ent), 64))


def settings(hue=0, sat=1000, tint=0, thue=0):
    store(zip(IDS, (hue, sat, tint, thue)))


def cmap(c):
    e.call("color_map", c)
    return e.uc.reg_read(UC_ARM_REG_R0)


presented = []
e.stub(0x0808F7E8, lambda: presented.append((e.arg(0), e.arg(1), clut())))
e.stub(0x080418C8, lambda: [e.w32(b + 4 * i, c) for b in (FG, BG) for i, c in enumerate(stock)])


def present(layer=0):
    presented.clear()
    e.call("color_present", 0x24050000, layer)
    return presented


# ---- the hooks: stock's own code reaches ours
for site, name in ((0x08041A44, "color_boot"), (0x0808B338, "color_present"), (0x0808B380, "color_present"), (0x080B976E, "color_row")):
    h1, h2 = e.r16(site), e.r16(site + 2)
    s, j1, j2 = (h1 >> 10) & 1, (h2 >> 13) & 1, (h2 >> 11) & 1
    off = ((s << 24) | ((1 - (j1 ^ s)) << 23) | ((1 - (j2 ^ s)) << 22) | ((h1 & 0x3FF) << 12) | ((h2 & 0x7FF) << 1)) - (s << 25)
    check(f"the call at {site:#x} goes to {name}", site + 4 + off == e.sym[name] & ~1, hex(site + 4 + off))

# ---- boot, defaults, nothing in the store
e.w32(ST, 0x12345678), e.w32(ST + 4, 3)     # what the ITCM held before a restart
e.w32(STORE + 4, 0), e.w32(STORE + 8, 0)
e.call("color_boot", 0x24001FAC)
check("boot: stock's CLUT load runs, last boot's state is forgotten", clut() == stock and u32(ST) == 0xFFFFFFFF and u32(ST + 4) == 0)
p = present(1)
check("an empty store (before the settings load): the frame goes out in the stock colours, same arguments", p == [(0x24050000, 1, stock)])
check("... and the first frame has put the six group colours after them, in both CLUTs", gclut() == GROUPS and gclut(BG) == GROUPS and u32(FG + 160) == 0, list(map(hex, gclut())))
store([])
check("a store without our settings: stock colours too (not black and white)", present()[0][2] == stock)
settings()
check("the defaults are the stock colours, bit for bit", present()[0][2] == stock and [cmap(c) for c in stock] == stock)

# ---- the maths against a reference
def ref(c, hue, sat, tint, thue):
    r, g, b = ((c >> s & 255) / 255 for s in (16, 8, 0))
    h, s_, v = colorsys.rgb_to_hsv(r, g, b)
    rgb = colorsys.hsv_to_rgb((h + hue / 250) % 1, s_, v)
    y = .3 * rgb[0] + .59 * rgb[1] + .11 * rgb[2]
    rgb = [y + sat / 250 * (x - y) for x in rgb]
    t = tint / 250 * (1 - .6 * s_ * sat / 250)
    w = colorsys.hsv_to_rgb(thue / 250 % 1, 1, 1)
    return [min(max(x + t * (y * (.35 + .65 * k) - x), 0), 1) * 255 for x, k in zip(rgb, w)]


worst = 0
for hue in (0, 40, 332, 500, 832, 1000):
    for sat in (0, 400, 1000):
        for tint, th in ((0, 0), (500, 100), (1000, 332), (1000, 700), (1000, 1000)):
            settings(hue, sat, tint, th)
            for c in stock[1:]:
                m = cmap(c)
                worst = max([worst] + [abs((m >> s & 255) - x) for s, x in zip((16, 8, 0), ref(c, hue // 4, sat // 4, tint // 4, th // 4))])
                if m >> 24 != c >> 24:
                    worst = 999
check("90 settings x 33 colours match the reference (HSV turn, luma saturation, tint) within 1 of 255, alpha kept", worst <= 1.0, worst)
settings(332)
check("Hue one third round: red becomes green, greys stay", cmap(0xFFFF0000) >> 8 & 255 > 250 and cmap(0xFFFF0000) >> 16 & 255 < 5 and cmap(0xFF444444) == 0xFF444444, hex(cmap(0xFFFF0000)))
settings(0, 0)
check("Saturation 0: every colour is a grey", all(len({c >> s & 255 for s in (0, 8, 16)}) == 1 for c in map(cmap, stock)))
settings(0, 1000, 1000, 668)
w, bg = cmap(0xFFFFFFFF), cmap(0xFF141414)
check("full blue tint: white text stays readable (brighter than the screen by far)", (w & 255) > 250 and (w >> 16 & 255) > 80 and (bg & 255) <= 0x14, (hex(w), hex(bg)))
rec, play = cmap(0xFFFF0000), cmap(0xFF22BB22)
check("... and red and green are still apart", (rec >> 16 & 255) > (rec >> 8 & 255) and (play >> 8 & 255) > (play >> 16 & 255), (hex(rec), hex(play)))
settings(5000, -4, 99999, -1)
check("values out of range are held to it", cmap(0xFFFF0000) >> 24 == 255 and all(0 <= v < 2 ** 32 for v in map(cmap, stock)))

# ---- the CLUT
settings(300, 800, 600, 100)
want = [cmap(c) for c in stock]
p = present()
check("a change: both CLUTs hold all 34 mapped colours before the same frame goes out", p[0][2] == want and clut(BG) == want and want != stock)
check("... and the group colours, changed the same way", gclut() == [cmap(c) for c in GROUPS] == gclut(BG) and gclut() != GROUPS)
check("colour 0 (see-through) stays 0", want[0] == 0)
e.w32(FG + 4, 0xDEAD)
present()
check("no change: the CLUT is not written again", u32(FG + 4) == 0xDEAD)
settings(301 + 40)
e.w32(0x52001000, 1)
present()
check("DMA2D busy: hands off, the frame still goes out", u32(FG + 4) == 0xDEAD and len(presented) == 1)
e.w32(0x52001000, 0)
e.w32(B2_STATE, 5)
present()
check("the card loader is writing flash bank 2: hands off, the frame still goes out", u32(FG + 4) == 0xDEAD and len(presented) == 1)
e.w32(B2_STATE, 1)
present()
check("... and the next frame does it", u32(FG + 4 * 6) == cmap(stock[6]))
settings()
check("back to the defaults: the stock colours again", present()[0][2] == stock)
e.w32(ST + 4, 1)                              # a machine page's theme is in the CLUT
settings(500)
present()
check("a machine page shows: its colours are left alone", clut() == stock)
e.w32(ST + 4, 0)
check("the page is left: the change is taken over", present()[0][2] == [cmap(c) for c in stock])

# ---- the global settings store: stock's own set-up, with comp's additions
heap = [HEAP]


def alloc():
    a, heap[0] = heap[0], heap[0] + (e.arg(0) * max(1, e.arg(1)) + 15 & ~15)
    e.uc.reg_write(UC_ARM_REG_R0, a)


e.stub(0x0804436C, alloc)
e.stub(0x0804604A)
e.uc.mem_write(STORE, bytes(0x20))
e.call(0x0809481C, STORE)
n, cap, arr = e.r16(STORE + 10), e.r16(STORE + 12), u32(STORE + 4)
ent = {e.r16(arr + 8 * i): e.r32(arr + 8 * i + 4) for i in range(n)}
check(f"the store has room: {n} of {cap} (stock drops silently what does not fit)", n < cap, (n, cap))
check("defaults: 0 %, 100 %, 0 %, 0 %", [ent.get(i) for i in IDS] == [0, 1000, 0, 0], [ent.get(i) for i in IDS])
check("with stock's defaults loaded the colours are stock", present()[0][2] == stock)

# ---- the Tools tab, by the stock page builder
CELL, PAGE = 0x24061000, 0x24062000
e.w32(CELL, 0), e.w32(CELL + 4, 0x40)
e.w32(arr + 8 * list(ent).index(0x1A9) + 4, 250)
APP = STORE - 0x8C90


def build(k):
    e.uc.mem_write(PAGE, b"\xee" * 0x80)
    e.call(0x080996B0, APP, CELL, PAGE, k)
    return (e.uc.reg_read(UC_ARM_REG_R0), [i for i in (e.r16(PAGE + 2 + 2 * j) for j in range(8)) if i], [e.r32(PAGE + 0x14 + 4 * j) for j in range(4)],
            e.r32(PAGE + 0x44), [e.cstr(PAGE + 0x4D + 8 * j) for j in range(6)])


r = build(4)
check("page 5 builds: our four settings and their values", r[0] == 1 and r[1] == list(IDS) and r[2] == [250, 1000, 0, 0], r)
check("five tabs: Main, Rec, MIDI, Clock, Col", r[3] == 5 and r[4][:5] == ["Main", "Rec", "MIDI", "Clock", "Col"], r[3:])
check("the other four pages build as before, with the same five tabs", all(build(k)[0] == 1 and build(k)[3] == 5 and build(k)[1] for k in range(4)))
check("page 6 is still refused", build(5)[0] == 0)
added = []
e.stub(0x080A4FC2)
e.stub(0x080A5038, lambda: added.append((e.arg(1), e.arg(2))))
e.call(0x08098D40, APP, CELL, PAGE, 4)
check("the knob list of page 5 has the four", added == list(zip(IDS, (250, 1000, 0, 0))), added)

# ---- registration
regs = []


def reg():
    sp = e.uc.reg_read(__import__("unicorn").arm_const.UC_ARM_REG_SP)
    regs.append((e.arg(1), e.arg(2), e.cstr(e.arg(3)), e.r32(sp), e.r32(sp + 4), e.cstr(u32(sp + 8))))


e.stub(0x0808C12C, reg)
e.stub(0x0808C0D8)
e.w32(0x2407F000, 0), e.w32(0x2407F004, 1), e.w32(0x2407F008, 0x080CB060)
e.call("comp_register", 0x24063000, 0xB4, 4, 0x080CB060)
mine = [x for x in regs if x[0] in IDS]
check("registered as percentages, each with its own name in settings.tml", mine == [(0x1A9, 8, "Hue:", 0, 1000, "uihue"), (0x1AA, 8, "Saturation:", 0, 1000, "uisat"),
      (0x1AB, 8, "Tint:", 0, 1000, "uitint"), (0x1AC, 8, "Tint Hue:", 0, 1000, "uitinthue")], mine)
fw = open("firmware/BLACKBOX-3.1.9.bin", "rb").read()
check("... names stock does not use", not any(b"\0" + x[5].encode() + b"\0" in fw for x in mine))

# ---- the settings rows (stock's own draw, FUN_080b9710): OpenSynth's groups
ROW, CTX, CLIP = 0x24064000, 0x24065000, 0x24065100
fills = []
e.uc.mem_write(CTX, struct.pack("<BBHI", 1, 1, 0, 0x24066000))
e.uc.mem_write(CLIP, struct.pack("<4i", 0, 0, 320, 240))
e.stub(0x0808EA22, lambda: fills.append((struct.unpack("<4i", e.uc.mem_read(e.arg(0), 16)), e.arg(1) & 255, e.arg(2))))


def row(pid, selected=0, squares=0):
    """A row as the constructor leaves it (background colour 1), at 90, no children: what its draw fills."""
    e.uc.mem_write(ROW, bytes(0x328))
    e.uc.mem_write(ROW + 4, struct.pack("<4i", 0, 90, 320, 28))
    e.uc.mem_write(ROW + 0x31A, bytes([selected, squares, 1]))
    e.uc.mem_write(ROW + 0x324, struct.pack("<HBB", pid, 4, 1))
    fills.clear()
    e.call(0x080B9710, ROW, CTX, CLIP)
    return list(fills)


BAR = (0, 90, 320, 28)
check("the 24 controls: six colours, four rows each", [row(0x1DB + i) for i in range(24)] == [[(BAR, 34 + i // 4, 0x24066000)] for i in range(24)], [row(0x1DB + i) for i in range(24)])
check("every other row keeps stock's grey", all(row(i) == [(BAR, 1, 0x24066000)] for i in range(0x1F4) if not 0x1DB <= i < 0x1F3))
check("the selected row stays pink", row(0x1DB, 1) == [(BAR, 4, 0x24066000)] == row(0x1DB + 23, 1))
check("a row with mod squares still draws its three", len(row(0x1DB, 0, 1)) == 4 and [f[1] for f in fills] == [34, 2, 2, 2], fills)


def contrast(c):
    y = sum(k * ((v / 12.92) if v <= .04045 else ((v + .055) / 1.055) ** 2.4) for k, v in zip((.2126, .7152, .0722), ((c >> s & 255) / 255 for s in (16, 8, 0))))
    return 1.05 / (y + .05)


check("white text on each group colour: at least 4.5 to 1", all(contrast(c) >= 4.5 for c in GROUPS), [round(contrast(c), 1) for c in GROUPS])
check("the six differ at the display's 5 bits a channel, from each other and from the grey", len({tuple(c >> s + 3 & 31 for s in (16, 8, 0)) for c in GROUPS + [stock[1]]}) == 7)
print(f"\n{fails} failure(s)")
sys.exit(1 if fails else 0)
