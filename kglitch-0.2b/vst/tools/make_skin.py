#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""K-GLITCH for MPC: the touch UI (Plugin Skins/TUI.json, Q-Links.json and their pictures), drawn as a hardware machine
(a brushed plate, machined knobs in LED rings, values in LCD windows, rubber keys and pads, displays under glass).

    vst/tools/make_skin.py --params vst/build/params.json --out ".../Plugin Skins"

params.json is the SDK host simulator's dump of the plugin (each parameter's index, name, kind and choices): the pages
below name parameters as the plugin names them, so a renamed or moved parameter fails here, not on the MPC.
The format is the MPC's scripted UI (vst/sdk docs: ui-reference): four menus on the function keys, each pressed again
for its next page; the 16 Q-Links follow the page shown, each one next to the control it turns (or, on a grid, on its
cells). Pillow draws the pictures (knob film strips, panels, pads and cells, the header); the MPC draws the text in its
own fonts.
"""
import argparse
import json
import math
import sys
from pathlib import Path

from PIL import Image, ImageChops, ImageDraw

HERE = Path(__file__).resolve().parent
LOGO = HERE.parent.parent / "art" / "k_glitch_title.png"

# RIBBON (app/ui/common.c, the loader's colours): a near-black slate ground, amber for what you set, cyan for what plays
BG = (11, 14, 19)
PANEL = (19, 25, 33)
PANEL_TOP = (27, 34, 44)
PANEL_HI = (30, 38, 50)
EDGE = (36, 46, 60)
EDGE_HI = (58, 70, 88)
AMBER = (255, 146, 58)
AMBER_HI = (255, 196, 128)
CYAN = (92, 222, 255)
DIM = (40, 50, 64)
VIOLET = (196, 128, 255)
WAVE_A = (96, 200, 255)                 # the wave's slices, one after the other
WAVE_B = (58, 132, 222)
TEXT = "ffe8eef5"
MUTED = "ff7c8a9c"
FAINT = "ff4e5b6c"
DARK_T = "ff15100b"
AMB_T = "ffff923a"
CYA_T = "ff5cdeff"


def argb(c, a=255):
    return "%02x%02x%02x%02x" % (a, c[0], c[1], c[2])


# ------------------------------------------------------------------------------------------------ the pages --
# A page: (function key, page, sub-page, controls by COLUMN (each a Q-Link group of four), extra panels).
# A control: "Name" (a knob: the kind follows the parameter), or (name, widget): knob, bi (centre-zero knob), menu
# (knob whose double tap lists the choices), toggle, button (momentary), step (a SEQ pad); None: empty.
BI = {"Snare S.Tune", "Hat S.Tune", "Clap S.Tune", "Pitch", "Key Pitch", "Freeze Pitch", "Roll Decay", "DJ Filter", "Drum Filter", "Master"}
BUTTONS = {"Clear Lane", "Undo Lane", "Random Lane", "Ord Random", "Ord Undo", "Ord Clear", "Export MIDI", "Export Slices",
           "Split", "Merge", "Snap To Hit", "Auto Chop", "Cut Undo", "Resample", "Capture"}
BI |= {"Pad Pitch"}
# the player's own sounds: their names are the files found when the plugin loads, so no fixed list on the skin (the MPC
# shows the plugin's own text; the knob runs through the 17 places)
USER = {"User Break", "Snare Smp", "Hat Smp", "Clap Smp"}

PAGES = []
# the modules' colours; the slots' rows on a page of modules (under each module's title)
GREEN, RED, GREY = (120, 230, 150), (255, 84, 84), (150, 160, 176)
MOD_ROWS = [(84, 107), (212, 107), (340, 107), (468, 107)]
MOD_Y = 44
ER = [(0, 0), (288, 100), (393, 100), (498, 100)]   # (the slice editor's rows: top, height; SLOT_HE below)
# the order's choices (the plugin's: "--" the loop's own slice, REST, a slice, a slice backwards)
ORD_CHOICES = ["--", "REST"] + [str(k) for k in range(1, 33)] + ["%d REV" % k for k in range(1, 33)]
# what the plugin writes for CHOP's display, never a control
DISPLAY = ["Loop Info", "Play Pos", "Play Slice", "Play Step", "Bar Step", "Slice Count", "Held Slice"] + \
          ["Wave %d" % c for c in range(1, 65)] + ["Browse Path", "Browse Info", "Browse Page", "Browse Hi"] + \
          ["Browse %d" % r for r in range(1, 11)] + ["Browse Kind %d" % r for r in range(1, 11)] + \
          ["Zoom %d" % c for c in range(1, 97)] + ["Zoom Start", "Zoom End", "Zoom Pos", "Cut Info", "Rec Info", "Cap Info", "Meter L", "Meter R", "Meter GR"]
WAVE_COLS, WAVE_LV = 64, 14
# the wave's colours (the plugin's): the loop's own six, by where a column's energy lies (lows red, mids green, highs
# blue, as the FM-1's RGB strip), then the slice playing (white) and the slice edited (amber)
HUES = [(255, 74, 64), (255, 196, 60), (84, 232, 118), (72, 222, 255), (92, 124, 255), (226, 96, 255)]
# the slice editor's controls (a slice touched on the wave): its effect (amber), how its pad plays it (cyan)
SLICE_FX_ROW = [("Slice FX", "menu e"), ("FX Amount", "knob e"), ("FX Tone", "knob e"), ("Slice Level", "knob e")]
SLICE_FLT_ROW = [("Slice Filter", "menu e vi"), ("Slice Cutoff", "knob e vi"), ("Slice Res", "knob e vi"),
                 ("Slice Preset", "menu e")]
SLICE_PAD_ROW = [("Pad Length", "menu e cy"), ("Pad Pitch", "bi e cy"), ("Pad Mode", "menu e cy"), ("Pad Decay", "knob e cy")]


def page(fk, name, sub, cols, extra=None, qdir="Column", slots_when=None, rows=None, qlinks=None, groups=None):
    """slots_when: "open", the page's slots shown only while the slice editor is open; rows: the slots' tops and height
    by row (the slice editor's are lower and shorter); qlinks: Q-Link number -> parameter, for the Q-Links turning a
    page's pictures (a grid's cells) rather than a slot; groups: by column, the module it is (its title and colour, and
    how tall, rows: 4 the whole column), or None: the slots drawn lower, under each module's title"""
    PAGES.append(dict(fk=fk, name=name, sub=sub, cols=cols, extra=extra or [], qdir=qdir, slots_when=slots_when,
                      rows=rows or (MOD_ROWS if groups else None), qlinks=qlinks or {}, groups=groups))


