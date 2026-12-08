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

# RIBBON (app/ui/common.c, the loader's colours): slate ground, amber and cyan
BG = (10, 14, 20)
PANEL = (17, 24, 33)
PANEL_HI = (24, 33, 45)
EDGE = (32, 44, 58)
AMBER = (255, 146, 58)
CYAN = (107, 227, 255)
DIM = (44, 56, 72)
TEXT = "ffe8eef5"
MUTED = "ff7c8a9c"
AMB_T = "ffff923a"
CYA_T = "ff6be3ff"


def argb(c, a=255):
    return "%02x%02x%02x%02x" % (a, c[0], c[1], c[2])


# ------------------------------------------------------------------------------------------------ the pages --
# A page: (function key, page, sub-page, controls by COLUMN (each a Q-Link group of four), extra panels).
# A control: "Name" (a knob: the kind follows the parameter), or (name, widget): knob, bi (centre-zero knob), menu
# (knob whose double tap lists the choices), toggle, button (momentary), step (a SEQ pad); None: empty.
BI = {"Snare S.Tune", "Hat S.Tune", "Clap S.Tune", "Pitch", "Key Pitch", "Freeze Pitch", "Roll Decay", "DJ Filter", "Drum Filter", "Master"}
BUTTONS = {"Clear Lane", "Undo Lane", "Random Lane", "Ord Random", "Ord Undo", "Ord Clear"}
# the player's own sounds: their names are the files found when the plugin loads, so no fixed list on the skin (the MPC
# shows the plugin's own text; the knob runs through the 17 places)
USER = {"User Break", "Snare Smp", "Hat Smp", "Clap Smp"}

PAGES = []
# the order's choices (the plugin's: "--" the loop's own slice, REST, a slice, a slice backwards)
ORD_CHOICES = ["--", "REST"] + [str(k) for k in range(1, 33)] + ["%d REV" % k for k in range(1, 33)]
# what the plugin writes for CHOP's display, never a control
DISPLAY = ["Loop Info", "Play Pos", "Play Slice", "Play Step", "Bar Step"] + ["Wave %d" % c for c in range(1, 65)] + \
          ["Spec %d" % b for b in range(1, 17)]
WAVE_COLS, WAVE_LV, SPEC_LV = 64, 24, 32


def page(fk, name, sub, cols, extra=None, qdir="Column"):
    PAGES.append(dict(fk=fk, name=name, sub=sub, cols=cols, extra=extra or [], qdir=qdir))


# CHOP (F1): the loop as it plays; its order; the glitch lane's steps; each pad's effect; the pads' map
page(0, "CHOP", "LOOP", [[None, None, "User Break", "Order On"], [None, None, "Slices", "Chop REC"],
                         [None, None, "Chop Mode", "Ord Random"], [None, None, "Ord Undo", "Ord Clear"]], extra=["loopview"])
page(0, "CHOP", "ORD 1-16", [[("Ord %d" % (r * 4 + c + 1), "menu") for r in range(4)] for c in range(4)], extra=["ordlamps:1"])
page(0, "CHOP", "ORD 17-32", [[("Ord %d" % (r * 4 + c + 17), "menu") for r in range(4)] for c in range(4)],
     extra=["ordlamps:17"])
page(0, "CHOP", "STEP FX", [[("Step %d" % (r * 4 + c + 1), "menu") for r in range(4)] for c in range(4)], extra=["lanelamps"])
# (as the pads lie: pad 1 bottom left, 13-16 the top row)
page(0, "CHOP", "FX BANK B", [[("FX B%02d" % ((3 - r) * 4 + c + 1), "menu") for r in range(4)] for c in range(4)],
     extra=["padlamps:0"])
page(0, "CHOP", "FX BANK D", [[("FX D%02d" % ((3 - r) * 4 + c + 1), "menu") for r in range(4)] for c in range(4)],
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
    ("A", "GLITCH (THE BANK'S 16)"), ("B", "SLICES 1-16"), ("C", "PADS · KICK SN HAT CLAP · KILL"), ("D", "SLICES 17-32")]
