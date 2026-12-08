#!/usr/bin/env python3
# SPDX-License-Identifier: MPL-2.0
"""K-GLITCH for MPC: the touch UI (Plugin Skins/TUI.json, Q-Links.json and their pictures), K-GLITCH's RIBBON look.

    vst/tools/make_skin.py --params vst/build/params.json --out ".../Plugin Skins"

params.json is the SDK host simulator's dump of the plugin (each parameter's index, name, kind and choices): the pages
below name parameters as the plugin names them, so a renamed or moved parameter fails here, not on the MPC.
The format is the MPC's scripted UI (vst/sdk docs: ui-reference): eight pages on the function keys, each pressed again
for its next sub-page; the 16 Q-Links follow the page shown, each one next to the control it turns. Pillow draws the
pictures (knob film strips, panels, the step pads, the header); the MPC draws the text in its own fonts.
"""
import argparse
import json
import math
import sys
from pathlib import Path

from PIL import Image, ImageDraw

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
BUTTONS = {"Clear Lane", "Undo Lane", "Random Lane", "Ord Random", "Ord Undo", "Ord Clear", "Export MIDI", "Export Slices"}
BI |= {"Pad Pitch"}
# the player's own sounds: their names are the files found when the plugin loads, so no fixed list on the skin (the MPC
# shows the plugin's own text; the knob runs through the 17 places)
USER = {"User Break", "Snare Smp", "Hat Smp", "Clap Smp"}

PAGES = []
ER = [(0, 0), (288, 100), (393, 100), (498, 100)]   # (the slice editor's rows: top, height; SLOT_HE below)
# the order's choices (the plugin's: "--" the loop's own slice, REST, a slice, a slice backwards)
ORD_CHOICES = ["--", "REST"] + [str(k) for k in range(1, 33)] + ["%d REV" % k for k in range(1, 33)]
# what the plugin writes for CHOP's display, never a control
DISPLAY = ["Loop Info", "Play Pos", "Play Slice", "Play Step", "Bar Step", "Slice Count", "Held Slice"] + \
          ["Wave %d" % c for c in range(1, 65)] + ["Browse Path", "Browse Info", "Browse Page", "Browse Hi"] + \
          ["Browse %d" % r for r in range(1, 11)] + ["Browse Kind %d" % r for r in range(1, 11)]
WAVE_COLS, WAVE_LV = 64, 14
# the wave's colours (the plugin's): the loop's own six, by where a column's energy lies (lows red, mids green, highs
# blue, as the FM-1's RGB strip), then the slice playing (white) and the slice edited (amber)
HUES = [(255, 74, 64), (255, 196, 60), (84, 232, 118), (72, 222, 255), (92, 124, 255), (226, 96, 255)]
# the slice editor's controls (a slice touched on the wave): its effect (amber), how its pad plays it (cyan)
SLICE_FX_ROW = [("Slice FX", "menu e"), ("FX Amount", "knob e"), ("FX Tone", "knob e"), ("Slice Level", "knob e")]
SLICE_FLT_ROW = [("Slice Filter", "menu e vi"), ("Slice Cutoff", "knob e vi"), ("Slice Res", "knob e vi"),
                 ("Slice Preset", "menu e")]
SLICE_PAD_ROW = [("Pad Length", "menu e cy"), ("Pad Pitch", "bi e cy"), ("Pad Mode", "menu e cy"), ("Pad Decay", "knob e cy")]


def page(fk, name, sub, cols, extra=None, qdir="Column", slots_when=None, rows=None):
    """slots_when: "open", the page's slots shown only while the slice editor is open; rows: the slots' tops and height
    by row (the slice editor's are lower and shorter)"""
    PAGES.append(dict(fk=fk, name=name, sub=sub, cols=cols, extra=extra or [], qdir=qdir, slots_when=slots_when, rows=rows))


# CHOP (F1): the loop as it plays; its order; the glitch lane's steps; each pad's effect; the pads' map
# LOOP: the wave and, under it, the slice editor always there: a slice touched on the wave, or its pad held, is edited on
# the Q-Links: its effect (Q9-12), its filter (Q5-8), how its pad plays it (Q1-4: repeat length, pitch, mode, decay)
page(0, "CHOP", "LOOP", [[None, SLICE_FX_ROW[c], SLICE_FLT_ROW[c], SLICE_PAD_ROW[c]] for c in range(4)],
     extra=["loopview", "editsheet", "editbar", "edithint"], slots_when="open", rows=ER)
# SAMPLE: the drives' folders and .wav files; a touch selects, a touch again opens or loads (as a break or a drum's one-shot)
page(0, "CHOP", "SAMPLE", [[None] * 4, [None] * 4, [None] * 4, ["Browse", "Load To", "Auto Hear", "User Break"]],
     extra=["browser"])
page(0, "CHOP", "SETUP", [["User Break", "Order On", "Break Lvl", "Loop Play"], ["Slices", "Ord Random", "Pitch", "Velocity"],
                          ["Chop Mode", "Ord Undo", "Key Snap", "Export MIDI"], ["Chop REC", "Ord Clear", "Master", "Export Slices"]])
page(0, "CHOP", "ORD 1-16", [[("Ord %d" % (r * 4 + c + 1), "menu") for r in range(4)] for c in range(4)], extra=["ordlamps:1"])
page(0, "CHOP", "ORD 17-32", [[("Ord %d" % (r * 4 + c + 17), "menu") for r in range(4)] for c in range(4)],
     extra=["ordlamps:17"])