def qgrid(fmt, first=1):
    """the 16 Q-Links on 16 numbered parameters, as the pads lie: 1-4 the top row (Q13-16) down to 13-16 (Q1-4)"""
    return {13 + i % 4 - 4 * (i // 4): fmt % (i + first) for i in range(16)}


def qpads(fmt):
    """the 16 Q-Links on the 16 pads of a bank: Q1 = pad 1 (bottom left), as the MPC lays both out"""
    return {i + 1: fmt % (i + 1) for i in range(16)}


# Four menus, each a job (F1 CHOP the loop and its slices, F2 SEQ the steps, glitches and effects, F3 SOUND the kick and
# the drums, F4 BREAK the generator); the same F key again: its next page.
# CHOP › LOOP: the wave and, under it, the slice editor always there: a slice touched on the wave, or its pad held, is
# edited on the Q-Links: its effect (Q9-12), its filter (Q5-8), how its pad plays it (Q1-4: repeat, pitch, mode, decay)
page(0, "CHOP", "LOOP", [[None, SLICE_FX_ROW[c], SLICE_FLT_ROW[c], SLICE_PAD_ROW[c]] for c in range(4)],
     extra=["loopview", "editsheet", "editbar", "edithint"], slots_when="open", rows=ER)
# EDIT: the chop editor. The whole loop on a strip (a touch picks a slice), the slice edited seen close up under it, its
# start and end on Q5-Q6 (or a touch on the zoom: the marker nearest moves), ZOOM on Q8; SPLIT, MERGE, SNAP TO HIT, AUTO
# CHOP; how the loop is cut on Q1-Q4 (CHOP MODE, SLICES, CHOP SENS: how many hits, ZERO SNAP)
page(0, "CHOP", "EDIT", [[None, None, "Edit Slice", "Chop Mode"], [None, None, "Slice Start", "Slices"],
                         [None, None, "Slice End", "Chop Sens"], [None, None, "Zoom", "Zero Snap"]], extra=["chopedit"])
# SAMPLE: the drives' folders and .wav files; a touch selects, a touch again opens or loads (as a break or a drum's one-shot)
page(0, "CHOP", "SAMPLE", [[None] * 4, [None] * 4, [None] * 4, ["Browse", "Load To", "Auto Hear", "User Break"]],
     extra=["browser"])
# ORDER: the 32 steps of the order as cells (a touch: the list; the step playing lit); Q-Links on steps 1-16
page(0, "CHOP", "ORDER", [[None, None, "Order On", "Ord Random"], [None, None, "Chop REC", "Ord Undo"],
                          [None, None, "Loop Play", "Ord Clear"], [None, None, "Key Snap", "Export MIDI"]],
     extra=["ordergrid"], qlinks=qgrid("Ord %d"))
# PADS: banks B and C as the MPC's pads, each with its slice's effect (a touch: the list); the pad playing lit, the one
# held cyan; Q-Links on bank B
page(0, "CHOP", "PADS", [[None] * 4] * 4, extra=["padgrid"], qlinks=qpads("FX B%02d"))
# REPEAT: banks B and C as the MPC's pads, each with how it repeats its slice while held (as the FM-1's white keys): its
# LENGTH (1/8 BEAT .. 1 BAR, or in slices) and its MODE (LOOP, PING-PONG, REVERSE, ONE SHOT); a touch: the list. Q-Links on
# bank B's lengths
page(0, "CHOP", "REPEAT", [[None] * 4] * 4, extra=["repgrid"], qlinks=qpads("Len B%02d"))
page(0, "CHOP", "SETUP", [["User Break", "Break Lvl", "Pitch", "Loop Play"], ["Chop Mode", "Slices", "Chop Sens", "Key Snap"],
                          ["Order On", "Chop REC", "Velocity", "Drum Seq"], ["Status", "Master", "Export MIDI", "Export Slices"]],
     groups=[("THE LOOP", AMBER), ("HOW IT IS CUT", CYAN), ("HOW IT PLAYS", VIOLET), ("OUT", RED)])
# SEQ › SEQ: the sequencer seen whole: the kick, snare, hat and clap's 16 steps (a touch sets a step), the glitch lane
# (a touch: the list; the Q-Links turn its 16 steps), each glitch step's condition and chance; the step playing lit
page(1, "SEQ", "SEQ", [[None, None, None, "Drum Seq"], [None, None, None, "Glitch Lane"], [None, None, None, "Glitch REC"],
                       [None, None, None, "Glitch Bank"]], extra=["seqgrid"], qlinks=qgrid("Step %d"))
page(1, "SEQ", "GLITCH", [["Glitch Bank", "Glitch Amt", "Density", "Glitch Lane"],
                          ["Glitch REC", "Clear Lane", "Undo Lane", "Random Lane"], [None] * 4, [None] * 4],
     extra=["bankpads"], groups=[("GLITCHES", VIOLET), ("THE LANE", CYAN), None, None])
# FX: the chain's four slots side by side: each one's effect, on / off and mix in the chain above (Q13-16 its type), its
# A, B, C below
page(1, "SEQ", "FX", [[None] + ["FX%d %s" % (k, x) for x in "ABC"] for k in range(1, 5)], extra=["fxchain"],
     qlinks={13 + k: "FX%d Type" % (k + 1) for k in range(4)})
page(1, "SEQ", "DUB", [["Dub Time", "Dub Fdbk", "Dub Tone", "Dub Mix"], ["DJ Filter", "Filter Res", "Filter Speed", "FX Wet"],
                       [None] * 4, [None] * 4], extra=["dubhelp"], groups=[("DUB ECHO", CYAN), ("FILTER", AMBER), None, None])
page(2, "SOUND", "KICK", [["Kick Preset", "Kick Vol", "Intensity", "Click Level"], ["Sub Level", "Sub Pitch", "Sub Decay", "Sub Tone"],
                          ["Punch Level", "Punch Pitch", "Punch Decay", "Duck"], ["Terror", "Terror 2", "Grit Level", "Drum Filter"]],
     groups=[("KICK", AMBER), ("SUB", VIOLET), ("PUNCH", CYAN), ("DIRT + FILTER", RED)])
page(2, "SOUND", "DRUMS", [["Snare Preset", "Snare Level", "Snare Tune", "Snare Decay"],
                           ["Hat Preset", "Hat Level", "Hat Tune", "Hat Decay"],
                           ["Clap Preset", "Clap Level", "Clap Tune", "Clap Decay"], ["Snare Tone", "Hat Tone", "Clap Tone", "Drums Vol"]],
     groups=[("SNARE", AMBER), ("HAT", CYAN), ("CLAP", VIOLET), ("TONE + BUS", GREEN)])
# MIX: the levels, the kick's duck, the drums' bus, and the output: its meters (left, right, the limiter at work) and MASTER
page(2, "SOUND", "MIX", [["Break Lvl", "Kick Vol", "Drums Vol", "FX Wet"], ["Duck", "Duck Rel", "Drum Seq", "Status"],
                         ["Drums Path", "Drum Filter", "Drum Flt", None], [None, None, None, "Master"]], extra=["meters"],
     groups=[("LEVELS", AMBER), ("DUCK", CYAN), ("DRUM BUS", GREEN), ("OUTPUT", RED)])
# REC: CAPTURE, 1, 2 or 4 bars of what K-GLITCH plays from the next bar line, made the loop (its slices on the pads) and a
# .wav for the MPC
page(2, "SOUND", "REC", [[None] * 4, [None] * 4, [None] * 4, ["Capture Len", "Capture To", None, None]],
     extra=["capture", "resample"], groups=[None, None, None, ("CAPTURE", AMBER, 2)])
page(3, "BREAK", "PLAY", [["Break", "Sound", "Pitch", "Pitch Mode"], ["Gate", "Swing", "Key Snap", "Half Time"],
                          ["Glitch Bank", "Glitch Amt", "Density", "Glitch Lane"], ["DJ Filter", "FX Wet", "Break Lvl", "Master"]],
     groups=[("THE BREAK", AMBER), ("GROOVE", CYAN), ("GLITCHES", VIOLET), ("OUT", RED)])
page(3, "BREAK", "GEN", [["Complexity", "Anchor", "Rolls", "Fills"], ["Chaos", "Math", "Chaos Rolls", "Chaos Seed"],
                         ["Key Length", "Key Pitch", "Key Mode", "Key Decay"], ["Break", "Phrase", "Half Time", "Key Snap"]],
     groups=[("GENERATOR", AMBER), ("CHAOS", RED), ("HELD PADS", CYAN), ("THE BREAK", GREY)])
page(3, "BREAK", "PERFORM", [["Roll 1 Rate", "Roll 2 Rate", "Roll 3 Rate", "Roll Level"],
                             ["Roll Decay", "Rev Speed", "Half Speed", "Random Amt"],
                             ["Freeze Len", "Freeze Pitch", "Rnd Pitch", None], ["Gate Rate", "Gate Len", "Vinyl Stop", "Vinyl Spin"]],
     groups=[("ROLLS", AMBER), ("MOTION", CYAN), ("FREEZE", VIOLET), ("GATE + VINYL", GREEN)])
page(3, "BREAK", "USER", [["User Break", "Break", "Pitch", "Break Lvl"], ["Snare Smp", "Snare S.Tune", "Snare S.Fade", "Drums Vol"],
                          ["Hat Smp", "Hat S.Tune", "Hat S.Fade", None], ["Clap Smp", "Clap S.Tune", "Clap S.Fade", None]],
     extra=["userhelp"], groups=[("YOUR BREAK", AMBER), ("YOUR SNARE", CYAN), ("YOUR HAT", VIOLET, 3), ("YOUR CLAP", GREEN, 3)])

# the glitches' colours in the sequencer, by bank (CHOP, DESTROY, BEAT); the order's (a slice of bank B, of C, reversed)
GLITCH_COLS = [AMBER, (255, 84, 84), CYAN]
SEQ_LANES = [("KICK", "K", AMBER), ("SNARE", "S", CYAN), ("HAT", "H", (120, 230, 150)), ("CLAP", "C", VIOLET)]
# what each FX slot's A, B, C and MIX do, by effect (brk_fx.h): FX TYPE's order
FX_ABC = [("PICK AN EFFECT", "", "", "MIX"), ("CUTOFF", "RESONANCE", "LO / BAND / HI", "MIX"), ("BITS", "RATE", "DRIVE", "MIX"),
          ("GAIN", "TONE", "LEVEL", "MIX"), ("AMOUNT", "ATTACK", "RELEASE", "MIX"), ("RATE", "DEPTH", "FEEDBACK", "MIX"),
          ("FREQUENCY", "SPREAD", "", "MIX"), ("RATE (TEMPO)", "DEPTH", "PAN", "MIX"), ("SIZE", "TONE", "PRE-DELAY", "LEVEL"),
          ("TIME (TEMPO)", "FEEDBACK", "TONE", "SEND"), ("LOW", "MID", "HIGH", "MID FREQ"), ("DRIVE", "WARMTH", "WOW", "MIX"),
          ("LOW", "MID", "HIGH", "PARALLEL"), ("DRIVE", "KNEE", "CEILING", "MIX")]
PAD_NOTES = [  # bank, what it does
    ("A", "PADS · KICK SN HAT CLAP · KILL"), ("B", "SLICES 1-16"), ("C", "SLICES 17-32"),
    ("D", "D01: THE LOOP WHILE HELD (LOOP PLAY: D01 GATE)"), ("E", "GLITCH (THE BANK'S 16)")]


# ------------------------------------------------------------------------------------------------ JSON --
class O(list):
    """an object written in order, duplicate keys allowed (the overlays' two "version" keys)"""


def o(*pairs):
    return O(pairs)


def dump(v, ind=0):
    sp = " " * ind
    if isinstance(v, O):
        if not v:
            return "{}"
        return "{\n" + ",\n".join(sp + " " + json.dumps(k) + ": " + dump(x, ind + 1) for k, x in v) + "\n" + sp + "}"
    if isinstance(v, list):
        if not v:
            return "[]"
        if all(not isinstance(x, (list, O)) for x in v):
            return "[" + ", ".join(json.dumps(x) for x in v) + "]"
        return "[\n" + ",\n".join(sp + " " + dump(x, ind + 1) for x in v) + "\n" + sp + "]"
    return json.dumps(v)


def bg(colour="0", image=""):
    return o(("version", 1), ("focussed", o(("version", 1), ("colour", colour), ("image", image))),
             ("unfocussed", o(("version", 1), ("colour", colour), ("image", image))))


def ctype(e):
    """an entry's component type"""
    return dict(dict(e)["componentData"])["type"]


def comp(actions, children, colour="0", image="", ignore=False):
    # (every entry takes the touches in its bounds, the later on top: the focus ring, drawn only when focused, first,
    # under the rest, as the SDK's own components)
    children = [c for c in children if ctype(c) == "Focus"] + [c for c in children if ctype(c) != "Focus"]
    return o(("version", 2), ("actions", actions), ("backgroundData", bg(colour, image)), ("ignoreMousePresses", ignore),
             ("disableCoarseDataWheel", False), ("componentsData", children))


def action(on, handler, handle, extra=""):
    return o(("version", 1), ("onAction", on), ("handler", handler), ("handleName", handle), ("additionalData", extra))


def bounds(rect, focus="No", show="Show", when="Always", inval=None):
    b = [("version", 2 if inval else 1), ("acceptsHWFocus", focus), ("showWhenDataModelInvalid", show),
         ("whenVisible", when), ("boundsType", "Absolute"), ("bounds", rect)]
    if inval:
        b.append(("additionalInvalidatingHandles", inval))
    return O(b)


def entry(name, typ, data, rect, remap=None, focus="No", show="Show", when="Always", inval=None):
    return o(("version", 2), ("componentData", o(("version", 1), ("name", name), ("type", typ), ("data", data))),
             ("handle remapping", o(("version", 1), ("map", [o(("key", k), ("value", v)) for k, v in (remap or [])]))),
             ("bounds", bounds(rect, focus, show, when, inval)))


def style(height, colour, just="left verticallyCentred", weight="SemiBold", case="Upper Case", font="Titillium Web"):
    return o(("version", 1), ("font", o(("version", 1), ("name", font), ("style", weight), ("height", float(height)))),
             ("colour", colour), ("justification", just), ("case", case))


def label(kind, st, handle="Data", text=None):
    d = [("version", 1), ("textStyle", st), ("type", kind), ("handleName", handle)]
    if text is not None:
        d.append(("text", text))
    return O(d)


def image(path):
    return o(("version", 2), ("imageType", "Regular"), ("colour", "0"), ("image", path))


def text_entry(name, text, rect, height=22, colour=MUTED, just="left verticallyCentred", weight="SemiBold", inval=None):
    # (a Label draws nothing while its handle is invalid, a "Text" one too: bound to Parameter 0, which always exists)
    return entry(name, "Label", label("Text", style(height, colour, just, weight), "Data", text), rect,
                 [("Data", "Parameter 0")], show="Show", inval=inval)


FOCUS = o(("version", 1), ("backgroundColour", "14ffffff"), ("outlineColour", argb(CYAN)), ("backgroundInset", 3.0),
          ("outlineThickness", 2.0))
FL = [action("Focus Lost", "Focus Lost", "Focus Lost")]


def overlay_knob(polarity):
    data = O([("version", 2), ("version", 1), ("actions", FL), ("overlayType", "Knob With Header"),
              ("scaleType", "Linear"), ("polarityType", polarity), ("showMinusSign", True), ("handleName", "Data")])
    return comp([], [entry("overlay", "KnobOverlay", data, "0 0 1280 800", focus="Yes")], ignore=True)


def overlay_menu():
    data = O([("version", 1), ("version", 1), ("actions", FL), ("withNumbers", False), ("handleName", "Data")])
    return comp([], [entry("overlay", "MenuOverlay", data, "0 0 1280 800", focus="Yes")], ignore=True)


SLOT_W, SLOT_H = 278, 107
GX = [23, 343, 663, 983]
GY = [45, 196, 346, 497]
SLOT_HE = ER[1][1]                       # the slice editor's slots: three rows under the wave
ACCENTS = {"": AMBER, "cy": CYAN, "vi": VIOLET}
MOD_ACC = {"cy": CYAN, "vi": VIOLET, "gr": GREEN, "rd": RED, "gy": GREY}   # (a module's knobs: its colour)


def slot_component(kind, accent="", h=SLOT_H, text=None):
    """the reusable slots: knob, bi, menu (film-strip knob + name + value), toggle, button, step; accent "cy" / "vi":
    the cyan / violet ones (the slice editor's pad and filter rows); h: the slice editor's shorter ones"""
    SLOT_H = h
    ky = (h - 84) // 2
    slot_img = "kg_slot%s%s.png" % ("_e" if h != 107 else "", "_" + accent if accent else "")
    tap = [action("Mouse Down", "Q-Link", "Data")]
    if kind in ("toggle", "button", "step"):
        # (the switch is pictures, on or off as the value is, its words over them, then an invisible button over the
        # whole slot that takes every touch: SDK 1.2's pattern; ENTER flips it too)
        tap = [action("Mouse Down", "Q-Link", "Data"), action("Enter Pressed", "Toggle Switch", "Data")]
    ov = {"knob": "kg knob overlay", "bi": "kg knob overlay bi", "menu": "kg menu overlay"}.get(kind)
    if ov:
        tap += [action("Double Click", "Show Overlay", "Data", ov), action("Enter Pressed", "Show Overlay", "Data", ov)]
    ch = []
    # (on the plate: the name silkscreened by its LED, the value in its window)
    name = entry("name", "Label", label("Name", style(17, SILK, weight="Bold")), "122 %d 152 26" % (ky + 2))
    value = entry("value", "Label", label("Value", style(26 if kind != "menu" else 22, LCD_T, "horizontallyCentred verticallyCentred",
                                                        "Bold", case="Original")), "104 %d 166 46" % (ky + 33))
    if kind in ("knob", "bi", "menu"):
        strip = {"knob": "kg_knob_amb.png", "bi": "kg_knob_bi.png", "menu": "kg_knob_menu.png"}[kind]
        if accent and kind != "bi":
            strip = "kg_knob_%s.png" % accent
        ch.append(entry("panel", "Image", image(slot_img), "0 0 %d %d" % (SLOT_W, SLOT_H)))
        ch.append(entry("knob", "Knob", o(("version", 2), ("knobType", "FilmStrip"), ("filmStrip", strip), ("numFrames", 127),
                                         ("invert", False), ("handleName", "Data")), "10 %d 84 84" % ky))
        ch += [name, value]
    elif kind == "toggle":
        ch.append(entry("panel", "Image", image(slot_img), "0 0 %d %d" % (SLOT_W, SLOT_H)))
        ch.append(entry("off", "Image", image("kg_toggle_off.png"), "10 %d 84 84" % ky, inval=["IndexedEnabling/0/2/Data"]))
        ch.append(entry("on", "Image", image("kg_toggle_on.png"), "10 %d 84 84" % ky, inval=["IndexedEnabling/1/2/Data"]))
        ch += [name, value]
    elif kind == "button":                  # (its words in its picture: one definition a button)
        img = stamp("kg_btn_off.png", text or "", 18, LIGHT)
        ch.append(entry("button", "Image", image(img), "14 %d 250 58" % ((h - 58) // 2)))
    elif kind == "step":
        ch.append(entry("off", "Image", image("kg_step_off.png"), "4 4 270 99", inval=["IndexedEnabling/0/2/Data"]))
        ch.append(entry("on", "Image", image("kg_step_on.png"), "4 4 270 99", inval=["IndexedEnabling/1/2/Data"]))
        ch.append(entry("name", "Label", label("Name", style(24, TEXT, "horizontallyCentred verticallyCentred", "Bold")),
                        "4 4 270 99"))
    if kind in ("toggle", "button", "step"):
        ch.append(hit("tap", "Data", "0 0 %d %d" % (SLOT_W, SLOT_H)))
    ch.append(entry("focus", "Focus", FOCUS, "0 0 %d %d" % (SLOT_W, SLOT_H), when="WhenFocussed"))
    return comp(tap, ch)


HITS = set()   # the invisible buttons' sizes: a transparent picture each, exactly that size
MODS = {}      # the modules' cards: colour and height


def hit(name, handle, rect, bid=1, n=1, inval=None):
    """an invisible button (a transparent picture of its own size): placed last, over pictures and words, it takes
    the touches for them all"""
    w, h = (int(v) for v in rect.split()[2:])
    HITS.add((w, h))
    img = "kg_hit_%dx%d.png" % (w, h)
    return entry(name, "Button", o(("version", 2), ("onImage", img), ("offImage", img), ("buttonId", bid),
                                   ("numButtonsInGroup", n), ("handleName", handle), ("gestureBehaviour", "Instant")),
                 rect, inval=inval)


# ------------------------------------------------------------------------------------------------ pictures --
SS = 3  # supersampling


def rr(d, box, r, fill=None, outline=None, width=1):
    d.rounded_rectangle(box, r, fill=fill, outline=outline, width=width)


def down(im, size):
    return im.resize(size, Image.LANCZOS)


def mix(a, b, t):
    return tuple(int(round(a[i] + (b[i] - a[i]) * t)) for i in range(3))


def vgrad(w, h, top, bottom, alpha=255):
    """a vertical gradient, top colour to bottom colour"""
    im = Image.new("RGBA", (w, h))
    d = ImageDraw.Draw(im)
    for y in range(h):
        d.line([0, y, w, y], fill=mix(top, bottom, y / max(1, h - 1)) + (alpha,))
    return im


def card(w, h, r, top, bottom, edge, edge_w=1, s=SS):
    """a rounded card: a soft vertical gradient, a hairline edge, a lighter top edge"""
    W, H = w * s, h * s
    mask = Image.new("L", (W, H), 0)
    rr(ImageDraw.Draw(mask), [0, 0, W - 1, H - 1], r * s, fill=255)
    im = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    im.paste(vgrad(W, H, top, bottom), (0, 0), mask)
    d = ImageDraw.Draw(im)
    rr(d, [0, 0, W - 1, H - 1], r * s, outline=edge + (255,), width=edge_w * s)
    d.arc([edge_w * s, edge_w * s, 2 * r * s, 2 * r * s], 180, 270, fill=mix(edge, (255, 255, 255), 0.12) + (255,), width=s)
    d.line([r * s, edge_w * s, W - r * s, edge_w * s], fill=mix(edge, (255, 255, 255), 0.12) + (255,), width=s)
    d.arc([W - 2 * r * s, edge_w * s, W - edge_w * s, 2 * r * s], 270, 360, fill=mix(edge, (255, 255, 255), 0.12) + (255,),
          width=s)
    return im


# ---------------------------------------------------------------------------- the machine's materials --
# a brushed, anodized faceplate; machined knobs in LED rings; silkscreened names; values in small LCD windows; rubber
# keys and pads lit from behind; the displays under glass
FACE_TOP, FACE_BOT = (42, 45, 51), (25, 27, 31)
GROOVE_D, GROOVE_L = (11, 12, 15), (62, 66, 73)
SILK = "ffc6ccd5"                       # the silkscreen
LCD_T = "ffffc98a"                      # a value in its window


def brushed(w, h, top, bottom, seed=7, amt=4.0):
    """brushed metal: each row a shade of its own, a few longer strokes over it"""
    import random
    rnd = random.Random(seed)
    im = Image.new("RGBA", (w, h))
    d = ImageDraw.Draw(im)
    v = 0.0
    for y in range(h):
        v = v * 0.55 + rnd.uniform(-1.0, 1.0) * amt * 0.45
        c = mix(top, bottom, y / max(1, h - 1))
        d.line([0, y, w, y], fill=tuple(max(0, min(255, int(round(ch + v)))) for ch in c) + (255,))
    ov = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    od = ImageDraw.Draw(ov)
    for _ in range(h // 5):
        y, x0 = rnd.randrange(h), rnd.randrange(-w // 4, w)
        ln = rnd.randrange(w // 10, w // 2)
        od.line([x0, y, x0 + ln, y], fill=((255, 255, 255) if rnd.random() < 0.6 else (0, 0, 0)) + (rnd.randrange(5, 13),))
    im.alpha_composite(ov)
    return im


def groove(d, box, r, s=1):
    """a line cut in the plate: its shadow, the light on its lower lip"""
    x0, y0, x1, y1 = box
    rr(d, [x0 + s, y0 + s, x1 + s, y1 + s], r, outline=GROOVE_L + (150,), width=s)
    rr(d, [x0, y0, x1, y1], r, outline=GROOVE_D + (255,), width=s)


def screw(d, cx, cy, r, s=1):
    d.ellipse([cx - r - s, cy - r, cx + r + s, cy + r + 2 * s], fill=(6, 7, 9, 200))
    d.ellipse([cx - r, cy - r, cx + r, cy + r], fill=(92, 97, 106, 255), outline=(30, 32, 36, 255), width=s)
    d.ellipse([cx - r * 0.7, cy - r * 0.8, cx + r * 0.7, cy + r * 0.2], fill=(126, 131, 140, 255))
    k = r * 0.62
    d.line([cx - k, cy + k * 0.35, cx + k, cy - k * 0.35], fill=(34, 36, 40, 255), width=max(1, int(1.6 * s)))


def face_png(path):
    """the page's ground: the plate, cut between the Q-Link columns as a rack's modules"""
    w, h = 1280, 628
    im = brushed(w, h, FACE_TOP, FACE_BOT)
    d = ImageDraw.Draw(im)
    for x in (322, 642, 962):
        d.line([x, 50, x, 598], fill=GROOVE_D + (255,))
        d.line([x + 1, 50, x + 1, 598], fill=GROOVE_L + (120,))
    im.save(path, optimize=True)


def glass(w, h, r=12, s=2):
    """a display under glass, sunk in the plate: the recess, its lit lower lip, the screen, a soft glare"""
    W, H = w * s, h * s
    im = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    rr(d, [0, s, W - 1, H - 1], r * s, fill=GROOVE_L + (255,))
    rr(d, [0, 0, W - 1, H - 1 - s], r * s, fill=(7, 8, 10, 255))
    b = 3 * s
    mask = Image.new("L", (W, H), 0)
    rr(ImageDraw.Draw(mask), [b, b, W - 1 - b, H - 1 - b], max(1, (r - 2) * s), fill=255)
    im.paste(vgrad(W, H, (13, 18, 24), (6, 8, 11)), (0, 0), mask)
    ov = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    od = ImageDraw.Draw(ov)
    od.polygon([(b, b), (W * 0.62, b), (W * 0.40, H * 0.55), (b, H * 0.55)], fill=(255, 255, 255, 7))
    od.line([b + r * s, b + s, W - b - r * s, b + s], fill=(0, 0, 0, 140), width=2 * s)
    ov.putalpha(ImageChops.multiply(ov.getchannel("A"), mask))
    im.alpha_composite(ov)
    return down(im, (w, h))


def knob_strip(path, col, bipolar=False, frames=127, size=84):
    """a machined knob (knurled skirt, spun top, its pointer) in a ring of 27 LEDs"""
    s = size * SS
    c = s / 2
    a0, a1 = 135.0, 405.0                 # PIL angles: 0 = 3 o'clock, clockwise; 7:30 round to 4:30
    rb, rt = 27 * SS, 21 * SS             # the skirt, the top
    body = Image.new("RGBA", (s, s), (0, 0, 0, 0))
    d = ImageDraw.Draw(body)
    d.ellipse([c - rb - SS, c - rb + 2 * SS, c + rb + SS, c + rb + 5 * SS], fill=(0, 0, 0, 150))
    d.ellipse([c - rb, c - rb, c + rb, c + rb], fill=(22, 24, 28, 255))
    for t in range(60):                   # the knurling
        ang = math.radians(t * 6)
        lit = 0.5 + 0.5 * math.sin(ang - math.radians(225))   # (the light from the top left)
        col_k = mix((30, 32, 37), (88, 93, 102), max(0.0, lit))
        d.line([c + math.cos(ang) * rt * 1.04, c + math.sin(ang) * rt * 1.04, c + math.cos(ang) * rb * 0.98,
                c + math.sin(ang) * rb * 0.98], fill=col_k + (255,), width=SS)
    top = Image.new("L", (s, s), 0)
    ImageDraw.Draw(top).ellipse([c - rt, c - rt, c + rt, c + rt], fill=255)
    body.paste(vgrad(s, s, (78, 83, 92), (34, 37, 42)), (0, 0), top)
    d = ImageDraw.Draw(body)
    for k in range(1, 9):                 # the spun finish
        rk = rt * k / 9
        d.ellipse([c - rk, c - rk, c + rk, c + rk], outline=(255, 255, 255, 10 if k % 2 else 0), width=SS)
    d.ellipse([c - rt, c - rt, c + rt, c + rt], outline=(110, 116, 126, 255), width=SS)
    n_led = 27
    hi = mix(col, (255, 255, 255), 0.45)
    strip = Image.new("RGBA", (size, size * frames), (0, 0, 0, 0))
    for f in range(frames):
        v = f / (frames - 1)
        im = Image.new("RGBA", (s, s), (0, 0, 0, 0))
        dd = ImageDraw.Draw(im)
        rl, dr = c - 5 * SS, 2.5 * SS
        for i in range(n_led):
            t = i / (n_led - 1)
            if bipolar:
                on = (min(v, 0.5) - 0.02 <= t <= max(v, 0.5) + 0.02) and abs(v - 0.5) > 0.01 or abs(t - 0.5) < 0.01
            else:
                on = v > 0.004 and t <= v + 0.5 / (n_led - 1)
            ang = math.radians(a0 + (a1 - a0) * t)
            x, y = c + math.cos(ang) * rl, c + math.sin(ang) * rl
            if on:
                dd.ellipse([x - dr * 2.1, y - dr * 2.1, x + dr * 2.1, y + dr * 2.1], fill=col + (60,))
                dd.ellipse([x - dr, y - dr, x + dr, y + dr], fill=hi + (255,))
            else:
                dd.ellipse([x - dr, y - dr, x + dr, y + dr], fill=(14, 15, 18, 255), outline=(52, 56, 63, 255), width=SS)
        im.alpha_composite(body)
        dd = ImageDraw.Draw(im)
        ang = math.radians(a0 + (a1 - a0) * v)
        x0, y0 = c + math.cos(ang) * rt * 0.28, c + math.sin(ang) * rt * 0.28
        x1, y1 = c + math.cos(ang) * rb * 0.95, c + math.sin(ang) * rb * 0.95
        dd.line([x0, y0, x1, y1], fill=(244, 246, 249, 255), width=3 * SS)
        strip.paste(down(im, (size, size)), (0, f * size))
    strip.save(path, optimize=True)


def lcd_window(im, box, r=6):
    """a value's window, pasted into a picture at box (x, y, w, h)"""
    x, y, w, h = box
    im.alpha_composite(glass(w, h, r), (x, y))


def slot_png(path, accent, h=SLOT_H):
    """a control on the plate: nothing round it but its LED (its group's colour) and its value's window"""
    ky = (h - 84) // 2
    im = Image.new("RGBA", (SLOT_W, h), (0, 0, 0, 0))
    lcd_window(im, (100, ky + 31, 174, 50))
    big = Image.new("RGBA", (24 * SS, 24 * SS), (0, 0, 0, 0))
    d = ImageDraw.Draw(big)
    m = 12 * SS
    d.ellipse([m - 9 * SS, m - 9 * SS, m + 9 * SS, m + 9 * SS], fill=accent + (55,))
    d.ellipse([m - 4 * SS, m - 4 * SS, m + 4 * SS, m + 4 * SS], fill=mix(accent, (255, 255, 255), 0.35) + (255,))
    im.alpha_composite(down(big, (24, 24)), (98, ky + 3))
    im.save(path, optimize=True)


def rubber(w, h, on, col=AMBER, r=10, s=SS, inset=3):
    """a rubber key or pad: its shadow on the plate; lit from behind when on"""
    W, H, k = w * s, h * s, inset * s
    im = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    if on:
        rr(d, [0, 0, W - 1, H - 1], (r + inset) * s, fill=col + (70,))
    rr(d, [k, k + 2 * s, W - 1 - k, H - 1 - k + 2 * s], r * s, fill=(0, 0, 0, 150))
    mask = Image.new("L", (W, H), 0)
    rr(ImageDraw.Draw(mask), [k, k, W - 1 - k, H - 1 - k], r * s, fill=255)
    top, bottom = ((mix(col, (255, 255, 255), 0.35), mix(col, (0, 0, 0), 0.12)) if on else ((72, 76, 84), (44, 47, 53)))
    im.paste(vgrad(W, H, top, bottom), (0, 0), mask)
    d = ImageDraw.Draw(im)
    rr(d, [k, k, W - 1 - k, H - 1 - k], r * s, outline=(mix(col, (255, 255, 255), 0.55) if on else (88, 93, 102)) + (255,),
       width=s)
    d.line([k + r * s, k + s, W - k - r * s, k + s], fill=(255, 255, 255, 70 if on else 40), width=s)
    return im


def pill(path, w, h, on):
    """a switch: a square rubber key, its LED lit when on"""
    big = h >= 60
    im = rubber(w, h, False, inset=12 if big else 2, r=9 if big else 7)
    d = ImageDraw.Draw(im)
    cx, cy, rl = w * SS / 2, (26 if big else h / 2) * SS, (4 if big else 2.4) * SS
    if on:
        d.ellipse([cx - 4 * rl, cy - 2.4 * rl, cx + 4 * rl, cy + 2.4 * rl], fill=AMBER + (80,))
        rr(d, [cx - 3 * rl, cy - rl, cx + 3 * rl, cy + rl], rl, fill=AMBER_HI + (255,))
    else:
        rr(d, [cx - 3 * rl, cy - rl, cx + 3 * rl, cy + rl], rl, fill=(26, 20, 16, 255), outline=(70, 60, 50, 255), width=SS)
    down(im, (w, h)).save(path, optimize=True)


def button(path, w, h, on, col=AMBER, r=10, icon=None):
    im = rubber(w, h, on, col, r=r)
    d = ImageDraw.Draw(im)
    if icon:                              # a glyph drawn in (the MPC's fonts may not have it)
        c = (21, 16, 11, 255) if on else (232, 238, 245, 255)
        cx, cy, k = w * SS / 2, h * SS / 2, h * SS * 0.2
        if icon == "prev":
            d.polygon([(cx + k * 0.8, cy - k), (cx + k * 0.8, cy + k), (cx - k * 0.9, cy)], fill=c)
        elif icon == "next":
            d.polygon([(cx - k * 0.8, cy - k), (cx - k * 0.8, cy + k), (cx + k * 0.9, cy)], fill=c)
        elif icon == "close":
            d.line([cx - k, cy - k, cx + k, cy + k], fill=c, width=3 * SS)
            d.line([cx - k, cy + k, cx + k, cy - k], fill=c, width=3 * SS)
    down(im, (w, h)).save(path, optimize=True)


# The MPC draws a button over any text laid on it: a button's words are in its picture. And its one-button toggles flip
# their value at each press (the plugin's buttons are pressed by any change): a press button shows the same picture lit
# or not, so it never stays lit.
OUT = None
_TB = {}


def stamp(src, text, size, colour):
    """a copy of a button's picture with its words in it (kg_tb_*.png)"""
    key = (src, text, size, colour)
    if key not in _TB:
        im = Image.open(OUT / src).convert("RGBA")
        w, h = im.size
        big = im.resize((w * SS, h * SS), Image.LANCZOS)
        d = ImageDraw.Draw(big)
        f = font(int(size * SS))
        d.text((w * SS / 2, h * SS / 2 + SS), text, font=f, fill=(0, 0, 0, 150), anchor="mm")
        d.text((w * SS / 2, h * SS / 2), text, font=f, fill=colour + (255,), anchor="mm")
        slug = "".join(c if c.isalnum() else "_" for c in text.lower()).strip("_") or "x"
        nm = "kg_tb_%s_%dx%d_%d.png" % (slug, w, h, len(_TB))
        down(big, (w, h)).save(OUT / nm, optimize=True)
        _TB[key] = nm
    return _TB[key]


LIGHT, INK = (232, 238, 245), (21, 16, 11)


def push(name, param, rect, img, text=None, size=None, colour=LIGHT, inval=None):
    """a press button (momentary): img (an off picture already made), its words stamped in, the same lit or not"""
    if text:
        h = int(rect.split()[3])
        img = stamp(img, text, size or max(11, int(h * 0.36)), colour)
    return entry(name, "Button", o(("version", 2), ("onImage", img), ("offImage", img), ("buttonId", 1),
                                   ("numButtonsInGroup", 1), ("handleName", "Parameter %d" % param),
                                   ("gestureBehaviour", "Instant")), rect, inval=inval)


def step_png(path, on):
    w, h = 270, 99
    im = rubber(w, h, on, AMBER, r=14, inset=4)
    if not on:
        rr(ImageDraw.Draw(im), [16 * SS, (h - 14) * SS, (w - 16) * SS, (h - 11) * SS], SS, fill=(30, 26, 22, 255))
    down(im, (w, h)).save(path, optimize=True)


def header_png(path):
    """the machine's top edge: a darker plate, its screws, the name engraved and filled"""
    w, h = 1280, 40
    im = brushed(w, h, (27, 29, 33), (15, 16, 19), seed=3, amt=3.0)
    d = ImageDraw.Draw(im)
    d.line([0, h - 2, w, h - 2], fill=GROOVE_L + (255,))
    d.line([0, h - 1, w, h - 1], fill=(4, 5, 6, 255))
    big = Image.new("RGBA", (w * 2, h * 2), (0, 0, 0, 0))
    screw(ImageDraw.Draw(big), 13 * 2, 20 * 2, 6 * 2, 2)
    screw(ImageDraw.Draw(big), (w - 13) * 2, 20 * 2, 6 * 2, 2)
    im.alpha_composite(down(big, (w, h)))
    d.rectangle([30, h - 4, 206, h - 3], fill=AMBER + (255,))
    title = Image.new("RGBA", (190 * SS, 40 * SS), (0, 0, 0, 0))
    bd = ImageDraw.Draw(title)
    f = font(23 * SS)
    x = 0
    for part, col in (("K", (236, 241, 247)), ("-", AMBER), ("GLITCH", (236, 241, 247))):
        bd.text((x, 20 * SS + SS), part, font=f, fill=(0, 0, 0, 200), anchor="lm")
        bd.text((x, 20 * SS), part, font=f, fill=col + (255,), anchor="lm")
        x += bd.textlength(part, font=f) + 1.5 * SS
    im.alpha_composite(down(title, (190, 40)), (30, 0))
    d.line([214, 9, 214, 31], fill=GROOVE_D + (255,))
    d.line([215, 9, 215, 31], fill=GROOVE_L + (255,))
    im.save(path, optimize=True)


def track_png(path, w, h=28):
    """the sub-pages' rail: a slot in the plate"""
    im = Image.new("RGBA", (w * SS, h * SS), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    rr(d, [0, SS, w * SS - 1, h * SS - 1], h * SS // 2, fill=GROOVE_L + (255,))
    rr(d, [0, 0, w * SS - 1, h * SS - 1 - SS], h * SS // 2, fill=(6, 7, 9, 255))
    down(im, (w, h)).save(path, optimize=True)


def tab_pill_png(path, w, h=24):
    down(rubber(w, h, True, AMBER, r=h // 2 - 1, inset=1), (w, h)).save(path, optimize=True)


def status_png(path):
    """the foot: a long LCD"""
    w, h = 1280, 22
    im = vgrad(w, h, (8, 11, 14), (5, 7, 9))
    d = ImageDraw.Draw(im)
    d.line([0, 0, w, 0], fill=GROOVE_D + (255,))
    d.line([0, 1, w, 1], fill=(0, 0, 0, 255))
    im.save(path, optimize=True)


def panel_png(path, w, h, edge=None, top=None, bottom=None):
    glass(w, h, 12).save(path, optimize=True)


def cell_png(path, w, h, col):
    """a pad of the glitch bank: rubber, its colour on a strip of light"""
    im = rubber(w, h, False, r=10, inset=3)
    rr(ImageDraw.Draw(im), [12 * SS, 8 * SS, (w - 12) * SS, 11 * SS], SS, fill=col + (255,))
    down(im, (w, h)).save(path, optimize=True)


def module_png(path, w, h, col):
    """a module of the plate: marked off by a groove, its title on a strip of its colour"""
    s = 2
    W, H = w * s, h * s
    im = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    rr(d, [0, 0, W - 1, H - 1], 14 * s, fill=(0, 0, 0, 46))
    rr(d, [3 * s, 3 * s, W - 4 * s, 38 * s], 11 * s, fill=col + (34,))
    d.line([16 * s, 4 * s, W - 16 * s, 4 * s], fill=col + (230,), width=3 * s)
    groove(d, [s, s, W - 3 * s, H - 3 * s], 14 * s, s)
    d.line([12 * s, 39 * s, W - 12 * s, 39 * s], fill=GROOVE_D + (255,), width=s)
    d.line([12 * s, 40 * s, W - 12 * s, 40 * s], fill=GROOVE_L + (110,), width=s)
    down(im, (w, h)).save(path, optimize=True)


def meter_strip(path, w, h, frames, cols, from_top=False):
    """a meter of LED segments, frames - 1 of them: frame f lights f (from the bottom, or from the top)"""
    n = frames - 1
    sh = h / n
    im = Image.new("RGBA", (w, h * frames), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    for f in range(frames):
        for i in range(n):                    # (i: 0 the bottom segment)
            y1 = f * h + h - i * sh
            if from_top:
                y1 = f * h + (i + 1) * sh
            lit = i < f
            c = cols(i)
            fill = c + (255,) if lit else mix(c, (24, 28, 34), 0.82) + (255,)
            d.rounded_rectangle([2, int(y1 - sh + 2), w - 3, int(y1 - 1)], 2, fill=fill)
    im.save(path, optimize=True)


def browser_images(out):
    """SDK 1.2: the tile in the MPC's Sounds mode (270 x 110, the name in it, corners rounded 4 px) and the TRACK EDIT
    icon (64 x 64, a circle on nothing, a white arrow to the right): the wave in the loop's colours, the name"""
    import random
    rnd = random.Random(7)
    s = SS
    W, H = 270 * s, 110 * s
    im = vgrad(W, H, (24, 30, 39), (9, 11, 15))
    d = ImageDraw.Draw(im, "RGBA")
    n, x0 = 46, 10 * s                     # (a loop's wave: its columns coloured by where their energy lies)
    cw = (W - 2 * x0) / n
    for c in range(n):
        lv = (0.35 + 0.65 * rnd.random()) * (1.0 if c % 6 == 0 else 0.55 + 0.35 * rnd.random())
        hgt = lv * 34 * s
        col = HUES[(c // 6) % len(HUES)]
        cx = x0 + c * cw
        d.rectangle([cx + s, 74 * s - hgt, cx + cw - s, 74 * s + hgt * 0.8], fill=col + (120,))
    for k in range(1, 8):                   # (its slices' cuts)
        x = x0 + k * 6 * cw
        d.line([x, 34 * s, x, 104 * s], fill=AMBER + (170,), width=s)
    shade = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    ImageDraw.Draw(shade).rectangle([0, 0, W, 54 * s], fill=(8, 10, 14, 150))
    im = Image.alpha_composite(im.convert("RGBA"), shade)
    d = ImageDraw.Draw(im)
    f = font(36 * s)
    parts = (("K", (236, 241, 247)), ("-", AMBER), ("GLITCH", (236, 241, 247)))
    tw = sum(d.textlength(t, font=f) for t, _ in parts) + 3 * s
    x = (W - tw) / 2
    for t, col in parts:
        d.text((x, 30 * s + 2 * s), t, font=f, fill=(0, 0, 0, 210), anchor="lm")
        d.text((x, 30 * s), t, font=f, fill=col + (255,), anchor="lm")
        x += d.textlength(t, font=f) + 1.5 * s
    mask = Image.new("L", (W, H), 0)
    rr(ImageDraw.Draw(mask), [0, 0, W - 1, H - 1], 4 * s, fill=255)
    im.putalpha(ImageChops.multiply(im.getchannel("A"), mask))
    bi = out / "browser_images"
    bi.mkdir(exist_ok=True)
    down(im, (270, 110)).save(bi / "soundsmode.png", optimize=True)
    # the icon: the same wave in a ring of amber, the arrow over it
    S = 64 * s
    ic = vgrad(S, S, (44, 52, 66), (16, 19, 25)).convert("RGBA")
    d = ImageDraw.Draw(ic, "RGBA")
    for c in range(12):
        cx = 10 * s + c * 3.7 * s
        hgt = (0.4 + 0.6 * rnd.random()) * 14 * s
        d.rectangle([cx, 32 * s - hgt, cx + 2.6 * s, 32 * s + hgt], fill=HUES[c // 2 % len(HUES)] + (150,))
    d.ellipse([s, s, S - s, S - s], outline=AMBER + (255,), width=3 * s)
    glow = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    arrow = [(24 * s, 18 * s), (44 * s, 32 * s), (24 * s, 46 * s)]
    ImageDraw.Draw(glow).polygon(arrow, fill=(0, 0, 0, 200))
    from PIL import ImageFilter
    glow = glow.filter(ImageFilter.GaussianBlur(3 * s))
    ic = Image.alpha_composite(ic, glow)
    ImageDraw.Draw(ic).polygon(arrow, fill=(255, 255, 255, 255))
    m = Image.new("L", (S, S), 0)
    ImageDraw.Draw(m).ellipse([0, 0, S - 1, S - 1], fill=255)
    ic.putalpha(m)
    down(ic, (64, 64)).save(bi / "trackedit.png", optimize=True)


def plate_png(path, w, h):
    """a section of the plate marked off by a groove (the slice editor's)"""
    s = 2
    im = Image.new("RGBA", (w * s, h * s), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    rr(d, [0, 0, w * s - 1, 44 * s], 14 * s, fill=(0, 0, 0, 60))
    groove(d, [s, s, w * s - 3 * s, h * s - 3 * s], 16 * s, s)
    d.line([14 * s, 44 * s, w * s - 14 * s, 44 * s], fill=GROOVE_D + (255,), width=s)
    d.line([14 * s, 45 * s, w * s - 14 * s, 45 * s], fill=GROOVE_L + (120,), width=s)
    down(im, (w, h)).save(path, optimize=True)


LX0, LCY, LCH, LCW = 64, 80, 24, 36     # the loop view: the slices' cells (32 of 36 px, their pads' names), 1152 px wide
WY, WH, WCW = 108, 96, 18                # the wave: 64 columns of 18 px under them


def font(px, bold=True):
    from PIL import ImageFont
    for f in ("/usr/share/fonts/truetype/dejavu/DejaVuSans%s.ttf" % ("-Bold" if bold else ""),
              "/usr/share/fonts/truetype/liberation/LiberationSans-%s.ttf" % ("Bold" if bold else "Regular")):
        if Path(f).exists():
            return ImageFont.truetype(f, px)
    return ImageFont.load_default()


EOX, EOY, EOH = 64, 84, 44              # the EDIT page: the whole loop's strip (64 columns of WCW)
ZX, ZY, ZCW, ZH = 64, 150, 12, 136       # its zoom: 96 columns of 12 px
ZOOM_COLS, ZOOM_LV = 96, 14


def wave_strip(path, cw, wh, cols, ground, lv_n=WAVE_LV):
    """a wave's column as a film strip: each colour's lv_n heights, then all of them again with a cut at the column's
    left edge (the plugin's value: (cut * colours + colour) * lv_n + height); ground: the column's own light behind"""
    strip = Image.new("RGBA", (cw, wh * len(cols) * lv_n * 2), (0, 0, 0, 0))
    for cut in (0, 1):
        for sh, colour in enumerate(cols):
            light = mix(colour, (255, 255, 255), 0.5)
            for lv in range(lv_n):
                fr = Image.new("RGBA", (cw * SS, wh * SS), (0, 0, 0, 0))
                fd = ImageDraw.Draw(fr)
                if ground[sh]:
                    fd.rectangle([0, 0, cw * SS, wh * SS], fill=colour + (ground[sh],))
                hh = max(2 * SS, int(round((lv + 1) / lv_n * (wh - 6) / 2 * SS)))
                mid = wh * SS // 2
                m = max(1, cw // 9) * SS
                rr(fd, [m, mid - hh, cw * SS - m, mid + hh], 2 * SS, fill=colour + (235,))
                core = max(SS, int(hh * 0.45))
                rr(fd, [m, mid - core, cw * SS - m, mid + core], 2 * SS, fill=light + (255,))
                if cut:
                    fd.rectangle([0, 0, int(1.5 * SS), wh * SS], fill=(255, 255, 255, 150))
                    fd.polygon([(0, 0), (5 * SS, 0), (0, 6 * SS)], fill=(255, 255, 255, 255))
                strip.paste(down(fr, (cw, wh)), (0, ((cut * len(cols) + sh) * lv_n + lv) * wh))
    strip.save(path, optimize=True)


def edit_pngs(out):
    """the EDIT page: its display, the zoom's columns (other slices, the one edited, the one playing), its markers"""
    glass(1254, 252, 14).save(out / "kg_edit_panel.png", optimize=True)
    wave_strip(out / "kg_zoom.png", ZCW, ZH, [(120, 150, 184), AMBER, (255, 255, 255)], [0, 30, 26], ZOOM_LV)
    for nm, flip in (("kg_mark_a.png", False), ("kg_mark_z.png", True)):
        w, h = 26, ZH + 20
        im = Image.new("RGBA", (w * SS, h * SS), (0, 0, 0, 0))
        d = ImageDraw.Draw(im)
        x = (w - 2) * SS if flip else 0
        d.rectangle([x, 10 * SS, x + 2 * SS, (h - 10) * SS], fill=AMBER_HI + (255,))
        d.rectangle([x - 2 * SS, 10 * SS, x + 4 * SS, (h - 10) * SS], fill=AMBER + (70,))
        fy = (h - 10) * SS if flip else 0
        tip = x - 14 * SS if flip else x + 16 * SS
        d.polygon([(x + (2 * SS if flip else 0), fy), (x + (2 * SS if flip else 0), fy + 10 * SS), (tip, fy + 5 * SS)],
                  fill=AMBER_HI + (255,))
        down(im, (w, h)).save(out / nm, optimize=True)
    head = Image.new("RGBA", (ZCW, ZH), (255, 255, 255, 30))
    ImageDraw.Draw(head).rectangle([0, 0, 1, ZH - 1], fill=(255, 255, 255, 240))
    head.save(out / "kg_zhead.png", optimize=True)
    Image.new("RGBA", (ZCW, ZH), (0, 0, 0, 0)).save(out / "kg_none_z.png", optimize=True)
    for nm, bw in (("prev", 56), ("next", 56), ("hear", 112), ("split", 132), ("merge", 132), ("snap", 150), ("auto", 172),
                   ("undo", 112)):
        icon = nm if nm in ("prev", "next") else None
        button(out / ("kg_cb_%s_off.png" % nm), bw, 44, False, r=9, icon=icon)


def loop_pngs(out):
    # the loop's panel: the slices' cells named as their pads, the wave's ground with its beats and bars, the colours' key
    w, h = 1254, 192
    ox, oy = 13, 44                       # (the panel's place on the page)
    im = glass(w, h, 14)
    d = ImageDraw.Draw(im)
    f = font(12)
    for k in range(32):
        x = LX0 - ox + LCW * k
        rr(d, [x + 1, LCY - oy, x + LCW - 2, LCY - oy + LCH - 1], 5, fill=(26, 33, 44, 255), outline=(40, 50, 64, 255))
        d.text((x + LCW // 2, LCY - oy + LCH // 2), "%s%02d" % ("BC"[k // 16], k % 16 + 1), font=f,
               fill=(150, 162, 178, 255), anchor="mm")
    x0, y0 = LX0 - ox, WY - oy
    d.rectangle([x0, y0, x0 + WCW * 64, y0 + WH], fill=(8, 11, 16, 255))
    for c in range(0, 65, 4):              # the beats; the bars brighter
        x = x0 + WCW * c
        bar = c % 16 == 0
        d.line([x, y0, x, y0 + WH], fill=(46, 58, 74, 255) if bar else (22, 29, 39, 255), width=1)
    d.line([x0, y0 + WH // 2, x0 + WCW * 64, y0 + WH // 2], fill=(28, 36, 48, 255))
    fk = font(12)
    x, y = x0, y0 + WH + 14               # the colours' key
    for col, txt in ((HUES[0], "LOWS"), (HUES[2], "MIDS"), (HUES[4], "HIGHS"), ((255, 255, 255), "PLAYING"),
                     (AMBER, "EDITED")):
        rr(d, [x, y - 5, x + 18, y + 5], 3, fill=col + (255,))
        d.text((x + 26, y), txt, font=fk, fill=(150, 162, 178, 255), anchor="lm")
        x += 40 + int(d.textlength(txt, font=fk)) + 12
    d.text((x0 + WCW * 64, y), "TOUCH THE WAVE OR HOLD A SLICE PAD: ITS SETTINGS BELOW", font=fk,
           fill=(96, 108, 126, 255), anchor="rm")
    im.save(out / "kg_loop_panel.png", optimize=True)
    # the wave's column: 14 heights in eight colours (the loop's six, the slice playing, the slice edited), then the same
    # with a cut in the column (a line at its edge); the EDIT page's strip, lower
    cols = HUES + [(255, 255, 255), AMBER]
    wave_strip(out / "kg_wave.png", WCW, WH, cols, [0, 0, 0, 0, 0, 0, 40, 34])
    wave_strip(out / "kg_wave_s.png", WCW, EOH, cols, [0, 0, 0, 0, 0, 0, 40, 34])
    cw = WCW
    # the playhead over a column; a touch on the wave (nothing drawn: the slice shows in its colour)
    head = Image.new("RGBA", (cw, WH), (255, 255, 255, 40))
    hd = ImageDraw.Draw(head)
    hd.rectangle([cw // 2 - 1, 0, cw // 2, WH - 1], fill=(255, 255, 255, 235))
    hd.polygon([(2, 0), (cw - 3, 0), (cw // 2, 7), (cw // 2 - 1, 7)], fill=(255, 255, 255, 255))
    head.save(out / "kg_head.png", optimize=True)
    Image.new("RGBA", (cw, WH), (0, 0, 0, 0)).save(out / "kg_none_col.png", optimize=True)
    Image.new("RGBA", (LCW, LCH), (0, 0, 0, 0)).save(out / "kg_none_cell.png", optimize=True)
    # the slices' cells: sounding (white), its pad held (cyan), edited (amber ring), beyond the slices (dimmed)
    for name, fill, edge in (("kg_lamp.png", (255, 255, 255, 120), (255, 255, 255, 255)),
                             ("kg_cell_held.png", CYAN + (150,), mix(CYAN, (255, 255, 255), 0.5) + (255,)),
                             ("kg_cell_sel.png", AMBER + (95,), AMBER_HI + (255,))):
        lamp = Image.new("RGBA", (LCW * SS, LCH * SS), (0, 0, 0, 0))
        rr(ImageDraw.Draw(lamp), [SS, 0, (LCW - 1) * SS, LCH * SS - 1], 5 * SS, fill=fill, outline=edge, width=2 * SS)
        down(lamp, (LCW, LCH)).save(out / name, optimize=True)
    Image.new("RGBA", (LCW, LCH), (12, 16, 22, 215)).save(out / "kg_cell_off.png", optimize=True)
    # the slice editor: its sheet under the wave, its title bar's buttons; the rows' names at their left edge
    plate_png(out / "kg_editor.png", 1254, 364)
    # the SAMPLE page: its panel (a line under the folder, one over the buttons), a row selected, the rows' icons
    bw_, bh_ = 940, 560
    im = glass(bw_, bh_, 14)
    d = ImageDraw.Draw(im)
    d.line([14, 42, bw_ - 14, 42], fill=(36, 46, 60, 255))
    d.line([14, 494, bw_ - 14, 494], fill=(36, 46, 60, 255))
    for r in range(1, 10):
        d.line([24, 46 + 44 * r, bw_ - 24, 46 + 44 * r], fill=(22, 29, 39, 255))
    im.save(out / "kg_browser.png", optimize=True)
    sel = Image.new("RGBA", (920 * SS, 42 * SS), (0, 0, 0, 0))
    rr(ImageDraw.Draw(sel), [0, SS, 920 * SS - 1, 41 * SS], 8 * SS, fill=AMBER + (60,), outline=AMBER_HI + (255,), width=2 * SS)
    down(sel, (920, 42)).save(out / "kg_brrow_sel.png", optimize=True)
    Image.new("RGBA", (920, 42), (0, 0, 0, 0)).save(out / "kg_none_row.png", optimize=True)
    ic = Image.new("RGBA", (28 * SS, 28 * SS), (0, 0, 0, 0))
    d = ImageDraw.Draw(ic)
    rr(d, [2 * SS, 5 * SS, 13 * SS, 10 * SS], 2 * SS, fill=AMBER_HI + (255,))
    rr(d, [2 * SS, 8 * SS, 26 * SS, 24 * SS], 3 * SS, fill=AMBER + (255,))
    down(ic, (28, 28)).save(out / "kg_ic_dir.png", optimize=True)
    ic = Image.new("RGBA", (28 * SS, 28 * SS), (0, 0, 0, 0))
    d = ImageDraw.Draw(ic)
    for i, hgt in enumerate((5, 10, 16, 8, 12, 4)):
        x0 = (3 + 4 * i) * SS
        d.rectangle([x0, (14 - hgt / 2) * SS, x0 + 2 * SS, (14 + hgt / 2) * SS], fill=CYAN + (255,))
    down(ic, (28, 28)).save(out / "kg_ic_wav.png", optimize=True)
    for nm, bw, icon in (("up", 120, None), ("pgup", 64, "prev"), ("pgdn", 64, "next"), ("hear", 130, None),
                         ("load", 220, None)):
        button(out / ("kg_bb_%s_off.png" % nm), bw, 48, nm == "load", r=10, icon=icon)
    for nm, bw, icon in (("prev", 52, "prev"), ("next", 52, "next"), ("hear", 120, None), ("all", 158, None),
                         ("reset", 112, None), ("close", 52, "close")):
        button(out / ("kg_eb_%s_off.png" % nm), bw, 32, False, r=8, icon=icon)
        if nm == "close":                   # (a radio: lit when the editor is closed, never seen)
            button(out / ("kg_eb_%s_on.png" % nm), bw, 32, True, r=8, icon=icon)
    chip = glass(300, 32, 8).resize((300 * SS, 32 * SS), Image.LANCZOS)
    d = ImageDraw.Draw(chip)
    k = 5 * SS                            # (a menu's arrow at its right)
    cx, cy = (300 - 18) * SS, 16 * SS
    d.polygon([(cx - k, cy - k * 0.5), (cx + k, cy - k * 0.5), (cx, cy + k * 0.6)], fill=AMBER + (255,))
    down(chip, (300, 32)).save(out / "kg_chip.png", optimize=True)
    chip = glass(278, 32, 8).resize((278 * SS, 32 * SS), Image.LANCZOS)
    cx = (278 - 18) * SS
    ImageDraw.Draw(chip).polygon([(cx - k, cy - k * 0.5), (cx + k, cy - k * 0.5), (cx, cy + k * 0.6)], fill=AMBER + (255,))
    down(chip, (278, 32)).save(out / "kg_chip_278.png", optimize=True)
    edit_pngs(out)
    grid_pngs(out)


# ------------------------------------------------------------------------------------------------ build --
def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--params", required=True, type=Path)
    ap.add_argument("--out", required=True, type=Path)
    a = ap.parse_args()
    info = json.loads(a.params.read_text())
    P = {p["name"]: p for p in info["params"]}
    out = a.out
    out.mkdir(parents=True, exist_ok=True)
    global OUT
    OUT = out
    for old in out.glob("kg_tb_*.png"):
        old.unlink()

    knob_strip(out / "kg_knob_amb.png", AMBER)
    knob_strip(out / "kg_knob_bi.png", CYAN, bipolar=True)
    knob_strip(out / "kg_knob_menu.png", AMBER_HI)
    knob_strip(out / "kg_knob_cy.png", CYAN)
    knob_strip(out / "kg_knob_vi.png", VIOLET)
    slot_png(out / "kg_slot.png", AMBER)
    for acc, col in MOD_ACC.items():
        if acc not in ("cy", "vi"):
            knob_strip(out / ("kg_knob_%s.png" % acc), col)
        slot_png(out / ("kg_slot_%s.png" % acc), col)
    for acc, col in ACCENTS.items():
        slot_png(out / ("kg_slot_e%s.png" % ("_" + acc if acc else "")), col, SLOT_HE)
    face_png(out / "kg_face.png")
    pill(out / "kg_toggle_on.png", 84, 84, True)
    pill(out / "kg_toggle_off.png", 84, 84, False)
    button(out / "kg_btn_off.png", 250, 58, False)
    step_png(out / "kg_step_on.png", True)
    step_png(out / "kg_step_off.png", False)
    header_png(out / "kg_header.png")
    status_png(out / "kg_status.png")
    panel_png(out / "kg_panel2.png", 598, 559)
    panel_png(out / "kg_panel_row.png", 614, 128)
    panel_png(out / "kg_panel_slot.png", 278, 107)
    panel_png(out / "kg_panel_rec.png", 278, 257)
    panel_png(out / "kg_panel_cap.png", 930, 559)
    meter_strip(out / "kg_meter.png", 40, 312, 25, lambda i: GREEN if i < 16 else AMBER if i < 21 else RED)
    meter_strip(out / "kg_meter_gr.png", 40, 312, 25, lambda i: VIOLET, from_top=True)
    button(out / "kg_cap_off.png", 400, 110, False, r=16)
    led = Image.new("RGBA", (18 * SS, 18 * SS), (0, 0, 0, 0))
    ImageDraw.Draw(led).ellipse([0, 0, 18 * SS - 1, 18 * SS - 1], fill=CYAN + (90,))
    ImageDraw.Draw(led).ellipse([4 * SS, 4 * SS, 14 * SS, 14 * SS], fill=CYAN + (255,))
    down(led, (18, 18)).save(out / "kg_arm_led.png", optimize=True)
    button(out / "kg_rec_off.png", 242, 72, False, r=12)
    led = Image.new("RGBA", (18 * SS, 18 * SS), (0, 0, 0, 0))
    ImageDraw.Draw(led).ellipse([0, 0, 18 * SS - 1, 18 * SS - 1], fill=(255, 60, 50, 90))
    ImageDraw.Draw(led).ellipse([4 * SS, 4 * SS, 14 * SS, 14 * SS], fill=(255, 70, 60, 255))
    down(led, (18, 18)).save(out / "kg_rec_led.png", optimize=True)
    loop_pngs(out)
    cell_png(out / "kg_cell_a.png", 136, 108, AMBER)

    used = set()

    def pidx(name):
        if name not in P:
            sys.exit("make_skin: no parameter named %r in %s" % (name, a.params))
        used.add(P[name]["index"])
        return P[name]["index"]

    def kind_of(name, widget):
        p = P[name]
        if widget:
            return widget
        if name in BUTTONS:
            return "button"
        if name in USER:
            return "knob"
        if name.startswith("Ord ") and name[4:].isdigit():
            return "menu"
        if p["kind"] == "bool":
            return "toggle"
        if p["kind"] == "choice":
            return "menu"
        return "bi" if name in BI else "knob"

    defs = [("kg knob overlay", overlay_knob("Unipolar")), ("kg knob overlay bi", overlay_knob("Bipolar")),
            ("kg menu overlay", overlay_menu())]
    for k in ("knob", "bi", "menu", "toggle", "step"):
        defs.append(("kg " + k, slot_component(k)))
    slot_buttons = sorted({(c if isinstance(c, str) else c[0]) for pg in PAGES for col in pg["cols"] for c in col
                           if c and kind_of(c if isinstance(c, str) else c[0], None if isinstance(c, str) else c[1]) == "button"})
    for nm in slot_buttons:
        defs.append(("kg button " + nm.lower(), slot_component("button", text=nm.upper())))
    for k in ("knob", "bi", "menu"):
        for acc in MOD_ACC:
            defs.append(("kg %s %s" % (k, acc), slot_component(k, acc)))
        for acc in ACCENTS:
            defs.append(("kg %s e%s" % (k, " " + acc if acc else ""), slot_component(k, acc, SLOT_HE)))
    defs.append(("kg chip", chip_component()))
    defs += grid_defs()

    tabs, qmap = [], []
    sub_of = {}
    for pg in PAGES:
        sub_of.setdefault(pg["fk"], []).append(pg["sub"])
    seen = {}
    rails = set()
    for pg in PAGES:
        si = seen.get(pg["fk"], 0)
        seen[pg["fk"]] = si + 1
        ch = [entry("face", "Image", image("kg_face.png"), "0 0 1280 628"),
              entry("header", "Image", image("kg_header.png"), "0 0 1280 40")]
        # the page, its sub-pages on a rail (the one shown lit); the status bar at the foot
        subs = sub_of[pg["fk"]]
        ch.append(text_entry("page", pg["name"], "222 2 120 36", 24, AMB_T, weight="Bold"))
        many = len(subs) > 5
        fs = 15 if many else 17
        ws = [(16 + 9 * len(s)) if many else (28 + 11 * len(s)) for s in subs]
        x0 = 340 if many else 360
        if len(subs) > 1:
            rail_w = sum(ws) + 4 * (len(subs) - 1) + 8
            rails.add(rail_w)
            ch.append(entry("rail", "Image", image("kg_rail_%d.png" % rail_w), "%d 6 %d 28" % (x0, rail_w)))
        x = x0 + 4
        for i, (s_, w) in enumerate(zip(subs, ws)):
            if i == si and len(subs) > 1:
                rails.add(-w)
                ch.append(entry("lit", "Image", image("kg_tabpill_%d.png" % w), "%d 8 %d 24" % (x, w)))
            ch.append(text_entry("sub", s_, "%d 2 %d 36" % (x, w), fs,
                                 (DARK_T if len(subs) > 1 else MUTED) if i == si else MUTED,
                                 "horizontallyCentred verticallyCentred", "Bold"))
            x += w + 4
        when_slots = None
        if pg["slots_when"]:
            e = pidx("Edit Slice")
            when_slots = ["RangedEnabling/1/32/33/Parameter %d" % e]
        for ex in pg["extra"]:
            if ex.split(":")[0] in BEHIND:
                ch += extra_panel(ex, pidx)
        for c, g in enumerate(pg["groups"] or []):
            if g:                              # a module: its card (a coloured strip at the top), its title
                n = g[2] if len(g) > 2 else 4
                h = MOD_ROWS[n - 1][0] + MOD_ROWS[n - 1][1] + 8 - MOD_Y
                key = "%02x%02x%02x_%d" % (g[1] + (h,))
                MODS[key] = (g[1], h)
                ch.append(entry("module", "Image", image("kg_mod_%s.png" % key), "%d %d %d %d" % (GX[c] - 8, MOD_Y,
                                                                                             SLOT_W + 16, h)))
                ch.append(text_entry("module", g[0], "%d %d %d 30" % (GX[c] + 10, MOD_Y + 6, SLOT_W - 20), 21,
                                     argb(mix(g[1], (255, 255, 255), 0.25)), weight="Bold"))
        q = {("Q-Link %d" % n): -1 for n in range(1, 17)}
        for c, col in enumerate(pg["cols"]):
            for r, ctl in enumerate(col):
                if ctl is None:
                    continue
                name, widget = (ctl if isinstance(ctl, tuple) else (ctl, None))
                i = pidx(name)
                k = kind_of(name, widget)
                if k == "button":
                    k = "button " + name.lower()
                g = (pg["groups"] or [None] * 4)[c]
                if g and k in ("knob", "bi", "menu") and g[1] != AMBER:
                    k += " " + [a for a, v in MOD_ACC.items() if v == g[1]][0]
                y, hh = pg["rows"][r] if pg["rows"] else (GY[r], SLOT_H)
                ch.append(entry(name, "kg " + k, o(("version", 1), ("handleName", "Data")),
                                "%d %d %d %d" % (GX[c], y, SLOT_W, hh), [("Data", "Parameter %d" % i)],
                                focus="Yes", show="Hide", inval=when_slots))
                q["Q-Link %d" % (13 + c - 4 * r)] = i
        for qn, name in pg["qlinks"].items():
            q["Q-Link %d" % qn] = pidx(name)
        for ex in pg["extra"]:
            if ex.split(":")[0] not in BEHIND:
                ch += extra_panel(ex, pidx)
        ch += status_bar(pg, len(subs) > 1, pidx)
        tabs.append(o(("version", 1), ("tabName", pg["name"]), ("fnKeyIndex", pg["fk"]), ("fnKeySubIndex", si),
                      ("componentDefinition", comp([], ch, argb(BG))),
                      ("qlinkBoundsData", ["13 35 298 579", "333 35 298 579", "653 35 298 579", "973 35 298 579"])))
        qmap.append(o(("Tab", pg["fk"] + 1), ("SubTab", si + 1), ("Bank Direction", pg["qdir"]),
                      ("Q-Links", O(sorted(q.items(), key=lambda kv: int(kv[0].split()[1]))))))
    for w in rails:
        if w > 0:
            track_png(out / ("kg_rail_%d.png" % w), w)
        else:
            tab_pill_png(out / ("kg_tabpill_%d.png" % -w), -w)

    repl = []
    for p in info["params"]:
        if p["name"].startswith("Ord ") and p["name"][4:].isdigit():
            repl.append(o(("key", "Parameter %d" % p["index"]), ("value", ORD_CHOICES)))
        elif p["kind"] == "int" and p["index"] in RADIO_N:
            repl.append(o(("key", "Parameter %d" % p["index"]), ("value", [str(v) for v in range(RADIO_N[p["index"]])])))
        elif p["kind"] in ("choice", "bool") and p["choices"] and p["name"] not in USER and p["name"] not in DISPLAY:
            repl.append(o(("key", "Parameter %d" % p["index"]), ("value", p["choices"])))
    tui = o(("pageData", o(("version", 1),
                           ("componentDefinitions", o(("version", 2), ("importFiles", []),
                                                      ("localComponentDefinitions", [o(("key", k), ("value", v)) for k, v in defs]))),
                           ("replacementStrings", repl),
                           ("info", o(("version", 1), ("type", "CompleteDescription"))),
                           ("tabs", tabs))))
    browser_images(out)
    for key, (col, h) in sorted(MODS.items()):
        module_png(out / ("kg_mod_%s.png" % key), SLOT_W + 16, h, col)
    for w, h in sorted(HITS):                # the invisible buttons' pictures: transparent, each its button's size
        Image.new("RGBA", (w, h), (0, 0, 0, 0)).save(out / ("kg_hit_%dx%d.png" % (w, h)), optimize=True)
    (out / "TUI.json").write_text(dump(tui) + "\n")
    text = (out / "TUI.json").read_text()   # (the pictures only stamped into others: not shipped)
    for f in out.glob("kg_*.png"):
        if '"%s"' % f.name not in text:
            f.unlink()
    first = PAGES[0]
    prog = {}
    for c, col in enumerate(first["cols"]):
        for r, ctl in enumerate(col):
            prog["Q-Link %d" % (13 + c - 4 * r)] = P[ctl if isinstance(ctl, str) else ctl[0]]["index"] if ctl else -1
    ql = o(("version", 4), ("info", o(("version", 1), ("type", "CompleteDescription"))),
           ("Screen Mode Q-Links", o(("version", 4), ("map", qmap))),
           ("Program Mode Q-Links", O(sorted(prog.items(), key=lambda kv: int(kv[0].split()[1])))))
    (out / "Q-Links.json").write_text(dump(ql) + "\n")
    missing = [p["name"] for p in info["params"] if p["index"] not in used and p["name"] not in DISPLAY]
    shown = len([i for i in used if info["params"][i]["name"] not in DISPLAY])
    print("skin: %d pages, %d parameters on screen, %d not shown%s" %
          (len(tabs), shown, len(missing), (": " + ", ".join(missing)) if missing else ""))


BEHIND = ("editsheet",)   # (drawn under the page's slots)


def chip_component(what="PRESET", overlay="kg menu overlay", w=300):
    """a value as a chip (the slice editor's preset, an FX slot's type and mix): a tap lists the choices or turns it"""
    tap = [action("Mouse Down", "Show Overlay", "Data", overlay), action("Enter Pressed", "Show Overlay", "Data", overlay)]
    ch = [entry("chip", "Image", image("kg_chip.png" if w == 300 else "kg_chip_%d.png" % w), "0 0 %d 32" % w),
          text_entry("what", what, "12 0 80 32", 14, MUTED, weight="Bold"),
          entry("value", "Label", label("Value", style(18, TEXT, weight="Bold", case="Original")), "90 0 %d 32" % (w - 120)),
          entry("focus", "Focus", FOCUS, "0 0 %d 32" % w, when="WhenFocussed")]
    return comp(tap, ch)


def status_bar(pg, more, pidx):
    """the foot of every page: the loop, the step and slice playing, the way to the next sub-page"""
    ch = [entry("status", "Image", image("kg_status.png"), "0 606 1280 22")]
    ch.append(entry("loop", "Label", label("Value", style(15, MUTED, weight="SemiBold", case="Original"),
                                           "Parameter %d" % pidx("Loop Info")), "20 606 420 22"))
    ch.append(entry("step", "Label", label("Value", style(15, CYA_T, "left verticallyCentred", "Bold"),
                                           "Parameter %d" % pidx("Play Step")), "470 606 120 22"))
    ch.append(entry("slice", "Label", label("Value", style(15, AMB_T, "left verticallyCentred", "Bold"),
                                            "Parameter %d" % pidx("Play Slice")), "590 606 140 22"))
    ch.append(entry("info", "Label", label("Value", style(14, CYA_T, "left verticallyCentred", "Bold", case="Original"),
                                           "Parameter %d" % pidx("Browse Info")), "740 606 260 22"))
    if more:
        ch.append(text_entry("hint", "F%d AGAIN: NEXT PAGE" % (pg["fk"] + 1), "1010 606 250 22", 14, FAINT,
                             "right verticallyCentred", "Bold"))
    return ch


def strip_entry(name, img, frames, handle, rect, inval=None):
    """a film strip following a parameter, not touchable"""
    return entry(name, "Image", o(("version", 2), ("imageType", "FilmStrip"), ("colour", "0"), ("image", img),
                                  ("numFrames", frames), ("handleName", handle)), rect, inval=inval)


def when(n, steps, param):
    return ["IndexedEnabling/%d/%d/Parameter %d" % (n, steps, param)]


RADIO_N = {}   # an int parameter set by a group of buttons: its steps (the MPC needs them as replacementStrings)


def radio(name, on_img, off_img, bid, n, param, rect, inval=None):
    """a touchable button, one of a group setting a parameter to its number"""
    RADIO_N[param] = max(RADIO_N.get(param, 0), n)
    return entry(name, "Button", o(("version", 2), ("onImage", on_img), ("offImage", off_img), ("buttonId", bid),
                                   ("numButtonsInGroup", n), ("handleName", "Parameter %d" % param),
                                   ("gestureBehaviour", "Instant")), rect, inval=inval)


def editor_bar(pidx, inval, y=308):
    """the slice editor's title bar: the slice, its preset, < >, HEAR, COPY TO ALL, RESET, close"""
    ed = pidx("Edit Slice")
    ch = [entry("slice", "Label", label("Value", style(24, AMB_T, weight="Bold", case="Original"), "Parameter %d" % ed),
                "34 %d 290 32" % y, inval=inval),
          entry("preset", "kg chip", o(("version", 1), ("handleName", "Data")), "330 %d 300 32" % y,
                [("Data", "Parameter %d" % pidx("Slice Preset"))], focus="Yes", inval=inval)]
    x = 646
    for nm, param, bw, txt in (("prev", "Prev Slice", 52, None), ("next", "Next Slice", 52, None),
                               ("hear", "Hear Slice", 120, "HEAR"), ("all", "Copy To All", 158, "COPY TO ALL"),
                               ("reset", "Reset Slice", 112, "RESET")):
        ch.append(push(nm, pidx(param), "%d %d %d 32" % (x, y, bw), "kg_eb_%s_off.png" % nm, txt, 14, inval=inval))
        x += bw + 8
    ch.append(radio("close", "kg_eb_close_on.png", "kg_eb_close_off.png", 0, 33, ed, "1196 %d 52 32" % y, inval=inval))
    return ch


def extra_panel(kind, pidx):
    ch = []
    if kind == "loopview":
        # the loop: its info, what plays now and the pad held; the slices' cells named as their pads (white: sounding;
        # cyan: its pad held; amber ring: edited; dimmed: beyond the loop's); the wave coloured by its bands (white: the
        # slice playing; amber: the one edited); the playhead. A touch on a cell or on the wave edits that slice.
        ed, cnt, hp = pidx("Edit Slice"), pidx("Slice Count"), pidx("Held Slice")
        ch.append(entry("loop", "Image", image("kg_loop_panel.png"), "13 44 1254 192"))
        ch.append(entry("info", "Label", label("Value", style(19, TEXT, weight="Bold", case="Original"), "Parameter %d" %
                                               pidx("Loop Info")), "32 48 420 30"))
        ch.append(entry("held", "Label", label("Value", style(19, CYA_T, "right verticallyCentred", "Bold", case="Original"),
                                               "Parameter %d" % hp), "700 48 180 30"))
        ch.append(entry("lplay", "Label", label("Value", style(15, AMB_T, "left verticallyCentred", "Bold"),
                                                "Parameter %d" % pidx("Loop Play")), "470 48 200 30"))
        ch.append(entry("step", "Label", label("Value", style(19, MUTED, "right verticallyCentred", "Bold"),
                                               "Parameter %d" % pidx("Play Step")), "890 48 120 30"))
        ch.append(entry("slice", "Label", label("Value", style(21, TEXT, "right verticallyCentred", "Bold", case="Original"),
                                                "Parameter %d" % pidx("Play Slice")), "1020 48 228 30"))
        ps = pidx("Play Slice")
        for k in range(32):
            r = "%d %d %d %d" % (LX0 + LCW * k, LCY, LCW, LCH)
            ch.append(entry("lamp", "Image", image("kg_lamp.png"), r, inval=when(k + 1, 33, ps)))
            ch.append(entry("held", "Image", image("kg_cell_held.png"), r, inval=when(k + 1, 33, hp)))
            ch.append(entry("off", "Image", image("kg_cell_off.png"), r, inval=["RangedEnabling/0/%d/33/Parameter %d" %
                                                                               (k, cnt)]))
            ch.append(radio("cell", "kg_cell_sel.png", "kg_none_cell.png", k + 1, 33, ed, r))
        pp, wt = pidx("Play Pos"), pidx("Wave Touch")
        for c in range(WAVE_COLS):
            r = "%d %d %d %d" % (LX0 + WCW * c, WY, WCW, WH)
            ch.append(strip_entry("wave", "kg_wave.png", 2 * (len(HUES) + 2) * WAVE_LV, "Parameter %d" % pidx("Wave %d" % (c + 1)),
                                  r))
            ch.append(entry("head", "Image", image("kg_head.png"), r, inval=when(c, WAVE_COLS + 1, pp)))
            ch.append(radio("touch", "kg_none_col.png", "kg_none_col.png", c + 1, WAVE_COLS + 1, wt, r))
        return ch
    if kind == "chopedit":
        # the display: the cut's info, the loop's; the whole loop (a touch: that slice edited), the slice edited close up
        # (its start and end markers, the playhead; a touch moves the marker nearest); the keys under it
        ed, wt, ct = pidx("Edit Slice"), pidx("Wave Touch"), pidx("Cut Touch")
        zs, ze, zp = pidx("Zoom Start"), pidx("Zoom End"), pidx("Zoom Pos")
        ch.append(entry("panel", "Image", image("kg_edit_panel.png"), "13 44 1254 252"))
        ch.append(entry("cut", "Label", label("Value", style(21, AMB_T, weight="Bold", case="Original"),
                                              "Parameter %d" % pidx("Cut Info")), "32 48 620 32"))
        ch.append(entry("loop", "Label", label("Value", style(17, MUTED, "right verticallyCentred", "Bold", case="Original"),
                                               "Parameter %d" % pidx("Loop Info")), "660 48 588 32"))
        ch.append(text_entry("l1", "LOOP", "%d %d 44 %d" % (20, EOY, EOH), 13, FAINT, weight="Bold"))
        ch.append(text_entry("l2", "ZOOM", "%d %d 44 %d" % (20, ZY, ZH), 13, FAINT, weight="Bold"))
        for c in range(WAVE_COLS):
            r = "%d %d %d %d" % (EOX + WCW * c, EOY, WCW, EOH)
            ch.append(strip_entry("wave", "kg_wave_s.png", 2 * (len(HUES) + 2) * WAVE_LV,
                                  "Parameter %d" % pidx("Wave %d" % (c + 1)), r))
            ch.append(radio("touch", "kg_none_col.png", "kg_none_col.png", c + 1, WAVE_COLS + 1, wt, r))
        for c in range(ZOOM_COLS):
            r = "%d %d %d %d" % (ZX + ZCW * c, ZY, ZCW, ZH)
            ch.append(strip_entry("zoom", "kg_zoom.png", 2 * 3 * ZOOM_LV, "Parameter %d" % pidx("Zoom %d" % (c + 1)), r))
            ch.append(entry("head", "Image", image("kg_zhead.png"), r, inval=when(c, ZOOM_COLS + 1, zp)))
        for c in range(ZOOM_COLS):
            x = ZX + ZCW * c
            ch.append(entry("start", "Image", image("kg_mark_a.png"), "%d %d 26 %d" % (x - 1, ZY - 10, ZH + 20),
                            inval=when(c, ZOOM_COLS + 1, zs)))
            ch.append(entry("end", "Image", image("kg_mark_z.png"), "%d %d 26 %d" % (x - 24, ZY - 10, ZH + 20),
                            inval=when(c, ZOOM_COLS + 1, ze)))
        for c in range(ZOOM_COLS):
            ch.append(radio("ztouch", "kg_none_z.png", "kg_none_z.png", c + 1, ZOOM_COLS + 1, ct,
                            "%d %d %d %d" % (ZX + ZCW * c, ZY, ZCW, ZH)))
        ch.append(text_entry("hint", "TOUCH A SLICE ON THE LOOP ABOVE, OR TURN EDIT SLICE (Q5)",
                             "%d %d %d 40" % (ZX, ZY + ZH // 2 - 20, ZCW * ZOOM_COLS), 22, TEXT,
                             "horizontallyCentred verticallyCentred", "Bold", inval=when(0, 33, ed)))
        x = 23
        for nm, param, bw, txt in (("prev", "Prev Slice", 56, None), ("next", "Next Slice", 56, None),
                                   ("hear", "Hear Slice", 112, "HEAR"), (None, None, 16, None),
                                   ("split", "Split", 132, "SPLIT"), ("merge", "Merge", 132, "MERGE"),
                                   ("snap", "Snap To Hit", 150, "SNAP HIT"), ("auto", "Auto Chop", 172, "AUTO CHOP"),
                                   ("undo", "Cut Undo", 112, "UNDO")):
            if nm:
                ch.append(push(nm, pidx(param), "%d 300 %d 44" % (x, bw), "kg_cb_%s_off.png" % nm, txt, 15))
            x += bw + 8
        ch.append(text_entry("tip", "TOUCH THE ZOOM: A MARKER MOVES", "%d 300 %d 44" % (x + 4, 1262 - x - 4), 12,
                             FAINT, "right verticallyCentred", "Bold"))
        return ch
    if kind == "editsheet":                     # (under the slots)
        return [entry("sheet", "Image", image("kg_editor.png"), "13 240 1254 364")]
    if kind == "editbar":
        return editor_bar(pidx, ["RangedEnabling/1/32/33/Parameter %d" % pidx("Edit Slice")], y=246)
    if kind == "edithint":
        ed = pidx("Edit Slice")
        inval = ["IndexedEnabling/0/33/Parameter %d" % ed]
        ch.append(text_entry("t1", "HOLD A SLICE PAD (BANKS B AND C) OR TOUCH THE WAVE", "40 330 1200 44", 30, TEXT,
                             "horizontallyCentred verticallyCentred", "Bold", inval=inval))
        ch.append(text_entry("t2", "THAT SLICE'S EFFECT, FILTER AND HOW ITS PAD REPEATS IT (LENGTH, PITCH, REVERSE, DECAY)",
                             "40 382 1200 32", 19, MUTED, "horizontallyCentred verticallyCentred", inval=inval))
        ch.append(text_entry("t3", "ON THE Q-LINKS WHILE YOU HOLD IT. ITS START AND END: F1 AGAIN > EDIT",
                             "40 414 1200 32", 19, MUTED, "horizontallyCentred verticallyCentred", inval=inval))
        ch.append(push("next", pidx("Next Slice"), "614 470 52 32", "kg_eb_next_off.png", inval=inval))
        return ch
    if kind == "browser":
        # the folder's rows (a touch: selected; again: open / load), the folder, the last message; UP, the pages, HEAR, LOAD
        hi, rt = pidx("Browse Hi"), pidx("Browse Row")
        ch.append(entry("panel", "Image", image("kg_browser.png"), "13 44 940 560"))
        ch.append(entry("path", "Label", label("Value", style(17, MUTED, weight="Bold", case="Original"),
                                               "Parameter %d" % pidx("Browse Path")), "32 48 520 34"))
        ch.append(entry("info", "Label", label("Value", style(16, CYA_T, "right verticallyCentred", "Bold", case="Original"),
                                               "Parameter %d" % pidx("Browse Info")), "560 48 376 34"))
        for r in range(10):
            y = 90 + 44 * r
            rect = "23 %d 920 42" % y
            ch.append(entry("sel", "Image", image("kg_brrow_sel.png"), rect, inval=when(r + 1, 11, hi)))
            kd = pidx("Browse Kind %d" % (r + 1))
            ch.append(entry("dir", "Image", image("kg_ic_dir.png"), "36 %d 28 28" % (y + 7), inval=when(1, 3, kd)))
            ch.append(entry("wav", "Image", image("kg_ic_wav.png"), "36 %d 28 28" % (y + 7), inval=when(2, 3, kd)))
            ch.append(entry("name", "Label", label("Value", style(19, TEXT, weight="SemiBold", case="Original"),
                                                   "Parameter %d" % pidx("Browse %d" % (r + 1))), "76 %d 860 42" % y))
            ch.append(radio("row", "kg_none_row.png", "kg_none_row.png", r + 1, 11, rt, rect))
        x = 23
        for nm, param, bw, txt in (("up", "Folder Up", 120, "< BACK"), ("pgup", "Page Up", 64, None),
                                   ("pgdn", "Page Down", 64, None), ("hear", "Hear File", 130, "HEAR"),
                                   ("load", "Load", 220, "OPEN / LOAD")):
            ch.append(push(nm, pidx(param), "%d 546 %d 48" % (x, bw), "kg_bb_%s_off.png" % nm, txt, 16,
                           INK if nm == "load" else LIGHT))
            x += bw + 10
        ch.append(entry("page", "Label", label("Value", style(15, FAINT, "right verticallyCentred", "Bold"),
                                               "Parameter %d" % pidx("Browse Page")), "668 540 272 30"))
        ch.append(text_entry("next", "A LOOP IS CUT ON ITS HITS: F1 > EDIT", "668 568 272 26", 12, CYA_T,
                             "right verticallyCentred", "Bold"))
        return ch
    if kind == "ordergrid":
        return order_grid(pidx)
    if kind == "padgrid":
        return pad_grid(pidx)
    if kind == "repgrid":
        return rep_grid(pidx)
    if kind == "seqgrid":
        return seq_grid(pidx)
    if kind == "fxchain":
        return fx_chain(pidx)
    if kind == "userhelp":                     # (the slots' last row, under the hat and the clap)
        ch.append(entry("panel", "Image", image("kg_panel_row.png"), "655 468 614 128"))
        ch.append(text_entry("u1", "YOUR .WAV: K-GLITCH/BREAKS, K-GLITCH/SAMPLES", "678 478 570 32", 19, CYA_T, weight="Bold"))
        ch.append(text_entry("u2", "AT THE DRIVE'S ROOT, 16 EACH. TEMPO IN THE NAME:", "678 514 570 32", 18, TEXT))
        ch.append(text_entry("u3", "\"AMEN 172.WAV\". NEW FILES: LOAD THE PLUGIN AGAIN", "678 548 570 32", 18, TEXT))
    elif kind == "dubhelp":
        ch.append(entry("panel", "Image", image("kg_panel2.png"), "663 45 598 559"))
        ch.append(text_entry("title", "DUB AND FILTER PADS", "690 60 540 40", 28, AMB_T, weight="Bold"))
        for i, s in enumerate(["DUB (PAD A11): ECHO THROW ON THE TEMPO", "FILTER (PAD A10): SWEEP THROW",
                               "DJ FILTER: LP < OFF > HP, THE WHOLE BREAK", "FX WET: THE CHAIN AGAINST THE DRY BREAK"]):
            ch.append(text_entry("tip", s, "690 %d 560 30" % (120 + 40 * i), 19, TEXT))
    elif kind == "bankpads":
        bank = pidx("Glitch Bank")
        ch.append(entry("panel", "Image", image("kg_panel2.png"), "663 45 598 559"))
        ch.append(text_entry("title", "PAD BANK E = THE GLITCH BANK", "690 56 540 36", 23, AMB_T, weight="Bold"))
        ch.append(text_entry("sub", "HOLD A PAD: ITS EFFECT ON THE BREAK", "690 90 540 28", 16))
        names = KGC_NAMES
        for b in range(3):
            inv = ["IndexedEnabling/%d/3/Parameter %d" % (b, bank)]
            for n in range(16):
                row, colm = 3 - n // 4, n % 4
                x, y = 682 + colm * 142, 126 + row * 118
                ch.append(entry("cell", "Image", image("kg_cell_a.png"), "%d %d 136 108" % (x, y), inval=inv))
                ch.append(text_entry("num", "E%02d" % (n + 1), "%d %d 120 26" % (x + 10, y + 6), 15, MUTED, inval=inv))
                ch.append(text_entry("fx", names[b * 16 + n + 1], "%d %d 124 60" % (x + 6, y + 36), 17, TEXT,
                                     "horizontallyCentred verticallyCentred", "Bold", inval=inv))
    elif kind == "resample":                     # RESAMPLE: K-GLITCH's output into a .wav (a press: REC, again: STOP)
        ch.append(entry("panel", "Image", image("kg_panel_rec.png"), "983 346 278 257"))
        ch.append(text_entry("t", "RESAMPLE: ANY LENGTH", "1001 354 242 30", 19, AMB_T, weight="Bold"))
        ch.append(push("rec", pidx("Resample"), "1001 388 242 72", "kg_rec_off.png", "REC / STOP", 22))
        ch.append(entry("lit", "Image", image("kg_rec_led.png"), "1225 361 18 18",       # (lit while it records)
                        inval=["RangedEnabling/1/989/1000/Parameter %d" % pidx("Rec Info")]))
        ch.append(entry("info", "Label", label("Value", style(17, AMB_T, "horizontallyCentred verticallyCentred", "Bold",
                                                         case="Original"), "Parameter %d" % pidx("Rec Info")),
                        "993 466 258 40"))
        ch.append(text_entry("h1", "WHAT K-GLITCH PLAYS, 24-BIT", "993 510 258 26", 15, MUTED,
                             "horizontallyCentred verticallyCentred"))
        ch.append(text_entry("h2", "K-GLITCH/EXPORTS/RESAMPLE", "993 536 258 26", 15, MUTED,
                             "horizontallyCentred verticallyCentred"))
        ch.append(text_entry("h3", "THEN LOAD IT: F1 > SAMPLE", "993 562 258 26", 15, MUTED,
                             "horizontallyCentred verticallyCentred"))
    elif kind == "capture":                      # CAPTURE: a press arms it, the take from the next bar line
        ci = pidx("Cap Info")
        ch.append(entry("panel", "Image", image("kg_panel_cap.png"), "13 45 930 559"))
        ch.append(text_entry("t", "CAPTURE", "40 58 400 44", 30, AMB_T, weight="Bold"))
        ch.append(text_entry("s", "WHAT K-GLITCH PLAYS, RECORDED IN TIME, BECOMES YOUR LOOP", "40 100 880 30", 17, TEXT))
        ch.append(push("cap", pidx("Capture"), "40 146 400 110", "kg_cap_off.png", "CAPTURE", 36))
        ch.append(entry("rec", "Image", image("kg_rec_led.png"), "441 192 18 18",          # (red while it records)
                        inval=["RangedEnabling/1/299/1000/Parameter %d" % ci]))
        ch.append(entry("arm", "Image", image("kg_arm_led.png"), "441 192 18 18",          # (cyan while armed)
                        inval=["RangedEnabling/300/300/1000/Parameter %d" % ci]))
        ch.append(entry("info", "Label", label("Value", style(26, AMB_T, "horizontallyCentred verticallyCentred", "Bold",
                                                         case="Original"), "Parameter %d" % ci), "460 146 460 110"))
        lines = [("1", "CAPTURE LEN: 1, 2 OR 4 BARS.  CAPTURE TO: THE LOOP + A .WAV, OR THE .WAV ONLY"),
                 ("2", "PRESS CAPTURE: THE TAKE STARTS ON THE MPC'S NEXT BAR (MPC STOPPED: AT ONCE)"),
                 ("3", "PLAY: THE PADS AND THEIR REPEATS, THE GLITCHES, THE FX. ALL OF IT IS RECORDED"),
                 ("4", "THEN IT IS THE LOOP: CUT ON THE GRID, ITS SLICES ON PADS B AND C, TO PLAY AGAIN"),
                 ("", "(DRUM SEQ TURNS OFF: THE KICK AND THE DRUMS ARE IN THE TAKE)"),
                 ("5", "THE .WAV: K-GLITCH/EXPORTS/CAPTURE, TO LOAD IN THE MPC FOR THE SONG")]
        for i, (n, txt) in enumerate(lines):
            y = 286 + 44 * i
            if n:
                ch.append(text_entry("n", n, "40 %d 30 36" % y, 22, AMB_T, weight="Bold"))
            ch.append(text_entry("l", txt, "78 %d 850 36" % y, 18, TEXT if n else MUTED))
        ch.append(text_entry("x", "PRESS AGAIN WHILE ARMED OR RECORDING: CANCELLED.  ANY LENGTH: RESAMPLE, ON THE RIGHT",
                             "40 556 880 30", 13, FAINT, weight="Bold"))
    elif kind == "meters":                       # MIX: the output's peaks, left and right; the limiter's reduction
        top, mh = 96, 312
        for nm, x, img, t in (("l", 1001, "kg_meter.png", "L"), ("r", 1047, "kg_meter.png", "R"),
                              ("gr", 1173, "kg_meter_gr.png", "LIMIT")):
            ch.append(strip_entry(nm, img, 25, "Parameter %d" % pidx({"l": "Meter L", "r": "Meter R", "gr": "Meter GR"}[nm]),
                                  "%d %d 40 %d" % (x, top, mh)))
            ch.append(text_entry(nm + "t", t, "%d %d %d 26" % (x - 20 if t == "LIMIT" else x, top + mh + 6,
                                                                80 if t == "LIMIT" else 40), 17, MUTED,
                                 "horizontallyCentred verticallyCentred", "Bold"))
        for db in (0, -6, -12, -24, -36):          # (the scale: 2 dB a segment, 0 dBFS at the top)
            y = top + mh * (24 - (db + 48) // 2) // 24
            ch.append(text_entry("db", str(db), "1091 %d 40 20" % (y - 4), 14, FAINT,
                                 "horizontallyCentred verticallyCentred", "Bold"))
        for gr in (0, 3, 6, 12):                   # (the limiter's: 0.5 dB a segment, from the top)
            y = top + mh * (gr * 2) // 24
            ch.append(text_entry("gr", "-%d" % gr if gr else "0", "1217 %d 40 20" % (y - 4 if gr else y), 14, FAINT,
                                 "horizontallyCentred verticallyCentred", "Bold"))
    elif kind == "padmap":
        ch.append(entry("panel", "Image", image("kg_panel_slot.png"), "983 45 278 107"))
        ch.append(text_entry("t", "SLICE PADS: F1 > PADS", "1000 60 250 76", 20, AMB_T, weight="Bold"))
    return ch


# ------------------------------------------------------------------------------------------------ the grids --
# ORDER: 2 rows of 16 steps; PADS: banks B and C as 4 x 4 pads; SEQ: the drums' lanes, the glitch lane, its conditions
OX0, OPITCH, OCW, OCH, OY = 37, 75, 69, 60, (106, 204)
PW, PH, PPX, PPY, PY0 = 142, 120, 152, 130, 84
SX0, SPITCH, SCW = 120, 70, 64
SROWS = [(80, 48), (134, 48), (188, 48), (242, 48)]          # the drums' lanes: top, height
SG, SC, SH = (300, 58), (366, 40), (412, 40)                  # the glitch lane, its conditions, its chances
RLH, RMH = 82, 34                                             # REPEAT: a pad's LENGTH (above), its MODE (below)
# REPEAT's LENGTH list (the plugin's REP_LEN): 11 in beats, then 11 in slices; its MODE's: LOOP, PING-PONG, REVERSE, ONE SHOT
REP_LEN_KIND = ["beat"] * 11 + ["slice"] * 11
REP_MODE_COLS = [(64, 74, 88), CYAN, VIOLET, (150, 160, 176)]
PAD_FX_COLS = [None, CYAN, CYAN, CYAN, CYAN, (255, 84, 84), (255, 84, 84), AMBER, AMBER, VIOLET, VIOLET,
               (120, 230, 150), (120, 230, 150), (120, 230, 150), (120, 230, 150), (150, 160, 176), (150, 160, 176),
               (255, 255, 255)]


def cell_comp(img, frames, w, h, text_h, colour=TEXT, overlay="kg menu overlay", name_h=0, vy=0):
    """a grid's cell: a picture following its parameter, its value; a touch lists the choices (or turns it); name_h:
    the parameter's name drawn small in its top left corner (inside the component, so it takes no touch of its own)"""
    tap = [action("Mouse Down", "Show Overlay", "Data", overlay), action("Enter Pressed", "Show Overlay", "Data", overlay)]
    ch = []
    if frames:
        ch.append(strip_entry("bg", img, frames, "Data", "0 0 %d %d" % (w, h)))
    else:
        ch.append(entry("bg", "Image", image(img), "0 0 %d %d" % (w, h)))
    if name_h:
        ch.append(entry("name", "Label", label("Name", style(name_h, MUTED, weight="Bold")),
                        "12 6 %d %d" % (w - 24, name_h + 6)))
    ch.append(entry("value", "Label", label("Value", style(text_h, colour, "horizontallyCentred verticallyCentred", "Bold",
                                                           case="Original")), "2 %d %d %d" % (vy, w - 4, h - vy)))
    ch.append(entry("focus", "Focus", FOCUS, "0 0 %d %d" % (w, h), when="WhenFocussed"))
    return comp(tap, ch)


def grid_defs():
    return [("kg ocell", cell_comp("kg_ocell.png", 66, OCW, OCH, 19)),
            ("kg gcell", cell_comp("kg_gcell.png", 49, SCW, SG[1], 11)),
            ("kg cond", cell_comp("kg_cond.png", 14, SCW, SC[1], 12, SILK)),
            ("kg chance", cell_comp("kg_chance.png", 16, SCW, SH[1], 12, SILK)),
            ("kg pcell", cell_comp("kg_padfx.png", 18, PW, PH, 20, name_h=16, vy=16)),
            ("kg rlen", cell_comp("kg_rlen.png", len(REP_LEN_KIND), PW, RLH, 21, name_h=15, vy=14)),
            ("kg rmode", cell_comp("kg_rmode.png", len(REP_MODE_COLS), PW, RMH, 14)),
            ("kg chip type", chip_component("TYPE", w=278)),
            ("kg chip mix", chip_component("MIX", "kg knob overlay", w=278))]


def at(typ, param, rect, pidx):
    return entry(typ.split()[-1], typ, o(("version", 1), ("handleName", "Data")), rect,
                 [("Data", "Parameter %d" % pidx(param))], focus="Yes")


def order_grid(pidx):
    """the order's 32 steps: each a cell (its slice in its colour; a touch: the list); the step playing lit"""
    ps = pidx("Play Step")
    ch = [entry("panel", "Image", image("kg_grid_panel.png"), "13 44 1254 292"),
          text_entry("t", "THE ORDER: THE SLICE EACH STEP PLAYS", "32 48 700 30", 19, AMB_T, weight="Bold"),
          entry("step", "Label", label("Value", style(19, CYA_T, "right verticallyCentred", "Bold"), "Parameter %d" % ps),
                "1000 48 248 30")]
    for half in range(2):
        for c in range(16):
            n = half * 16 + c + 1
            x, y = OX0 + OPITCH * c, OY[half]
            ch.append(text_entry("n", str(n), "%d %d %d 18" % (x, y - 20, OCW), 13, AMB_T if c % 4 == 0 else FAINT,
                                 "horizontallyCentred verticallyCentred", "Bold"))
            ch.append(entry("lit", "Image", image("kg_ocell_lit.png"), "%d %d %d %d" % (x - 4, y - 4, OCW + 8, OCH + 8),
                            inval=when(n, 33, ps)))
            ch.append(at("kg ocell", "Ord %d" % n, "%d %d %d %d" % (x, y, OCW, OCH), pidx))
    x = 32
    for img, txt in (("kg_key_own.png", "--  THE LOOP'S OWN"), ("kg_key_rest.png", "REST"), ("kg_key_b.png", "A SLICE (B)"),
                     ("kg_key_c.png", "A SLICE (C)"), ("kg_key_rev.png", "REVERSED")):
        ch.append(entry("key", "Image", image(img), "%d 288 22 14" % x))
        ch.append(text_entry("k", txt, "%d 280 220 30" % (x + 30), 13, MUTED, weight="Bold"))
        x += 44 + 9 * len(txt)
    ch.append(text_entry("tip", "TOUCH A STEP: ITS LIST.  THE Q-LINKS: STEPS 1-16", "700 280 548 30", 13, FAINT,
                         "right verticallyCentred", "Bold"))
    return ch


def pad_grid(pidx):
    """banks B and C as the MPC's pads (1 bottom left): each pad's effect (a touch: the list), lit while it sounds,
    cyan while held"""
    ps, hp = pidx("Play Slice"), pidx("Held Slice")
    ch = []
    for b, bank in enumerate("BC"):
        x0 = 23 + b * 634
        ch.append(text_entry("t", "BANK %s  ·  SLICES %d-%d" % (bank, 1 + 16 * b, 16 + 16 * b), "%d 46 400 34" % x0, 19,
                             AMB_T if b == 0 else CYA_T, weight="Bold"))
        for n in range(1, 17):
            k = b * 16 + n
            x, y = x0 + PPX * ((n - 1) % 4), PY0 + PPY * (3 - (n - 1) // 4)
            ch.append(entry("lit", "Image", image("kg_pad_lit.png"), "%d %d %d %d" % (x - 5, y - 5, PW + 10, PH + 10),
                            inval=when(k, 33, ps)))
            ch.append(entry("held", "Image", image("kg_pad_held.png"), "%d %d %d %d" % (x - 5, y - 5, PW + 10, PH + 10),
                            inval=when(k, 33, hp)))
            ch.append(at("kg pcell", "FX %s%02d" % (bank, n), "%d %d %d %d" % (x, y, PW, PH), pidx))
    ch.append(text_entry("tip", "TOUCH A PAD: ITS EFFECT.  HOLD IT: EDITED ON F1 > LOOP", "640 46 617 34", 13, FAINT,
                         "right verticallyCentred", "Bold"))
    return ch


def rep_grid(pidx):
    """banks B and C as the MPC's pads: each one's LENGTH (above; a touch: the list) and MODE (below), lit while it
    sounds, cyan while held"""
    ps, hp = pidx("Play Slice"), pidx("Held Slice")
    ch = []
    for b, bank in enumerate("BC"):
        x0 = 23 + b * 634
        ch.append(text_entry("t", "BANK %s  ·  HOLD A PAD: IT REPEATS" % bank, "%d 46 400 34" % x0, 19,
                             AMB_T if b == 0 else CYA_T, weight="Bold"))
        for n in range(1, 17):
            k = b * 16 + n
            x, y = x0 + PPX * ((n - 1) % 4), PY0 + PPY * (3 - (n - 1) // 4)
            ch.append(entry("lit", "Image", image("kg_pad_lit.png"), "%d %d %d %d" % (x - 5, y - 5, PW + 10, PH + 10),
                            inval=when(k, 33, ps)))
            ch.append(entry("held", "Image", image("kg_pad_held.png"), "%d %d %d %d" % (x - 5, y - 5, PW + 10, PH + 10),
                            inval=when(k, 33, hp)))
            ch.append(at("kg rlen", "Len %s%02d" % (bank, n), "%d %d %d %d" % (x, y, PW, RLH), pidx))
            ch.append(at("kg rmode", "Mode %s%02d" % (bank, n), "%d %d %d %d" % (x, y + PH - RMH, PW, RMH), pidx))
    ch.append(text_entry("tip", "LENGTH ABOVE, MODE BELOW: TOUCH = LIST.  Q-LINKS: BANK B", "640 46 617 34", 13, FAINT,
                         "right verticallyCentred", "Bold"))
    return ch


def seq_grid(pidx):
    """the sequencer seen whole: 16 steps across; the kick, snare, hat and clap (a touch: on / off), the glitch lane (a
    touch: the list), each glitch step's condition and chance; the step playing lit down the grid"""
    bs = pidx("Bar Step")
    ch = [entry("panel", "Image", image("kg_seq_panel.png"), "13 44 1254 414")]
    for c in range(16):
        x = SX0 + SPITCH * c
        ch.append(entry("col", "Image", image("kg_sq_col.png"), "%d 76 %d 380" % (x - 3, SCW + 6), inval=when(c + 1, 17, bs)))
        ch.append(entry("num", "Image", image("kg_sq_num.png"), "%d 50 %d 22" % (x, SCW), inval=when(c + 1, 17, bs)))
        ch.append(text_entry("n", str(c + 1), "%d 50 %d 22" % (x, SCW), 13, TEXT if c % 4 == 0 else FAINT,
                             "horizontallyCentred verticallyCentred", "Bold"))
    for (name, letter, col), (y, h) in zip(SEQ_LANES, SROWS):
        ch.append(entry("led", "Image", image("kg_led_%s.png" % letter.lower()), "26 %d 12 12" % (y + h // 2 - 6)))
        ch.append(text_entry("lane", name, "44 %d 72 %d" % (y, h), 15, SILK, weight="Bold"))
        for c in range(16):
            p = pidx("%s %d" % (letter, c + 1))
            ch.append(entry("step", "Button", o(("version", 2), ("onImage", "kg_sq_%s_on.png" % letter.lower()),
                                                ("offImage", "kg_sq_off%s.png" % ("b" if c % 4 == 0 else "")),
                                                ("buttonId", 1), ("numButtonsInGroup", 1), ("handleName", "Parameter %d" % p),
                                                ("gestureBehaviour", "Instant")),
                            "%d %d %d %d" % (SX0 + SPITCH * c, y + 2, SCW, h - 4)))
    for typ, nm, fmt, (y, h) in (("kg gcell", "GLITCH", "Step %d", SG), ("kg cond", "COND", "Cond %d", SC),
                                 ("kg chance", "CHANCE", "Chance %d", SH)):
        ch.append(text_entry("lane", nm, "26 %d 90 %d" % (y, h), 15 if nm == "GLITCH" else 13,
                             AMB_T if nm == "GLITCH" else MUTED, weight="Bold"))
        for c in range(16):
            ch.append(at(typ, fmt % (c + 1), "%d %d %d %d" % (SX0 + SPITCH * c, y, SCW, h), pidx))
    ch.append(text_entry("tip", "TOUCH A STEP.  THE Q-LINKS: THE GLITCH OF STEPS 1-16", "26 462 600 30", 13, FAINT,
                         weight="Bold"))
    x = 660
    for nm, param, txt in (("clear", "Clear Lane", "CLEAR GLITCH"), ("undo", "Undo Lane", "UNDO"),
                           ("rand", "Random Lane", "RANDOM GLITCH")):
        bw = 120 + 6 * len(txt) // 2
        ch.append(push(nm, pidx(param), "%d 462 %d 32" % (x, bw), "kg_sb_%d.png" % bw, txt, 12))
        x += bw + 8
    return ch


def fx_chain(pidx):
    """the chain's four slots side by side, as a rack: each one's effect (a touch: the list), ON, MIX, what A B C do"""
    ch = [entry("panel", "Image", image("kg_fx_panel.png"), "13 44 1254 148")]
    for k in range(4):
        x = GX[k]
        ti = pidx("FX%d Type" % (k + 1))
        ch.append(text_entry("t", "SLOT %d" % (k + 1), "%d 50 120 26" % x, 15, AMB_T, weight="Bold"))
        ch.append(entry("on", "Button", o(("version", 2), ("onImage", "kg_fxon_on.png"), ("offImage", "kg_fxon_off.png"),
                                          ("buttonId", 1), ("numButtonsInGroup", 1),
                                          ("handleName", "Parameter %d" % pidx("FX%d On" % (k + 1))),
                                          ("gestureBehaviour", "Instant")), "%d 48 64 30" % (x + 214)))
        ch.append(text_entry("on", "ON", "%d 48 36 30" % (x + 176), 13, TEXT, "right verticallyCentred", "Bold"))
        ch.append(at("kg chip type", "FX%d Type" % (k + 1), "%d 82 278 32" % x, pidx))
        ch.append(at("kg chip mix", "FX%d Mix" % (k + 1), "%d 118 278 32" % x, pidx))
        for t, abc in enumerate(FX_ABC):
            line = "   ".join("%s %s" % (l, v) for l, v in zip("ABC", abc[:3]) if v) if t else abc[0]
            ch.append(text_entry("abc", line, "%d 154 290 30" % x, 12, MUTED, weight="Bold",
                                 inval=["IndexedEnabling/%d/%d/Parameter %d" % (t, len(FX_ABC), ti)]))
        if k < 3:
            ch.append(text_entry("arrow", ">", "%d 82 30 32" % (x + 284), 22, AMB_T, "horizontallyCentred verticallyCentred",
                                 "Bold"))
    return ch


def grid_pngs(out):
    """the grids' pictures"""
    glass(1254, 292, 14).save(out / "kg_grid_panel.png", optimize=True)
    glass(1254, 414, 14).save(out / "kg_seq_panel.png", optimize=True)
    glass(1254, 148, 14).save(out / "kg_fx_panel.png", optimize=True)

    def lit_cell(w, h, col, r):
        """a cell under glass, lit in its colour (None: dark)"""
        im = Image.new("RGBA", (w * SS, h * SS), (0, 0, 0, 0))
        d = ImageDraw.Draw(im)
        if col is None:
            rr(d, [0, 0, w * SS - 1, h * SS - 1], r * SS, fill=(22, 27, 34, 255), outline=(40, 47, 58, 255), width=SS)
        else:
            mask = Image.new("L", (w * SS, h * SS), 0)
            rr(ImageDraw.Draw(mask), [0, 0, w * SS - 1, h * SS - 1], r * SS, fill=255)
            im.paste(vgrad(w * SS, h * SS, mix(col, (0, 0, 0), 0.35), mix(col, (0, 0, 0), 0.62)), (0, 0), mask)
            d = ImageDraw.Draw(im)
            rr(d, [0, 0, w * SS - 1, h * SS - 1], r * SS, outline=mix(col, (255, 255, 255), 0.2) + (255,), width=SS)
        return down(im, (w, h))

    def strip(path, w, h, cols, r=8):
        st = Image.new("RGBA", (w, h * len(cols)), (0, 0, 0, 0))
        for f, c in enumerate(cols):
            st.paste(lit_cell(w, h, c, r), (0, f * h))
        st.save(path, optimize=True)

    own, rest, rev = (64, 74, 88), (14, 16, 20), VIOLET
    strip(out / "kg_ocell.png", OCW, OCH, [None, rest] + [AMBER] * 16 + [CYAN] * 16 + [rev] * 32)
    for nm, c in (("own", None), ("rest", rest), ("b", AMBER), ("c", CYAN), ("rev", rev)):
        lit_cell(22, 14, c, 3).save(out / ("kg_key_%s.png" % nm), optimize=True)
    strip(out / "kg_gcell.png", SCW, SG[1], [None] + [GLITCH_COLS[i // 16] for i in range(48)])
    strip(out / "kg_cond.png", SCW, SC[1], [None] + [AMBER] * 13, r=6)
    strip(out / "kg_chance.png", SCW, SH[1], [None] + [mix(CYAN, (40, 50, 60), i / 18) for i in range(15)], r=6)
    pads = Image.new("RGBA", (PW, PH * len(PAD_FX_COLS)), (0, 0, 0, 0))
    for f, c in enumerate(PAD_FX_COLS):        # a pad; with an effect, its strip of light in the effect's colour
        im = rubber(PW, PH, False, r=12, inset=3)
        if c:
            d = ImageDraw.Draw(im)
            rr(d, [14 * SS, 10 * SS, (PW - 14) * SS, 14 * SS], 2 * SS, fill=c + (255,))
            rr(d, [10 * SS, 6 * SS, (PW - 10) * SS, 18 * SS], 6 * SS, fill=c + (60,))
        pads.paste(down(im, (PW, PH)), (0, f * PH))
    pads.save(out / "kg_padfx.png", optimize=True)
    rl = Image.new("RGBA", (PW, RLH * len(REP_LEN_KIND)), (0, 0, 0, 0))
    for f, kind in enumerate(REP_LEN_KIND):    # REPEAT: a pad's top; in beats, its strip of light amber
        im = rubber(PW, RLH, False, r=12, inset=3)
        c = AMBER if kind == "beat" else (150, 160, 176)
        d = ImageDraw.Draw(im)
        rr(d, [14 * SS, (RLH - 12) * SS, (PW - 14) * SS, (RLH - 9) * SS], 2 * SS, fill=c + (255,))
        rl.paste(down(im, (PW, RLH)), (0, f * RLH))
    rl.save(out / "kg_rlen.png", optimize=True)
    strip(out / "kg_rmode.png", PW, RMH, REP_MODE_COLS, r=9)

    def glow(path, w, h, col, r, a=90):
        im = Image.new("RGBA", (w * SS, h * SS), (0, 0, 0, 0))
        d = ImageDraw.Draw(im)
        rr(d, [0, 0, w * SS - 1, h * SS - 1], r * SS, fill=col + (a,))
        rr(d, [SS, SS, w * SS - SS, h * SS - SS], r * SS, outline=col + (255,), width=2 * SS)
        down(im, (w, h)).save(path, optimize=True)

    glow(out / "kg_ocell_lit.png", OCW + 8, OCH + 8, (255, 255, 255), 10)
    glow(out / "kg_pad_lit.png", PW + 10, PH + 10, (255, 255, 255), 16, 110)
    glow(out / "kg_pad_held.png", PW + 10, PH + 10, CYAN, 16, 130)
    col = Image.new("RGBA", (SCW + 6, 380), (255, 255, 255, 26))
    ImageDraw.Draw(col).rectangle([0, 0, SCW + 5, 379], outline=(255, 255, 255, 90))
    col.save(out / "kg_sq_col.png", optimize=True)
    down(rubber(SCW, 22, True, AMBER, r=9, inset=1), (SCW, 22)).save(out / "kg_sq_num.png", optimize=True)
    for name, letter, c in SEQ_LANES:
        down(rubber(SCW, 44, True, c, r=7, inset=2), (SCW, 44)).save(out / ("kg_sq_%s_on.png" % letter.lower()),
                                                                     optimize=True)
        led = Image.new("RGBA", (12 * SS, 12 * SS), (0, 0, 0, 0))
        ImageDraw.Draw(led).ellipse([SS, SS, 11 * SS, 11 * SS], fill=c + (255,))
        down(led, (12, 12)).save(out / ("kg_led_%s.png" % letter.lower()), optimize=True)
    down(rubber(SCW, 44, False, r=7, inset=2), (SCW, 44)).save(out / "kg_sq_off.png", optimize=True)
    im = rubber(SCW, 44, False, r=7, inset=2)
    rr(ImageDraw.Draw(im), [10 * SS, 6 * SS, (SCW - 10) * SS, 8 * SS], SS, fill=(150, 156, 166, 255))
    down(im, (SCW, 44)).save(out / "kg_sq_offb.png", optimize=True)
    for txt in ("CLEAR GLITCH", "UNDO", "RANDOM GLITCH"):
        bw = 120 + 6 * len(txt) // 2
        button(out / ("kg_sb_%d.png" % bw), bw, 32, False, r=8)
    for st in (False, True):
        pill(out / ("kg_fxon_%s.png" % ("on" if st else "off")), 64, 30, st)


KGC_NAMES = ["OFF", "STUTTER", "REPEAT 1/8", "REPEAT 1/4", "REVERSE X", "SKIP", "HALF TIME", "DOUBLE", "PITCH MAD",
             "SCRATCH", "BACKSPIN", "SHUFFLE", "GATE X", "MICRO", "TRIPLET", "TAPE STOP", "CHAOS",
             "LOOP DESTROY", "STUTTER X", "GLITCH", "SCRATCH X", "REVERSE XX", "PITCH MAD X", "GATE XX", "FILTER CHAOS",
             "BEAT REPEAT", "BEAT SKIP", "MICRO STUT", "TIME STRETCH", "RING MOD", "FUZZ", "RANDOMIZER", "TOTAL CHAOS",
             "RND STUTTER", "RND BAR", "RND FILL", "ROLL UP", "SKIP 8TH", "STAMMER", "GATE 8", "GATE 16", "GATE 3-3-2",
             "GATE RAMP", "REV BEAT", "REV OFFBEAT", "SCRATCH BAR", "SCRATCH CUT", "TAPE STOP B", "HALF TIME B"]

if __name__ == "__main__":
    main()