PADS_C = ["ROLL 1/8", "ROLL 1/16", "ROLL 1/32", "REVERSE", "FREEZE", "HALF", "VINYL", "GATE", "RANDOM", "FILTER", "DUB",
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


def slot_component(kind):
    """the reusable slots: knob, bi, menu (film-strip knob + name + value), toggle, button, step"""
    tap = [action("Mouse Down", "Q-Link", "Data")]
    ov = {"knob": "kg knob overlay", "bi": "kg knob overlay bi", "menu": "kg menu overlay"}.get(kind)
    if ov:
        tap += [action("Double Click", "Show Overlay", "Data", ov), action("Enter Pressed", "Show Overlay", "Data", ov)]
    ch = []
    if kind in ("knob", "bi", "menu"):
        strip = {"knob": "kg_knob_amb.png", "bi": "kg_knob_bi.png", "menu": "kg_knob_menu.png"}[kind]
        ch.append(entry("panel", "Image", image("kg_slot.png"), "0 0 %d %d" % (SLOT_W, SLOT_H)))
        ch.append(entry("knob", "Knob", o(("version", 2), ("knobType", "FilmStrip"), ("filmStrip", strip), ("numFrames", 127),
                                         ("invert", False), ("handleName", "Data")), "10 11 84 84"))
        ch.append(entry("name", "Label", label("Name", style(20, MUTED)), "104 10 168 30"))
        ch.append(entry("value", "Label", label("Value", style(30 if kind != "menu" else 25, TEXT, weight="Bold",
                                                               case="Original")), "104 42 170 54"))
    elif kind in ("toggle", "button"):
        ch.append(entry("panel", "Image", image("kg_slot.png"), "0 0 %d %d" % (SLOT_W, SLOT_H)))
        if kind == "toggle":
            ch.append(entry("name", "Label", label("Name", style(20, MUTED)), "16 10 250 30"))
            ch.append(entry("value", "Label", label("Value", style(30, TEXT, weight="Bold", case="Original")), "16 46 140 50"))
            ch.append(entry("switch", "Button", o(("version", 2), ("onImage", "kg_toggle_on.png"), ("offImage", "kg_toggle_off.png"),
                                                  ("buttonId", 1), ("numButtonsInGroup", 1), ("handleName", "Data"),
                                                  ("gestureBehaviour", "Instant")), "164 52 100 44", focus="No"))
        else:
            ch.append(entry("button", "Button", o(("version", 2), ("onImage", "kg_btn_on.png"), ("offImage", "kg_btn_off.png"),
                                                  ("buttonId", 1), ("numButtonsInGroup", 1), ("handleName", "Data"),
                                                  ("gestureBehaviour", "Instant")), "14 25 250 58", focus="No"))
            ch.append(entry("name", "Label", label("Name", style(24, TEXT, "horizontallyCentred verticallyCentred", "Bold")),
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


def knob_strip(path, col, bipolar=False, frames=127, size=84):
    s = size * SS
    strip = Image.new("RGBA", (size, size * frames), (0, 0, 0, 0))
    a0, a1 = 135.0, 405.0  # PIL angles: 0 = 3 o'clock, clockwise; the arc from 7:30 round to 4:30
    for f in range(frames):
        v = f / (frames - 1)
        im = Image.new("RGBA", (s, s), (0, 0, 0, 0))
        d = ImageDraw.Draw(im)
        m = 6 * SS
        w = 9 * SS
        d.arc([m, m, s - m, s - m], a0, a1, fill=DIM + (255,), width=w)
        if bipolar:
            mid = (a0 + a1) / 2
            end = a0 + (a1 - a0) * v
            lo, hi = (end, mid) if end < mid else (mid, end)
            if hi - lo > 0.5:
                d.arc([m, m, s - m, s - m], lo, hi, fill=col + (255,), width=w)
        elif v > 0.002:
            d.arc([m, m, s - m, s - m], a0, a0 + (a1 - a0) * v, fill=col + (255,), width=w)
        c = s / 2
        rb = s / 2 - 19 * SS
        d.ellipse([c - rb, c - rb, c + rb, c + rb], fill=PANEL_HI + (255,), outline=EDGE + (255,), width=2 * SS)
        ang = math.radians(a0 + (a1 - a0) * v)
        x0, y0 = c + math.cos(ang) * rb * 0.25, c + math.sin(ang) * rb * 0.25
        x1, y1 = c + math.cos(ang) * rb * 0.92, c + math.sin(ang) * rb * 0.92
        d.line([x0, y0, x1, y1], fill=(232, 238, 245, 255), width=4 * SS)
        strip.paste(down(im, (size, size)), (0, f * size))
    strip.save(path, optimize=True)


def slot_png(path):
    im = Image.new("RGBA", (SLOT_W * SS, SLOT_H * SS), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    rr(d, [0, 0, SLOT_W * SS - 1, SLOT_H * SS - 1], 12 * SS, fill=PANEL + (255,), outline=EDGE + (255,), width=2 * SS)
    rr(d, [0, 14 * SS, 4 * SS, 40 * SS], 2 * SS, fill=AMBER + (255,))
    down(im, (SLOT_W, SLOT_H)).save(path, optimize=True)


def pill(path, w, h, on):
    im = Image.new("RGBA", (w * SS, h * SS), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    rr(d, [0, 0, w * SS - 1, h * SS - 1], h * SS // 2, fill=(AMBER if on else DIM) + (255,))
    r = (h - 8) * SS // 2
    cx = (w * SS - h * SS // 2) if on else h * SS // 2
    d.ellipse([cx - r, h * SS // 2 - r, cx + r, h * SS // 2 + r], fill=((20, 14, 8) if on else (150, 162, 178)) + (255,))
    down(im, (w, h)).save(path, optimize=True)


def button(path, w, h, on):
    im = Image.new("RGBA", (w * SS, h * SS), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    rr(d, [0, 0, w * SS - 1, h * SS - 1], 10 * SS, fill=((150, 80, 30) if on else PANEL_HI) + (255,),
       outline=(AMBER if on else EDGE) + (255,), width=3 * SS)
    down(im, (w, h)).save(path, optimize=True)


def step_png(path, on):
    w, h = 270, 99
    im = Image.new("RGBA", (w * SS, h * SS), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    if on:
        rr(d, [0, 0, w * SS - 1, h * SS - 1], 14 * SS, fill=AMBER + (255,), outline=(255, 205, 150, 255), width=3 * SS)
    else:
        rr(d, [0, 0, w * SS - 1, h * SS - 1], 14 * SS, fill=PANEL + (255,), outline=EDGE + (255,), width=2 * SS)
        rr(d, [10 * SS, (h - 10) * SS, (w - 10) * SS, (h - 6) * SS], 2 * SS, fill=DIM + (255,))
    down(im, (w, h)).save(path, optimize=True)


def header_png(path):
    w, h = 1280, 40
    im = Image.new("RGBA", (w, h), BG + (255,))
    d = ImageDraw.Draw(im)
    for y in range(h):
        t = y / h
        d.line([0, y, w, y], fill=(int(14 + 6 * (1 - t)), int(19 + 8 * (1 - t)), int(27 + 10 * (1 - t)), 255))
    d.rectangle([0, h - 3, w, h - 1], fill=AMBER + (255,))
    d.rectangle([0, h - 3, 180, h - 1], fill=CYAN + (255,))
    if LOGO.exists():
        lg = Image.open(LOGO).convert("RGBA")
        lg = lg.crop(lg.getbbox())
        lw = int(lg.width * 24 / lg.height)
        lg = lg.resize((lw, 24), Image.LANCZOS)
        im.alpha_composite(lg, (20, 7))
    im.save(path, optimize=True)


def panel_png(path, w, h):
    im = Image.new("RGBA", (w * 2, h * 2), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    rr(d, [0, 0, w * 2 - 1, h * 2 - 1], 24, fill=(13, 19, 27, 255), outline=EDGE + (255,), width=3)
    down(im, (w, h)).save(path, optimize=True)


def cell_png(path, w, h, col):
    im = Image.new("RGBA", (w * SS, h * SS), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    rr(d, [0, 0, w * SS - 1, h * SS - 1], 8 * SS, fill=PANEL_HI + (255,), outline=col + (255,), width=2 * SS)
    down(im, (w, h)).save(path, optimize=True)


LX0, WY, WH = 33, 106, 194             # the loop view: the slices' row and the wave, 896 px wide (64 columns of 14)
SX0, SY, SH = 985, 84, 196              # the spectrum: 16 bars of 15 px


def font(px, bold=True):
    from PIL import ImageFont
    for f in ("/usr/share/fonts/truetype/dejavu/DejaVuSans%s.ttf" % ("-Bold" if bold else ""),
              "/usr/share/fonts/truetype/liberation/LiberationSans-%s.ttf" % ("Bold" if bold else "Regular")):
        if Path(f).exists():
            return ImageFont.truetype(f, px)
    return ImageFont.load_default()


def loop_pngs(out):
    # the loop's panel: the slices' numbered cells, the wave's ground with its bars and beats
    w, h = 938, 268
    im = Image.new("RGBA", (w * 2, h * 2), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    rr(d, [0, 0, w * 2 - 1, h * 2 - 1], 24, fill=(13, 19, 27, 255), outline=EDGE + (255,), width=3)
    im = down(im, (w, h))
    d = ImageDraw.Draw(im)
    oy = 40                               # (the panel's top on the page; its left at 13)
    f = font(11)
    for k in range(32):
        x = LX0 - 13 + 28 * k
        d.rounded_rectangle([x + 1, 80 - oy, x + 26, 101 - oy], 4, fill=(24, 33, 45, 255), outline=EDGE + (255,))
        d.text((x + 14, 91 - oy), str(k + 1), font=f, fill=(124, 138, 156, 255), anchor="mm")
    x0, y0 = 20, WY - oy
    d.rectangle([x0, y0, x0 + 896, y0 + WH], fill=(9, 13, 19, 255))
    for c in range(0, 65, 4):
        x = x0 + 14 * c
        d.line([x, y0, x, y0 + WH], fill=(44, 56, 72, 255) if c % 16 == 0 else (24, 32, 44, 255), width=2 if c % 16 == 0 else 1)
    d.line([x0, y0 + WH // 2, x0 + 896, y0 + WH // 2], fill=(32, 44, 58, 255))
    im.save(out / "kg_loop_panel.png", optimize=True)
    # the wave's column: 24 heights in two colours (the slices one after the other)
    cw = 14
    strip = Image.new("RGBA", (cw, WH * 2 * WAVE_LV), (0, 0, 0, 0))
    d = ImageDraw.Draw(strip)
    for colour, base in (((255, 146, 58), 0), ((107, 227, 255), WAVE_LV)):
        for lv in range(WAVE_LV):
            y0 = (base + lv) * WH
            hh = max(2, int(round((lv + 1) / WAVE_LV * (WH - 8) / 2)))
            mid = y0 + WH // 2
            d.rectangle([2, mid - hh, cw - 3, mid + hh], fill=colour + (230,))
            d.rectangle([2, mid - hh // 3, cw - 3, mid + hh // 3], fill=tuple(min(255, v + 60) for v in colour) + (255,))
    strip.save(out / "kg_wave.png", optimize=True)
    # the playhead over a column, the slice lamp lit
    head = Image.new("RGBA", (cw, WH), (255, 255, 255, 70))
    ImageDraw.Draw(head).rectangle([0, 0, cw - 1, WH - 1], outline=(255, 255, 255, 230), width=2)
    head.save(out / "kg_head.png", optimize=True)
    lamp = Image.new("RGBA", (28 * 3, 22 * 3), (0, 0, 0, 0))
    rr(ImageDraw.Draw(lamp), [3, 0, 28 * 3 - 4, 22 * 3 - 1], 12, fill=(255, 146, 58, 150), outline=(255, 205, 150, 255), width=4)
    down(lamp, (28, 22)).save(out / "kg_lamp.png", optimize=True)
    # the spectrum's panel and its bars (green, then amber, red at the top)
    w, h = 298, 268
    im = Image.new("RGBA", (w * 2, h * 2), (0, 0, 0, 0))
    rr(ImageDraw.Draw(im), [0, 0, w * 2 - 1, h * 2 - 1], 24, fill=(13, 19, 27, 255), outline=EDGE + (255,), width=3)
    im = down(im, (w, h))
    d = ImageDraw.Draw(im)
    d.text((16, 20), "SPECTRUM", font=font(18), fill=(255, 146, 58, 255), anchor="lm")
    d.rectangle([SX0 - 973 - 4, SY - 40, SX0 - 973 + 17 * 16, SY - 40 + SH], fill=(9, 13, 19, 255))
    for k in range(1, 4):
        y = SY - 40 + SH * k // 4
        d.line([SX0 - 973 - 4, y, SX0 - 973 + 17 * 16, y], fill=(24, 32, 44, 255))
    fl = font(12, False)
    for b, txt in ((0, "40"), (4, "160"), (8, "630"), (12, "2.5k"), (15, "16k")):
        d.text((SX0 - 973 + 17 * b + 7, SY - 40 + SH + 14), txt, font=fl, fill=(124, 138, 156, 255), anchor="mm")
    im.save(out / "kg_spec_panel.png", optimize=True)
    strip = Image.new("RGBA", (15, SH * SPEC_LV), (0, 0, 0, 0))
    d = ImageDraw.Draw(strip)
    seg = SH // 24
    for lv in range(SPEC_LV):
        y0 = lv * SH
        n = int(round(lv / (SPEC_LV - 1) * 24))
        for k in range(n):
            t = k / 23
            col = (107, 227, 160) if t < 0.6 else (255, 196, 90) if t < 0.85 else (255, 90, 70)
            yb = y0 + SH - (k + 1) * seg
            d.rectangle([0, yb + 1, 14, yb + seg - 1], fill=col + (255,))
    strip.save(out / "kg_spec.png", optimize=True)
    # the ring behind a slot while its step plays
    w, h = SLOT_W + 14, SLOT_H + 14
    im = Image.new("RGBA", (w * SS, h * SS), (0, 0, 0, 0))
    rr(ImageDraw.Draw(im), [0, 0, w * SS - 1, h * SS - 1], 18 * SS, fill=CYAN + (255,))
    down(im, (w, h)).save(out / "kg_slot_lit.png", optimize=True)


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
    knob_strip(out / "kg_knob_menu.png", (255, 196, 120))
    slot_png(out / "kg_slot.png")
    pill(out / "kg_toggle_on.png", 100, 44, True)
    pill(out / "kg_toggle_off.png", 100, 44, False)
    button(out / "kg_btn_on.png", 250, 58, True)
    button(out / "kg_btn_off.png", 250, 58, False)
    step_png(out / "kg_step_on.png", True)
    step_png(out / "kg_step_off.png", False)
    header_png(out / "kg_header.png")
    panel_png(out / "kg_panel2.png", 598, 559)
    panel_png(out / "kg_panel_row.png", 598, 107)
    panel_png(out / "kg_panel3.png", 918, 559)
    loop_pngs(out)
    for name, col in (("a", AMBER), ("b", CYAN), ("c", (200, 120, 255)), ("d", (120, 230, 150))):
        cell_png(out / ("kg_cell_%s.png" % name), 140, 60, col)

    def pidx(name):
        if name not in P:
            sys.exit("make_skin: no parameter named %r in %s" % (name, a.params))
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

    used = set()
    tabs, qmap = [], []
    sub_of = {}
    for pg in PAGES:
        sub_of.setdefault(pg["fk"], []).append(pg["sub"])
    seen = {}
    for pg in PAGES:
        si = seen.get(pg["fk"], 0)
        seen[pg["fk"]] = si + 1
        ch = [entry("header", "Image", image("kg_header.png"), "0 0 1280 40")]
        # the page and its sub-pages, the one shown lit; how to reach the next
        subs = sub_of[pg["fk"]]
        ch.append(text_entry("page", pg["name"], "230 2 220 36", 26, TEXT, weight="Bold"))
        many = len(subs) > 5
        x = 340 if many else 420
        for i, s in enumerate(subs):
            w = 24 + 11 * len(s) if many else 30 + 13 * len(s)
            ch.append(text_entry("sub", s, "%d 2 %d 36" % (x, w), 18 if many else 21, AMB_T if i == si else MUTED,
                                 "horizontallyCentred verticallyCentred", "Bold" if i == si else "SemiBold"))
            x += w + 6
        if len(subs) > 1:
            ch.append(text_entry("hint", "F%d AGAIN: NEXT" % (pg["fk"] + 1), "1060 2 210 36", 17, MUTED,
                                 "right verticallyCentred"))
        for ex in pg["extra"]:
            if ex.split(":")[0] in ("ordlamps", "lanelamps", "padlamps"):
                ch += extra_panel(ex, pidx)
        q = {("Q-Link %d" % n): -1 for n in range(1, 17)}
        for c, col in enumerate(pg["cols"]):
            for r, ctl in enumerate(col):
                if ctl is None:
                    continue
                name, widget = (ctl if isinstance(ctl, tuple) else (ctl, None))
                i = pidx(name)
                used.add(i)
                k = kind_of(name, widget)
                ch.append(entry(name, "kg " + k, o(("version", 1), ("handleName", "Data")),
                                "%d %d %d %d" % (GX[c], GY[r], SLOT_W, SLOT_H), [("Data", "Parameter %d" % i)],
                                focus="Yes", show="Hide"))
                q["Q-Link %d" % (13 + c - 4 * r)] = i
        for ex in pg["extra"]:
            if ex.split(":")[0] not in ("ordlamps", "lanelamps", "padlamps"):
                ch += extra_panel(ex, pidx)
        tabs.append(o(("version", 1), ("tabName", pg["name"]), ("fnKeyIndex", pg["fk"]), ("fnKeySubIndex", si),
                      ("componentDefinition", comp([], ch, argb(BG))),
                      ("qlinkBoundsData", ["13 35 298 579", "333 35 298 579", "653 35 298 579", "973 35 298 579"])))
        qmap.append(o(("Tab", pg["fk"] + 1), ("SubTab", si + 1), ("Bank Direction", pg["qdir"]),
                      ("Q-Links", O(sorted(q.items(), key=lambda kv: int(kv[0].split()[1]))))))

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
            prog["Q-Link %d" % (13 + c - 4 * r)] = pidx(ctl if isinstance(ctl, str) else ctl[0]) if ctl else -1
    ql = o(("version", 4), ("info", o(("version", 1), ("type", "CompleteDescription"))),
           ("Screen Mode Q-Links", o(("version", 4), ("map", qmap))),
           ("Program Mode Q-Links", O(sorted(prog.items(), key=lambda kv: int(kv[0].split()[1])))))
    (out / "Q-Links.json").write_text(dump(ql) + "\n")
    missing = [p["name"] for p in info["params"] if p["index"] not in used and p["name"] not in DISPLAY]
    print("skin: %d pages, %d parameters on screen, %d not shown%s" %
          (len(tabs), len(used), len(missing), (": " + ", ".join(missing)) if missing else ""))


def strip_entry(name, img, frames, handle, rect):
    """a film strip following a parameter, not touchable"""
    return entry(name, "Image", o(("version", 2), ("imageType", "FilmStrip"), ("colour", "0"), ("image", img),
                                  ("numFrames", frames), ("handleName", handle)), rect)


def when(n, steps, param):
    return ["IndexedEnabling/%d/%d/Parameter %d" % (n, steps, param)]


def extra_panel(kind, pidx):
    ch = []
    if kind == "loopview":
        # the loop: its info and what plays now, the slices (lit: the one sounding), the wave (two colours: the slices;
        # lit: the playhead), and the spectrum of the sound out
        ch.append(entry("loop", "Image", image("kg_loop_panel.png"), "13 40 938 268"))
        ch.append(entry("info", "Label", label("Value", style(22, TEXT, weight="Bold", case="Original"), "Parameter %d" %
                                               pidx("Loop Info")), "30 44 520 32"))
        ch.append(entry("step", "Label", label("Value", style(22, CYA_T, "right verticallyCentred", "Bold"),
                                               "Parameter %d" % pidx("Play Step")), "560 44 170 32"))
        ch.append(entry("slice", "Label", label("Value", style(22, AMB_T, "right verticallyCentred", "Bold"),
                                                "Parameter %d" % pidx("Play Slice")), "740 44 190 32"))
        ps = pidx("Play Slice")
        for k in range(32):
            ch.append(entry("lamp", "Image", image("kg_lamp.png"), "%d 80 28 22" % (LX0 + 28 * k), show="Show",
                            inval=when(k + 1, 33, ps)))
        pp = pidx("Play Pos")
        for c in range(WAVE_COLS):
            x = LX0 + 14 * c
            ch.append(strip_entry("wave", "kg_wave.png", 2 * WAVE_LV, "Parameter %d" % pidx("Wave %d" % (c + 1)),
                                  "%d %d 14 %d" % (x, WY, WH)))
            ch.append(entry("head", "Image", image("kg_head.png"), "%d %d 14 %d" % (x, WY, WH), show="Show",
                            inval=when(c, WAVE_COLS + 1, pp)))
        ch.append(entry("spec", "Image", image("kg_spec_panel.png"), "973 40 298 268"))
        for b in range(16):
            ch.append(strip_entry("band", "kg_spec.png", SPEC_LV, "Parameter %d" % pidx("Spec %d" % (b + 1)),
                                  "%d %d 15 %d" % (SX0 + 17 * b, SY, SH)))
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
        if name == "ordlamps" and base == 1:
            pass
        return ch
    if kind.startswith("fxhelp:"):
        k = int(kind.split(":")[1])
        ti = pidx("FX%d Type" % k)
        ch.append(entry("panel", "Image", image("kg_panel2.png"), "663 45 598 559"))
        ch.append(text_entry("title", "FX SLOT %d" % k, "690 60 540 40", 30, AMB_T, weight="Bold"))
        ch.append(text_entry("t1", "THE CHAIN: SLOT 1 > 2 > 3 > 4, THEN THE DRUMS", "690 104 560 30", 18))
        for t, line in enumerate(FX_HELP):
            ch.append(text_entry("help", line, "690 150 560 40", 22, TEXT, weight="SemiBold",
                                 inval=["IndexedEnabling/%d/%d/Parameter %d" % (t, len(FX_HELP), ti)]))
        tips = ["TYPE: DOUBLE TAP FOR THE LIST", "A NEW EFFECT LOADS ITS OWN SETTINGS",
                "ONE REVERB AND ONE DELAY IN THE CHAIN", "DELAY = THE DUB PAD'S LINE (DUB / FILTER)"]
        for i, s in enumerate(tips):
            ch.append(text_entry("tip", s, "690 %d 560 30" % (230 + 36 * i), 18))
    elif kind == "userhelp":                     # (the slots' last row, under the hat and the clap)
        ch.append(entry("panel", "Image", image("kg_panel_row.png"), "663 497 598 107"))
        ch.append(text_entry("u1", "YOUR .WAV: K-GLITCH/BREAKS, K-GLITCH/SAMPLES", "682 505 570 30", 18, CYA_T, weight="Bold"))
        ch.append(text_entry("u2", "AT THE DRIVE'S ROOT, 16 EACH. TEMPO IN THE NAME:", "682 536 570 28", 17, TEXT))
        ch.append(text_entry("u3", "\"AMEN 172.WAV\". NEW FILES: LOAD THE PLUGIN AGAIN", "682 564 570 28", 17, TEXT))
    elif kind == "dubhelp":
        ch.append(entry("panel", "Image", image("kg_panel2.png"), "663 45 598 559"))
        ch.append(text_entry("title", "DUB AND FILTER PADS", "690 60 540 40", 30, AMB_T, weight="Bold"))
        for i, s in enumerate(["DUB (PAD C11): ECHO THROW ON THE TEMPO", "FILTER (PAD C10): SWEEP THROW",
                               "DJ FILTER: LP < OFF > HP, THE WHOLE BREAK", "FX WET: THE CHAIN AGAINST THE DRY BREAK"]):
            ch.append(text_entry("tip", s, "690 %d 560 30" % (120 + 40 * i), 20, TEXT))
    elif kind == "bankpads":
        bank = pidx("Glitch Bank")
        ch.append(entry("panel", "Image", image("kg_panel2.png"), "663 45 598 559"))
        ch.append(text_entry("title", "PAD BANK A = THE GLITCH BANK", "690 56 540 36", 24, AMB_T, weight="Bold"))
        ch.append(text_entry("sub", "HOLD A PAD: ITS EFFECT ON THE BREAK", "690 90 540 28", 17))
        names = KGC_NAMES
        for b in range(3):
            inv = ["IndexedEnabling/%d/3/Parameter %d" % (b, bank)]
            for n in range(16):
                row, colm = 3 - n // 4, n % 4
                x, y = 682 + colm * 142, 126 + row * 118
                ch.append(entry("cell", "Image", image("kg_cell_a.png"), "%d %d 136 108" % (x, y), inval=inv))
                ch.append(text_entry("num", "A%02d" % (n + 1), "%d %d 120 26" % (x + 10, y + 6), 16, MUTED, inval=inv))
                ch.append(text_entry("fx", names[b * 16 + n + 1], "%d %d 124 60" % (x + 6, y + 36), 18, TEXT,
                                     "horizontallyCentred verticallyCentred", "Bold", inval=inv))
    elif kind in ("padmap", "padmap_big"):
        big = kind == "padmap_big"
        x0, w = (343, 918) if big else (983, 278)
        ch.append(entry("panel", "Image", image("kg_panel3.png" if big else "kg_slot.png"),
                        "%d 45 %d 559" % (x0, w) if big else "983 45 278 107"))
        if not big:
            ch.append(text_entry("t", "PADS: F1 > MAP", "1000 60 250 76", 22, AMB_T, weight="Bold"))
            return ch
        ch.append(text_entry("title", "THE MPC'S PADS (ANY CHANNEL)", "370 56 860 40", 28, AMB_T, weight="Bold"))
        y = 104
        for bank, what in PAD_NOTES:
            ch.append(text_entry("bank", "BANK %s" % bank, "370 %d 140 34" % y, 24, CYA_T, weight="Bold"))
            ch.append(text_entry("what", what, "510 %d 700 34" % y, 22, TEXT))
            y += 40
        ch.append(text_entry("c", "BANK C, PADS 1-16:", "370 %d 400 30" % (y + 6), 20, AMB_T, weight="Bold"))
        y += 40
        for n, s in enumerate(PADS_C):
            row, colm = n // 4, n % 4
            ch.append(text_entry("pc", "C%02d %s" % (n + 1, s), "%d %d 220 30" % (370 + colm * 220, y + row * 34), 18, TEXT))
        y += 4 * 34 + 10
        for s in ["MPC PLAYING: THE BREAK FOLLOWS ITS TEMPO AND ITS BARS", "MPC STOPPED: BANKS B AND D PLAY THE SLICES FREE",
                  "REC + GLITCH REC: THE HELD EFFECT GOES INTO THE LANE"]:
            ch.append(text_entry("tip", s, "370 %d 860 30" % y, 19))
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