page(0, "CHOP", "STEP FX", [[("Step %d" % (r * 4 + c + 1), "menu") for r in range(4)] for c in range(4)], extra=["lanelamps"])
# (as the pads lie: pad 1 bottom left, 13-16 the top row)
page(0, "CHOP", "FX BANK B", [[("FX B%02d" % ((3 - r) * 4 + c + 1), "menu") for r in range(4)] for c in range(4)],
     extra=["padlamps:0"])
page(0, "CHOP", "FX BANK C", [[("FX C%02d" % ((3 - r) * 4 + c + 1), "menu") for r in range(4)] for c in range(4)],
     extra=["padlamps:16"])
page(0, "CHOP", "MAP", [["Drum Seq", "Glitch REC", "Status", "Master"], [None] * 4, [None] * 4, [None] * 4], extra=["padmap_big"])
page(1, "MAIN", "PLAY", [["Break", "Sound", "Pitch", "Pitch Mode"], ["Gate", "Swing", "Key Snap", "Half Time"],
                         ["Glitch Bank", "Glitch Amt", "Density", "Glitch Lane"], ["DJ Filter", "FX Wet", "Break Lvl", "Master"]])
page(1, "MAIN", "MIX", [["Kick Vol", "Drums Vol", "Duck", "Duck Rel"], ["Drums Path", "Drum Filter", "Drum Flt", "Drum Seq"],
                        ["Break Lvl", "FX Wet", "Master", "Status"], [None, None, None, None]], extra=["padmap"])
page(1, "MAIN", "USER", [["User Break", "Break", "Pitch", "Break Lvl"], ["Snare Smp", "Snare S.Tune", "Snare S.Fade", "Drums Vol"],
                         ["Hat Smp", "Hat S.Tune", "Hat S.Fade", None], ["Clap Smp", "Clap S.Tune", "Clap S.Fade", None]],
     extra=["userhelp"])
page(2, "GLITCH", "LIVE", [["Glitch Bank", "Glitch Amt", "Density", "Glitch Lane"],
                           ["Glitch REC", "Clear Lane", "Undo Lane", "Random Lane"], [None] * 4, [None] * 4],
     extra=["bankpads"])
page(2, "GLITCH", "STEPS", [[("Step %d" % (r * 4 + c + 1), "menu") for r in range(4)] for c in range(4)])
page(2, "GLITCH", "COND", [[("Cond %d" % (r * 4 + c + 1), "menu") for r in range(4)] for c in range(4)])
page(2, "GLITCH", "CHANCE", [[("Chance %d" % (r * 4 + c + 1), "menu") for r in range(4)] for c in range(4)])
page(3, "BREAK", "GEN", [["Complexity", "Anchor", "Rolls", "Fills"], ["Phrase", "Chaos", "Math", "Chaos Rolls"],
                         ["Chaos Seed", "Key Length", "Key Pitch", "Key Mode"], ["Key Decay", "Break", "Half Time", "Key Snap"]])
page(3, "BREAK", "PADS", [["Roll 1 Rate", "Roll 2 Rate", "Roll 3 Rate", "Roll Level"],
                          ["Roll Decay", "Rev Speed", "Half Speed", "Random Amt"],
                          ["Freeze Len", "Freeze Pitch", "Rnd Pitch", "Gate Rate"], ["Gate Len", "Vinyl Stop", "Vinyl Spin", None]])
for k in range(1, 5):
    page(4, "FX", "SLOT %d" % k, [["FX%d Type" % k, "FX%d On" % k, "FX%d Mix" % k, "FX Wet"],
                                  ["FX%d A" % k, "FX%d B" % k, "FX%d C" % k, "DJ Filter"], [None] * 4, [None] * 4],
         extra=["fxhelp:%d" % k])
page(4, "FX", "DUB / FILTER", [["Dub Time", "Dub Fdbk", "Dub Tone", "Dub Mix"], ["Filter Res", "Filter Speed", "DJ Filter", "FX Wet"],
                               [None] * 4, [None] * 4], extra=["dubhelp"])
page(5, "KICK", "KICK", [["Kick Preset", "Kick Vol", "Intensity", "Terror"], ["Terror 2", "Sub Level", "Sub Pitch", "Sub Decay"],
                         ["Sub Tone", "Punch Level", "Punch Pitch", "Punch Decay"], ["Grit Level", "Click Level", "Duck", "Drum Filter"]])
page(6, "DRUMS", "DRUMS", [["Snare Preset", "Snare Level", "Snare Tune", "Snare Decay"],
                           ["Hat Preset", "Hat Level", "Hat Tune", "Hat Decay"],
                           ["Clap Preset", "Clap Level", "Clap Tune", "Clap Decay"], ["Snare Tone", "Hat Tone", "Clap Tone", "Drums Vol"]])
for d, letter in (("KICK", "K"), ("SNARE", "S"), ("HAT", "H"), ("CLAP", "C")):
    page(7, "SEQ", d, [[("%s %d" % (letter, r * 4 + c + 1), "step") for r in range(4)] for c in range(4)], qdir="Column")

