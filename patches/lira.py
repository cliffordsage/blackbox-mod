"""LIRA-8 on Sample pads: Fidelity "LIRA" (see src/lira_pad.c, src/lira.c). Apply with `filter` and `cave`."""
import os
import struct

from thumb import ROOT, bl, bw, symbols

sym = symbols(os.path.join(ROOT, "out", "cave.elf"))


def hook(at, stock, name):
    return (at, bl(at, stock), bl(at, sym[name]))


STOCK = open(os.path.join(ROOT, "firmware", "BLACKBOX-3.1.9.bin"), "rb").read()


def entry(at, name):
    """Replace a stock function's first four bytes with B.W to ours (a whole-function replacement)."""
    o = at - 0x08040000
    return (at, STOCK[o:o + 4], bw(at, sym[name]))


def word(at, old, name):
    """A literal word that held `old` points at our symbol instead."""
    return (at, struct.pack("<I", old), struct.pack("<I", sym[name] & ~1))


PAGES = 0x08098D40       # a cell's settings page -> list (app, cell, list, page)

RENDER = 0x08055BB8      # voice render (pad, voice, out, src): Level, ADSR, filter, mix

PATCHES = [
    # MIDI learn: the render's three calls of the incoming-message poll (0x0804495e) look at controller changes first (src/lira_pad.c lira_midi_get)
    hook(0x08044F2C, 0x080446DA, "lira_usb_rx"),    # the USB host MIDI receive callback's copy of the buffer into the stock slot ring: looked at first (counts, controller changes, notes)
    hook(0x0804CB80, 0x0804495E, "lira_midi_get"),
    hook(0x0804CC78, 0x0804495E, "lira_midi_get"),
    hook(0x0804D0DE, 0x0804495E, "lira_midi_get"),
    # the sample readers' tail calls into the voice render: LIRA's audio replaces the sample before Level / ADSR
    (0x080572BA, bw(0x080572BA, RENDER), bw(0x080572BA, sym["lira_render"])),
    (0x0805825E, bw(0x0805825E, RENDER), bw(0x0805825E, sym["lira_render"])),
    # the settings-store getter and setter: LIRA's ids on a pad store are answered from the pool (a Sample pad's store is full)
    entry(0x08093E9C, "lira_get"),
    entry(0x08093ECC, "lira_set"),
    # pad-mode list: "LIRA" as a sixth choice, and what choosing it sets
    hook(0x0808CF2E, 0x0808C0D8, "mode_register"),
    hook(0x080A0046, 0x08093ECC, "lira_mode_set"),
    # the audio task's input conversion: LIRA's Ext In reads the converted block
    hook(0x08041502, 0x0804CAA4, "lira_in_capture"),
    hook(0x0804151E, 0x0804CAA4, "lira_in_capture"),
    # every call of the page builder: a LIRA pad's pages 2, 3 and 4 list LIRA's controls
    hook(0x080A7314, PAGES, "lira_pages"),
    hook(0x080AB94A, PAGES, "lira_pages"),
    hook(0x080B8956, PAGES, "lira_pages"),
    hook(0x080BF4AE, PAGES, "lira_pages"),
    hook(0x080BF50E, PAGES, "lira_pages"),
    hook(0x080C523A, PAGES, "lira_pages"),
    # OpenSynth modulation: the pad page's tab bar (an OpenSynth pad shows the fourth tab, "Mod"), and the engine's mod route message
    hook(0x080B8844, 0x080B8724, "lira_tabs"),
    hook(0x080B8BCC, 0x080B8724, "lira_tabs"),     # (the page refresh picks the bar again)
    hook(0x0805A138, 0x08056810, "os1_route"),
    # ... and the knobs that get mod squares: the pad page's list of modulatable ids (stock: 28 at 0x080f12bc) -> mod_ids (filter.c, bank 1), 36
    word(0x080B8BF8, 0x080F12BC, "mod_ids"),       # the knob view's and the grid's squares (0x080b892c: FUN_080a8598 / FUN_080b99bc)
    word(0x080B8924, 0x080F12BC, "mod_ids"),       # the selected knob takes a mod assignment (0x080b8898)
    (0x080B896A, bytes.fromhex("1c22"), bytes.fromhex("2422")),    # movs r2, #28 -> #36
    (0x080B8980, bytes.fromhex("1c22"), bytes.fromhex("2422")),
    (0x080B88D6, bytes.fromhex("03f13801"), bytes.fromhex("03f14801")),   # add.w r1, r3, #56 -> #72 (the end of the list, bytes)
]
