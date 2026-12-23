"""Interface colours (src/color.c): a fifth Tools tab, "Col", with Hue, Saturation, Tint and Tint Hue. without this set they are not
shown and nothing recolours the stock screens. OpenSynth's rows on the Pos page get a background colour a group of four.

The Tools view has six tab buttons (messages 0x12f..0x134) and shows one for each name in the table at 0x080eee80, up to the first empty one: stock names four.
The fifth page slot (0x080eee38, 0x48 bytes) is there and empty; the two page builders refuse a page above 3, so that limit goes up by one."""
import os
import struct

from thumb import ROOT, bl, symbols, word

STOCK_END, B2_BASE = 0x080F1E78, 0x08100000
core = symbols(os.path.join(ROOT, "out", "cave.elf"))
sym = symbols(os.path.join(ROOT, "out", "color.elf"))
ORG = STOCK_END + os.path.getsize(os.path.join(ROOT, "out", "cave.bin"))
CODE = open(os.path.join(ROOT, "out", "color.bin"), "rb").read()
assert ORG + len(CODE) <= B2_BASE, "the colours do not fit behind the cave in flash bank 1"


def hook(at, was, name):
    return (at, bl(at, was), bl(at, sym[name]))


PATCHES = [
    (ORG, b"", CODE),                                               # appended behind the cave (src/color.c says why it is not in it)
    hook(0x08041A44, 0x080418C8, "color_boot"),
    hook(0x0808B338, 0x0808F7E8, "color_present"),
    hook(0x0808B380, 0x0808F7E8, "color_present"),
    hook(0x080B976E, 0x0808EA56, "color_row"),                      # a settings row's background: OpenSynth's groups
    hook(0x0808D350, core["comp_register"], "color_register"),      # comp's two hooks: its function first, then our four settings
    hook(0x08094886, core["comp_defaults"], "color_defaults"),
    (0x080EEE38, struct.pack("<4H", 0, 0, 0, 0), struct.pack("<4H", 0x1A9, 0x1AA, 0x1AB, 0x1AC)),
    (0x080EEE90, word(0x080CB060), word(sym["color_tab"])),
    (0x080996D2, bytes.fromhex("032e"), bytes.fromhex("042e")),     # cmp r6, #3 -> #4: the tab bar and the values
    (0x08098D5A, bytes.fromhex("032e"), bytes.fromhex("042e")),     # ... the knobs
]