# what each FX slot's A, B and C do, by effect (brk_fx.h)
FX_HELP = ["EMPTY: PICK AN EFFECT IN TYPE", "A CUTOFF   B RESONANCE   C LOW / BAND / HIGH", "A BITS   B RATE   C DRIVE",
           "A GAIN   B TONE   C LEVEL", "A AMOUNT   B ATTACK   C RELEASE", "A RATE   B DEPTH   C FEEDBACK",
           "A FREQUENCY   B SPREAD", "A RATE (TEMPO)   B DEPTH   C PAN", "A SIZE   B TONE   C PRE-DELAY   MIX: LEVEL",
           "A TIME (TEMPO)   B FEEDBACK   C TONE   MIX: SEND", "A LOW   B MID   C HIGH   MIX: MID FREQ",
           "A DRIVE   B WARMTH   C WOW", "A LOW   B MID   C HIGH (AMOUNTS)   MIX: PARALLEL", "A DRIVE   B KNEE   C CEILING"]

PAD_NOTES = [  # bank, its four rows top to bottom as the MPC's pads (13-16 on top), and what each pad does
    ("A", "PADS · KICK SN HAT CLAP · KILL"), ("B", "SLICES 1-16"), ("C", "SLICES 17-32"),
    ("D", "D01: THE LOOP WHILE HELD (LOOP PLAY: D01 GATE)"), ("E", "GLITCH (THE BANK'S 16)")]
PADS_A = ["ROLL 1/8", "ROLL 1/16", "ROLL 1/32", "REVERSE", "FREEZE", "HALF", "VINYL", "GATE", "RANDOM", "FILTER", "DUB",
          "KICK", "SNARE", "HAT", "CLAP", "KILL BRK"]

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


def comp(actions, children, colour="0", image="", ignore=False):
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
    return entry(name, "Label", label("Text", style(height, colour, just, weight), "Invalid", text), rect, show="Show",
                 inval=inval)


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


def slot_component(kind, accent="", h=SLOT_H):
    """the reusable slots: knob, bi, menu (film-strip knob + name + value), toggle, button, step; accent "cy" / "vi":
    the cyan / violet ones (the slice editor's pad and filter rows); h: the slice editor's shorter ones"""
    SLOT_H = h
    ky = (h - 84) // 2
    slot_img = "kg_slot%s%s.png" % ("_e" if h != 107 else "", "_" + accent if accent else "")
    tap = [action("Mouse Down", "Q-Link", "Data")]
    ov = {"knob": "kg knob overlay", "bi": "kg knob overlay bi", "menu": "kg menu overlay"}.get(kind)
    if ov:
        tap += [action("Double Click", "Show Overlay", "Data", ov), action("Enter Pressed", "Show Overlay", "Data", ov)]
    ch = []
    if kind in ("knob", "bi", "menu"):
        strip = {"knob": "kg_knob_amb.png", "bi": "kg_knob_bi.png", "menu": "kg_knob_menu.png"}[kind]
        if accent and kind != "bi":
            strip = "kg_knob_%s.png" % accent
        ch.append(entry("panel", "Image", image(slot_img), "0 0 %d %d" % (SLOT_W, SLOT_H)))
        ch.append(entry("knob", "Knob", o(("version", 2), ("knobType", "FilmStrip"), ("filmStrip", strip), ("numFrames", 127),
                                         ("invert", False), ("handleName", "Data")), "10 %d 84 84" % ky))
        ch.append(entry("name", "Label", label("Name", style(18, MUTED)), "104 %d 168 28" % (ky + 1)))
        ch.append(entry("value", "Label", label("Value", style(28 if kind != "menu" else 24, TEXT, weight="Bold",
                                                               case="Original")), "104 %d 170 54" % (ky + 31)))
    elif kind in ("toggle", "button"):
        ch.append(entry("panel", "Image", image(slot_img), "0 0 %d %d" % (SLOT_W, SLOT_H)))
        if kind == "toggle":
            ch.append(entry("name", "Label", label("Name", style(18, MUTED)), "16 12 250 28"))
            ch.append(entry("value", "Label", label("Value", style(30, TEXT, weight="Bold", case="Original")), "16 46 140 50"))
            ch.append(entry("switch", "Button", o(("version", 2), ("onImage", "kg_toggle_on.png"), ("offImage", "kg_toggle_off.png"),
                                                  ("buttonId", 1), ("numButtonsInGroup", 1), ("handleName", "Data"),
                                                  ("gestureBehaviour", "Instant")), "164 52 100 44", focus="No"))
        else:
            ch.append(entry("button", "Button", o(("version", 2), ("onImage", "kg_btn_on.png"), ("offImage", "kg_btn_off.png"),
                                                  ("buttonId", 1), ("numButtonsInGroup", 1), ("handleName", "Data"),
                                                  ("gestureBehaviour", "Instant")), "14 25 250 58", focus="No"))
            ch.append(entry("name", "Label", label("Name", style(22, TEXT, "horizontallyCentred verticallyCentred", "Bold")),
                            "14 25 250 58"))
    elif kind == "step":
        ch.append(entry("pad", "Button", o(("version", 2), ("onImage", "kg_step_on.png"), ("offImage", "kg_step_off.png"),
                                           ("buttonId", 1), ("numButtonsInGroup", 1), ("handleName", "Data"),
                                           ("gestureBehaviour", "Instant")), "4 4 270 99", focus="No"))
        ch.append(entry("name", "Label", label("Name", style(24, TEXT, "horizontallyCentred verticallyCentred", "Bold")),
                        "4 4 270 99"))
    ch.append(entry("focus", "Focus", FOCUS, "0 0 %d %d" % (SLOT_W, SLOT_H), when="WhenFocussed"))
    return comp(tap, ch)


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


def knob_strip(path, col, bipolar=False, frames=127, size=84):
    s = size * SS
    strip = Image.new("RGBA", (size, size * frames), (0, 0, 0, 0))
    a0, a1 = 135.0, 405.0  # PIL angles: 0 = 3 o'clock, clockwise; the arc from 7:30 round to 4:30
    hi = mix(col, (255, 255, 255), 0.35)
    for f in range(frames):
        v = f / (frames - 1)
        im = Image.new("RGBA", (s, s), (0, 0, 0, 0))
        d = ImageDraw.Draw(im)
        m = 7 * SS
        w = 7 * SS
        box = [m, m, s - m, s - m]
        d.arc(box, a0, a1, fill=DIM + (255,), width=w)
        for t in range(11):              # the scale's ticks, just outside the arc
            ang = math.radians(a0 + (a1 - a0) * t / 10)
            c = s / 2
            r0, r1 = s / 2 - 1.5 * SS, s / 2 - 0.2 * SS
            d.line([c + math.cos(ang) * r0, c + math.sin(ang) * r0, c + math.cos(ang) * r1, c + math.sin(ang) * r1],
                   fill=(70, 82, 100, 255), width=SS)
        if bipolar:
            mid = (a0 + a1) / 2
            end = a0 + (a1 - a0) * v
            lo, hi_a = (end, mid) if end < mid else (mid, end)
            if hi_a - lo > 0.5:
                d.arc(box, lo, hi_a, fill=col + (255,), width=w)
        elif v > 0.002:
            d.arc(box, a0, a0 + (a1 - a0) * v, fill=col + (255,), width=w)
        # the end of the arc: a bright dot
        ang = math.radians(a0 + (a1 - a0) * v)
        c = s / 2
        ra = (s - 2 * m) / 2
        if not bipolar or abs(v - 0.5) > 0.004:
            ex, ey = c + math.cos(ang) * ra, c + math.sin(ang) * ra
            d.ellipse([ex - w * 0.62, ey - w * 0.62, ex + w * 0.62, ey + w * 0.62], fill=hi + (255,))
        # the cap: a soft disc, its pointer
        rb = s / 2 - 18 * SS
        d.ellipse([c - rb - SS, c - rb + SS, c + rb + SS, c + rb + 3 * SS], fill=(5, 7, 10, 160))
        d.ellipse([c - rb, c - rb, c + rb, c + rb], fill=(36, 45, 58, 255), outline=EDGE_HI + (255,), width=SS)
        d.ellipse([c - rb * 0.78, c - rb * 0.86, c + rb * 0.78, c + rb * 0.5], fill=(44, 54, 68, 255))
        x0, y0 = c + math.cos(ang) * rb * 0.30, c + math.sin(ang) * rb * 0.30
        x1, y1 = c + math.cos(ang) * rb * 0.86, c + math.sin(ang) * rb * 0.86
        d.line([x0, y0, x1, y1], fill=(236, 241, 247, 255), width=3 * SS)
        strip.paste(down(im, (size, size)), (0, f * size))
    strip.save(path, optimize=True)


def slot_png(path, accent, h=SLOT_H):
    im = card(SLOT_W, h, 12, PANEL_TOP, PANEL, EDGE)
    d = ImageDraw.Draw(im)
    rr(d, [0, 16 * SS, 3 * SS, 38 * SS], int(1.5 * SS), fill=accent + (255,))
    down(im, (SLOT_W, h)).save(path, optimize=True)


def pill(path, w, h, on):
    im = Image.new("RGBA", (w * SS, h * SS), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    rr(d, [0, 0, w * SS - 1, h * SS - 1], h * SS // 2, fill=(AMBER if on else DIM) + (255,))
    r = (h - 10) * SS // 2
    cx = (w * SS - h * SS // 2) if on else h * SS // 2
    cy = h * SS // 2
    d.ellipse([cx - r, cy - r + SS, cx + r, cy + r + SS], fill=(0, 0, 0, 90))
    d.ellipse([cx - r, cy - r, cx + r, cy + r], fill=((255, 247, 238) if on else (150, 162, 178)) + (255,))
    down(im, (w, h)).save(path, optimize=True)


def button(path, w, h, on, col=AMBER, r=10, icon=None):
    if on:
        im = card(w, h, r, mix(col, (255, 255, 255), 0.15), mix(col, (0, 0, 0), 0.15), mix(col, (255, 255, 255), 0.4))
    else:
        im = card(w, h, r, PANEL_HI, (24, 31, 41), EDGE_HI)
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


def step_png(path, on):
    w, h = 270, 99
    if on:
        im = card(w, h, 14, AMBER_HI, AMBER, (255, 214, 170))
    else:
        im = card(w, h, 14, PANEL_TOP, PANEL, EDGE)
        rr(ImageDraw.Draw(im), [12 * SS, (h - 11) * SS, (w - 12) * SS, (h - 7) * SS], 2 * SS, fill=DIM + (255,))
    down(im, (w, h)).save(path, optimize=True)


def header_png(path):
    w, h = 1280, 40
    im = vgrad(w, h, (24, 30, 40), (13, 17, 23))
    d = ImageDraw.Draw(im)
    d.line([0, h - 2, w, h - 2], fill=(30, 38, 50, 255))
    d.line([0, h - 1, w, h - 1], fill=(6, 8, 11, 255))
    d.rectangle([0, h - 2, 196, h - 1], fill=AMBER + (255,))
    # the name, drawn here (the title art's last letter is cut at its edge)
    big = Image.new("RGBA", (190 * SS, 40 * SS), (0, 0, 0, 0))
    bd = ImageDraw.Draw(big)
    f = font(23 * SS)
    x = 0
    for part, col in (("K", (236, 241, 247)), ("-", AMBER), ("GLITCH", (236, 241, 247))):
        bd.text((x, 20 * SS), part, font=f, fill=col + (255,), anchor="lm")
        x += bd.textlength(part, font=f) + 1.5 * SS
    im.alpha_composite(down(big, (190, 40)), (20, 0))
    d.line([206, 9, 206, 31], fill=(44, 54, 68, 255))
    im.save(path, optimize=True)


def track_png(path, w, h=28):
    """the sub-pages' rail in the header"""
    im = Image.new("RGBA", (w * SS, h * SS), (0, 0, 0, 0))
    rr(ImageDraw.Draw(im), [0, 0, w * SS - 1, h * SS - 1], h * SS // 2, fill=(9, 12, 16, 255), outline=(34, 43, 56, 255),
       width=SS)
    down(im, (w, h)).save(path, optimize=True)


def tab_pill_png(path, w, h=24):
    im = Image.new("RGBA", (w * SS, h * SS), (0, 0, 0, 0))
    mask = Image.new("L", (w * SS, h * SS), 0)
    rr(ImageDraw.Draw(mask), [0, 0, w * SS - 1, h * SS - 1], h * SS // 2, fill=255)
    im.paste(vgrad(w * SS, h * SS, AMBER_HI, AMBER), (0, 0), mask)
    down(im, (w, h)).save(path, optimize=True)


def status_png(path):
    w, h = 1280, 22
    im = vgrad(w, h, (16, 20, 27), (11, 14, 19))
    d = ImageDraw.Draw(im)
    d.line([0, 0, w, 0], fill=(34, 43, 56, 255))
    im.save(path, optimize=True)


def panel_png(path, w, h, edge=EDGE, top=(18, 24, 32), bottom=(13, 18, 25)):
    down(card(w, h, 12, top, bottom, edge, s=2), (w, h)).save(path, optimize=True)


def cell_png(path, w, h, col):
    im = card(w, h, 8, PANEL_HI, PANEL, col, edge_w=2)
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


def loop_pngs(out):
    # the loop's panel: the slices' cells named as their pads, the wave's ground with its beats and bars, the colours' key
    w, h = 1254, 192
    ox, oy = 13, 44                       # (the panel's place on the page)
    im = down(card(w, h, 14, (18, 24, 32), (12, 16, 22), EDGE, s=2), (w, h))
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
    # the wave's column: 14 heights in eight colours (the loop's six, the slice playing, the slice edited)
    cw = WCW
    cols = HUES + [(255, 255, 255), AMBER]
    strip = Image.new("RGBA", (cw, WH * len(cols) * WAVE_LV), (0, 0, 0, 0))
    for sh, colour in enumerate(cols):
        light = mix(colour, (255, 255, 255), 0.5)
        for lv in range(WAVE_LV):
            fr = Image.new("RGBA", (cw * SS, WH * SS), (0, 0, 0, 0))
            fd = ImageDraw.Draw(fr)
            if sh >= len(HUES):           # the slice playing / edited: its ground lit too
                fd.rectangle([0, 0, cw * SS, WH * SS], fill=colour + (40 if sh == len(HUES) else 34,))
            hh = max(2 * SS, int(round((lv + 1) / WAVE_LV * (WH - 8) / 2 * SS)))
            mid = WH * SS // 2
            rr(fd, [2 * SS, mid - hh, (cw - 2) * SS, mid + hh], 2 * SS, fill=colour + (235,))
            core = max(SS, int(hh * 0.45))
            rr(fd, [2 * SS, mid - core, (cw - 2) * SS, mid + core], 2 * SS, fill=light + (255,))
            strip.paste(down(fr, (cw, WH)), (0, (sh * WAVE_LV + lv) * WH))
    strip.save(out / "kg_wave.png", optimize=True)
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
    # the ring behind a slot while its step plays
    w, h = SLOT_W + 14, SLOT_H + 14
    im = Image.new("RGBA", (w * SS, h * SS), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    rr(d, [0, 0, w * SS - 1, h * SS - 1], 18 * SS, fill=CYAN + (70,))
    rr(d, [3 * SS, 3 * SS, w * SS - 3 * SS, h * SS - 3 * SS], 16 * SS, outline=CYAN + (255,), width=3 * SS)
    down(im, (w, h)).save(out / "kg_slot_lit.png", optimize=True)
    # the slice editor: its sheet under the wave, its title bar's buttons; the rows' names at their left edge
    ew, eh = 1254, 364
    im = down(card(ew, eh, 16, (24, 31, 41), (14, 19, 26), mix(AMBER, EDGE, 0.35), edge_w=2, s=2), (ew, eh))
    d = ImageDraw.Draw(im)
    d.line([16, 42, ew - 16, 42], fill=(36, 46, 60, 255))
    im.save(out / "kg_editor.png", optimize=True)
    panel_png(out / "kg_panel_wide.png", 1238, 107)
    # the SAMPLE page: its panel (a line under the folder, one over the buttons), a row selected, the rows' icons
    bw_, bh_ = 940, 560
    im = down(card(bw_, bh_, 14, (18, 24, 32), (12, 16, 22), EDGE, s=2), (bw_, bh_))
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
        button(out / ("kg_bb_%s_on.png" % nm), bw, 48, True, col=AMBER_HI if nm == "load" else AMBER, r=10, icon=icon)
    for nm, bw, icon in (("prev", 52, "prev"), ("next", 52, "next"), ("hear", 120, None), ("all", 158, None),
                         ("reset", 112, None), ("close", 52, "close")):
        button(out / ("kg_eb_%s_off.png" % nm), bw, 32, False, r=8, icon=icon)
        button(out / ("kg_eb_%s_on.png" % nm), bw, 32, True, r=8, icon=icon)
    chip = card(300, 32, 8, (12, 16, 22), (9, 12, 17), mix(AMBER, EDGE, 0.5))
    d = ImageDraw.Draw(chip)
    k = 5 * SS                            # (a menu's arrow at its right)
    cx, cy = (300 - 18) * SS, 16 * SS
    d.polygon([(cx - k, cy - k * 0.5), (cx + k, cy - k * 0.5), (cx, cy + k * 0.6)], fill=AMBER + (255,))
    down(chip, (300, 32)).save(out / "kg_chip.png", optimize=True)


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

    knob_strip(out / "kg_knob_amb.png", AMBER)
    knob_strip(out / "kg_knob_bi.png", CYAN, bipolar=True)
    knob_strip(out / "kg_knob_menu.png", AMBER_HI)
    knob_strip(out / "kg_knob_cy.png", CYAN)
    knob_strip(out / "kg_knob_vi.png", VIOLET)
    slot_png(out / "kg_slot.png", AMBER)
    slot_png(out / "kg_slot_cy.png", CYAN)
    for acc, col in ACCENTS.items():
        slot_png(out / ("kg_slot_e%s.png" % ("_" + acc if acc else "")), col, SLOT_HE)
    pill(out / "kg_toggle_on.png", 100, 44, True)
    pill(out / "kg_toggle_off.png", 100, 44, False)
    button(out / "kg_btn_on.png", 250, 58, True)
    button(out / "kg_btn_off.png", 250, 58, False)
    step_png(out / "kg_step_on.png", True)
    step_png(out / "kg_step_off.png", False)
    header_png(out / "kg_header.png")
    status_png(out / "kg_status.png")
    panel_png(out / "kg_panel2.png", 598, 559)
    panel_png(out / "kg_panel_row.png", 598, 107)
    panel_png(out / "kg_panel3.png", 918, 559)
    loop_pngs(out)
    for name, col in (("a", AMBER), ("b", CYAN), ("c", (200, 120, 255)), ("d", (120, 230, 150))):
        cell_png(out / ("kg_cell_%s.png" % name), 140, 60, col)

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
    for k in ("knob", "bi", "menu", "toggle", "button", "step"):
        defs.append(("kg " + k, slot_component(k)))
    for k in ("knob", "bi", "menu"):
        defs.append(("kg %s cy" % k, slot_component(k, "cy")))
        for acc in ACCENTS:
            defs.append(("kg %s e%s" % (k, " " + acc if acc else ""), slot_component(k, acc, SLOT_HE)))
    defs.append(("kg chip", chip_component()))

    tabs, qmap = [], []
    sub_of = {}
    for pg in PAGES:
        sub_of.setdefault(pg["fk"], []).append(pg["sub"])
    seen = {}
    rails = set()
    for pg in PAGES:
        si = seen.get(pg["fk"], 0)
        seen[pg["fk"]] = si + 1
        ch = [entry("header", "Image", image("kg_header.png"), "0 0 1280 40")]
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
        q = {("Q-Link %d" % n): -1 for n in range(1, 17)}
        for c, col in enumerate(pg["cols"]):
            for r, ctl in enumerate(col):
                if ctl is None:
                    continue
                name, widget = (ctl if isinstance(ctl, tuple) else (ctl, None))
                i = pidx(name)
                k = kind_of(name, widget)
                y, hh = pg["rows"][r] if pg["rows"] else (GY[r], SLOT_H)
                ch.append(entry(name, "kg " + k, o(("version", 1), ("handleName", "Data")),
                                "%d %d %d %d" % (GX[c], y, SLOT_W, hh), [("Data", "Parameter %d" % i)],
                                focus="Yes", show="Hide", inval=when_slots))
                q["Q-Link %d" % (13 + c - 4 * r)] = i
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
        elif p["kind"] in ("choice", "bool") and p["choices"] and p["name"] not in USER and p["name"] not in DISPLAY:
            repl.append(o(("key", "Parameter %d" % p["index"]), ("value", p["choices"])))
    tui = o(("pageData", o(("version", 1),
                           ("componentDefinitions", o(("version", 2), ("importFiles", []),
                                                      ("localComponentDefinitions", [o(("key", k), ("value", v)) for k, v in defs]))),
                           ("replacementStrings", repl),
                           ("info", o(("version", 1), ("type", "CompleteDescription"))),
                           ("tabs", tabs))))
    (out / "TUI.json").write_text(dump(tui) + "\n")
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


BEHIND = ("ordlamps", "lanelamps", "padlamps", "editsheet")   # (drawn under the page's slots)


def chip_component():
    """a menu as a chip (the slice editor's preset): a tap lists the choices"""
    tap = [action("Mouse Down", "Show Overlay", "Data", "kg menu overlay"),
           action("Enter Pressed", "Show Overlay", "Data", "kg menu overlay")]
    ch = [entry("chip", "Image", image("kg_chip.png"), "0 0 300 32"),
          text_entry("what", "PRESET", "12 0 80 32", 14, MUTED, weight="Bold"),
          entry("value", "Label", label("Value", style(18, TEXT, weight="Bold", case="Original")), "90 0 180 32"),
          entry("focus", "Focus", FOCUS, "0 0 300 32", when="WhenFocussed")]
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


def radio(name, on_img, off_img, bid, n, param, rect, inval=None):
    """a touchable button, one of a group setting a parameter to its number"""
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
        ch.append(entry(nm, "Button", o(("version", 2), ("onImage", "kg_eb_%s_on.png" % nm),
                                        ("offImage", "kg_eb_%s_off.png" % nm), ("buttonId", 1), ("numButtonsInGroup", 1),
                                        ("handleName", "Parameter %d" % pidx(param)), ("gestureBehaviour", "Instant")),
                        "%d %d %d 32" % (x, y, bw), inval=inval))
        if txt:
            ch.append(text_entry(nm, txt, "%d %d %d 32" % (x, y, bw), 16, TEXT, "horizontallyCentred verticallyCentred",
                                 "Bold", inval=inval))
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
            ch.append(strip_entry("wave", "kg_wave.png", (len(HUES) + 2) * WAVE_LV, "Parameter %d" % pidx("Wave %d" % (c + 1)),
                                  r))
            ch.append(entry("head", "Image", image("kg_head.png"), r, inval=when(c, WAVE_COLS + 1, pp)))
            ch.append(radio("touch", "kg_none_col.png", "kg_none_col.png", c + 1, WAVE_COLS + 1, wt, r))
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
        ch.append(text_entry("t3", "ON THE Q-LINKS WHILE YOU HOLD IT. LOOP SETTINGS: F1 AGAIN > SETUP",
                             "40 414 1200 32", 19, MUTED, "horizontallyCentred verticallyCentred", inval=inval))
        ch.append(entry("next", "Button", o(("version", 2), ("onImage", "kg_eb_next_on.png"),
                                            ("offImage", "kg_eb_next_off.png"), ("buttonId", 1), ("numButtonsInGroup", 1),
                                            ("handleName", "Parameter %d" % pidx("Next Slice")),
                                            ("gestureBehaviour", "Instant")), "614 470 52 32", inval=inval))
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
        for nm, param, bw, txt in (("up", "Folder Up", 120, "UP"), ("pgup", "Page Up", 64, None),
                                   ("pgdn", "Page Down", 64, None), ("hear", "Hear File", 130, "HEAR"),
                                   ("load", "Load", 220, "OPEN / LOAD")):
            ch.append(entry(nm, "Button", o(("version", 2), ("onImage", "kg_bb_%s_on.png" % nm),
                                            ("offImage", "kg_bb_%s_off.png" % nm), ("buttonId", 1), ("numButtonsInGroup", 1),
                                            ("handleName", "Parameter %d" % pidx(param)), ("gestureBehaviour", "Instant")),
                            "%d 546 %d 48" % (x, bw)))
            if txt:
                ch.append(text_entry(nm, txt, "%d 546 %d 48" % (x, bw), 18, DARK_T if nm == "load" else TEXT,
                                     "horizontallyCentred verticallyCentred", "Bold"))
            x += bw + 10
        ch.append(entry("page", "Label", label("Value", style(15, FAINT, "right verticallyCentred", "Bold"),
                                               "Parameter %d" % pidx("Browse Page")), "650 546 290 48"))
        return ch
    if kind == "setuphelp":
        ch.append(entry("panel", "Image", image("kg_panel_wide.png"), "23 497 1238 107"))
        ch.append(text_entry("s1", "SLICES / CHOP MODE: HOW THE LOOP IS CUT (ON THE GRID, OR ON ITS HITS)", "44 506 1200 30",
                             18, TEXT))
        ch.append(text_entry("s2", "ORDER ON: THE SLICES IN YOUR ORDER (ORD 1-32). CHOP REC: THE PADS INTO THE ORDER",
                             "44 536 1200 30", 18, TEXT))
        ch.append(text_entry("s3", "KEY SNAP: WHEN A HELD SLICE PAD STARTS. EACH SLICE'S OWN SETTINGS: F1 > LOOP",
                             "44 566 1200 30", 18, MUTED))
        return ch
    if kind.split(":")[0] in ("ordlamps", "lanelamps", "padlamps"):
        # behind each slot, a ring lit while its step plays (its pad's slice sounds)
        name, _, base = kind.partition(":")
        base = int(base or 1)
        for c in range(4):
            for r in range(4):
                if name == "ordlamps":
                    n, steps, par = base + r * 4 + c, 33, pidx("Play Step")
                elif name == "lanelamps":
                    n, steps, par = 1 + r * 4 + c, 17, pidx("Bar Step")
                else:
                    n, steps, par = base + (3 - r) * 4 + c + 1, 33, pidx("Play Slice")
                ch.append(entry("lit", "Image", image("kg_slot_lit.png"), "%d %d %d %d" % (GX[c] - 7, GY[r] - 7, SLOT_W + 14,
                                SLOT_H + 14), show="Show", inval=when(n, steps, par)))
        return ch
    if kind.startswith("fxhelp:"):
        k = int(kind.split(":")[1])
        ti = pidx("FX%d Type" % k)
        ch.append(entry("panel", "Image", image("kg_panel2.png"), "663 45 598 559"))
        ch.append(text_entry("title", "FX SLOT %d" % k, "690 60 540 40", 28, AMB_T, weight="Bold"))
        ch.append(text_entry("t1", "THE CHAIN: SLOT 1 > 2 > 3 > 4, THEN THE DRUMS", "690 104 560 30", 17))
        for t, line in enumerate(FX_HELP):
            ch.append(text_entry("help", line, "690 150 560 40", 21, TEXT, weight="SemiBold",
                                 inval=["IndexedEnabling/%d/%d/Parameter %d" % (t, len(FX_HELP), ti)]))
        tips = ["TYPE: DOUBLE TAP FOR THE LIST", "A NEW EFFECT LOADS ITS OWN SETTINGS",
                "ONE REVERB AND ONE DELAY IN THE CHAIN", "DELAY = THE DUB PAD'S LINE (DUB / FILTER)"]
        for i, s in enumerate(tips):
            ch.append(text_entry("tip", s, "690 %d 560 30" % (230 + 36 * i), 17))
    elif kind == "userhelp":                     # (the slots' last row, under the hat and the clap)
        ch.append(entry("panel", "Image", image("kg_panel_row.png"), "663 497 598 107"))
        ch.append(text_entry("u1", "YOUR .WAV: K-GLITCH/BREAKS, K-GLITCH/SAMPLES", "682 505 570 30", 17, CYA_T, weight="Bold"))
        ch.append(text_entry("u2", "AT THE DRIVE'S ROOT, 16 EACH. TEMPO IN THE NAME:", "682 536 570 28", 16, TEXT))
        ch.append(text_entry("u3", "\"AMEN 172.WAV\". NEW FILES: LOAD THE PLUGIN AGAIN", "682 564 570 28", 16, TEXT))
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
    elif kind in ("padmap", "padmap_big"):
        big = kind == "padmap_big"
        x0, w = (343, 918) if big else (983, 278)
        ch.append(entry("panel", "Image", image("kg_panel3.png" if big else "kg_slot.png"),
                        "%d 45 %d 559" % (x0, w) if big else "983 45 278 107"))
        if not big:
            ch.append(text_entry("t", "PADS: F1 > MAP", "1000 60 250 76", 21, AMB_T, weight="Bold"))
            return ch
        ch.append(text_entry("title", "THE MPC'S PADS (ANY CHANNEL)", "370 56 860 40", 26, AMB_T, weight="Bold"))
        y = 104
        for bank, what in PAD_NOTES:
            ch.append(text_entry("bank", "BANK %s" % bank, "370 %d 140 34" % y, 22, CYA_T, weight="Bold"))
            ch.append(text_entry("what", what, "510 %d 700 34" % y, 21, TEXT))
            y += 40
        ch.append(text_entry("c", "BANK A, PADS 1-16:", "370 %d 400 30" % (y + 6), 19, AMB_T, weight="Bold"))
        y += 40
        for n, s in enumerate(PADS_A):
            row, colm = n // 4, n % 4
            ch.append(text_entry("pc", "A%02d %s" % (n + 1, s), "%d %d 220 30" % (370 + colm * 220, y + row * 34), 17, TEXT))
        y += 4 * 34 + 10
        for s in ["LOOP PLAY WITH MPC: THE LOOP FOLLOWS THE MPC'S TEMPO AND BARS",
                  "PADS ONLY: THE MPC'S SEQUENCE PLAYS THE SLICES (REC THE PADS)",
                  "HOLD A SLICE PAD: ITS SETTINGS ON F1 > LOOP"]:
            ch.append(text_entry("tip", s, "370 %d 860 30" % y, 18))
            y += 32
    return ch


KGC_NAMES = ["OFF", "STUTTER", "REPEAT 1/8", "REPEAT 1/4", "REVERSE X", "SKIP", "HALF TIME", "DOUBLE", "PITCH MAD",
             "SCRATCH", "BACKSPIN", "SHUFFLE", "GATE X", "MICRO", "TRIPLET", "TAPE STOP", "CHAOS",
             "LOOP DESTROY", "STUTTER X", "GLITCH", "SCRATCH X", "REVERSE XX", "PITCH MAD X", "GATE XX", "FILTER CHAOS",
             "BEAT REPEAT", "BEAT SKIP", "MICRO STUT", "TIME STRETCH", "RING MOD", "FUZZ", "RANDOMIZER", "TOTAL CHAOS",
             "RND STUTTER", "RND BAR", "RND FILL", "ROLL UP", "SKIP 8TH", "STAMMER", "GATE 8", "GATE 16", "GATE 3-3-2",
             "GATE RAMP", "REV BEAT", "REV OFFBEAT", "SCRATCH BAR", "SCRATCH CUT", "TAPE STOP B", "HALF TIME B"]

if __name__ == "__main__":
    main()
