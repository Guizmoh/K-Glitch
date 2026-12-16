// SPDX-License-Identifier: MPL-2.0
// K-GLITCH for MPC: CHOP end to end, through the native build as the MPC loads it (vst/tests/chop.sh): the order plays
// the slices asked, SLICES cuts the loop, CHOP REC writes the pads into the order, PAD FX changes a slice, the display
// (playhead, slice, step, the wave's colours) follows the sound and is told to the MPC, the slice editor (a touch on the
// wave, or a slice's pad) edits its slice, its filter included.
#include "mpc_vst2_abi.h"

#include <dirent.h>
#include <dlfcn.h>
#include <unistd.h>
#include <cstdlib>
#include <fstream>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <set>
#include <thread>
#include <chrono>
#include <string>
#include <vector>

static VstTimeInfo ti;
static std::set<int> told;                    // the parameters the plugin told the host of (audioMasterAutomate)
static std::mutex toldM;                      // (told by the plugin's worker)
static VstIntPtr host(AEffect*, VstInt32 op, VstInt32 index, VstIntPtr, void*, float)
{
    if (op == audioMasterAutomate) { std::lock_guard<std::mutex> g(toldM); told.insert(index); }
    if (op == audioMasterVersion) return 2400;
    if (op == audioMasterGetTime) return (VstIntPtr)&ti;
    return 0;
}
static AEffect* fx;
static int fails;
static void check(bool ok, const std::string& what)
{
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
    if (!ok) ++fails;
}
static int P(const char* name)
{
    for (int i = 0; i < fx->numParams; ++i) {
        char b[64] = {0};
        fx->dispatcher(fx, effGetParamName, i, 0, b, 0.0f);
        if (!std::strcmp(b, name)) return i;
    }
    std::printf("FAIL  no parameter %s\n", name);
    ++fails;
    return 0;
}
static std::string D(int i)
{
    char b[96] = {0};
    fx->dispatcher(fx, effGetParamDisplay, i, 0, b, 0.0f);
    return b;
}
#define CHECKU(cond, msg) do { bool ok_ = (cond); check(ok_, msg); } while (0)
static void setChoice(int i, int k, int n) { fx->setParameter(fx, i, (float)k / (float)(n - 1)); }
// a wave column's colour (its value: (cut * 8 + colour) * 14 + level)
static int hueOf(int i) { return (int)std::lround(fx->getParameter(fx, i) * 223.0f) % 112 / 14; }
static bool cutIn(int i) { return (int)std::lround(fx->getParameter(fx, i) * 223.0f) >= 112; }

// render sec seconds playing at 170 BPM; each 20 ms call probe(); note n (if >= 0) pressed at noteAt seconds
template <class F> static std::vector<float> render(double sec, F probe, int n = -1, double noteAt = 0.0, int hold = 20,
                                                   int vel = 100)
{
    const int B = 128;
    std::vector<float> l(B), r(B), out;
    float* o[2] = {l.data(), r.data()};
    ti = VstTimeInfo();
    ti.sampleRate = 44100.0;
    ti.tempo = 170.0;
    ti.timeSigNumerator = ti.timeSigDenominator = 4;
    ti.flags = kVstTransportPlaying | kVstTransportChanged | kVstPpqPosValid | kVstTempoValid;
    fx->dispatcher(fx, effMainsChanged, 0, 0, nullptr, 0.0f);
    fx->dispatcher(fx, effMainsChanged, 0, 1, nullptr, 0.0f);
    int noteBlock = n >= 0 ? (int)(noteAt * 44100.0) / B : -1;
    for (int k = 0; k < (int)(sec * 44100.0) / B; ++k) {
        if (k == noteBlock || k == noteBlock + hold) {
            VstMidiEvent e{};
            e.type = kVstMidiType;
            e.byteSize = sizeof e;
            e.midiData[0] = (char)(k == noteBlock ? 0x90 : 0x80);
            e.midiData[1] = (char)n;
            e.midiData[2] = (char)(k == noteBlock ? vel : 0);
            VstEvents ev{};
            ev.numEvents = 1;
            ev.events[0] = (VstEvent*)&e;
            fx->dispatcher(fx, effProcessEvents, 0, 0, &ev, 0.0f);
        }
        fx->processReplacing(fx, nullptr, o, B);
        out.insert(out.end(), l.begin(), l.end());
        ti.samplePos += B;
        ti.ppqPos = ti.samplePos / 44100.0 * 170.0 / 60.0;
        ti.flags &= ~kVstTransportChanged;
        if (k % 7 == 6) probe();
    }
    return out;
}
static double rms(const std::vector<float>& a) { double s = 0; for (float v : a) s += (double)v * v; return std::sqrt(s / a.size()); }

int main(int argc, char** argv)
{
    void* h = dlopen(argv[1], RTLD_NOW);
    if (!h) { std::printf("FAIL  %s\n", dlerror()); return 1; }
    fx = ((AEffect * (*)(audioMasterCallback)) dlsym(h, "VSTPluginMain"))(host);
    fx->dispatcher(fx, effOpen, 0, 0, nullptr, 0.0f);
    fx->dispatcher(fx, effSetSampleRate, 0, 0, nullptr, 44100.0f);
    fx->dispatcher(fx, effSetBlockSize, 0, 128, nullptr, 0.0f);
    int ub = P("User Break"), slices = P("Slices"), mode = P("Chop Mode"), ordOn = P("Order On"), rec = P("Chop REC"),
        clr = P("Ord Clear"), undo = P("Ord Undo"), info = P("Loop Info"), slice = P("Play Slice"), step = P("Play Step"),
        pos = P("Play Pos"), w1 = P("Wave 1"), kv = P("Kick Vol"), dv = P("Drums Vol");
    int ord[32], padfx[32];
    for (int i = 0; i < 32; ++i) {
        ord[i] = P(("Ord " + std::to_string(i + 1)).c_str());
        char nm[16];
        std::snprintf(nm, sizeof nm, "FX %c%02d", i < 16 ? 'B' : 'C', i % 16 + 1);
        padfx[i] = P(nm);
    }
    fx->setParameter(fx, kv, 0.0f);            // the loop alone
    fx->setParameter(fx, dv, 0.0f);
    setChoice(ub, 1, 33);                      // the test's own loop

    // 1. the display: the loop's info, the wave, the playhead moving, the steps counting
    std::set<std::string> posSeen, stepSeen;
    std::vector<float> plain = render(3.0, [&] { posSeen.insert(D(pos)); stepSeen.insert(D(step)); });
    check(D(info).find("170.0 BPM  2 BARS  32 SL") == 0, "Loop Info: " + D(info));
    check(fx->getParameter(fx, w1) > 0.0f, "the wave is drawn (Wave 1 " + D(w1) + ")");
    check(posSeen.size() > 30, "the playhead moves across the wave (" + std::to_string(posSeen.size()) + " columns)");
    check(stepSeen.size() >= 32, "Play Step counts the order's 32 steps (" + std::to_string(stepSeen.size()) + ")");
    std::set<int> hues;
    for (int c = 0; c < 64; ++c) hues.insert(hueOf(w1 + c));
    check(hues.size() >= 3, "the wave is coloured by its bands (" + std::to_string(hues.size()) + " colours)");
    {
        int lit = 0;
        render(1.0, [&] { for (int c = 0; c < 64; ++c) lit += hueOf(w1 + c) == 6; });
        check(lit > 0, "the slice playing is lit on the wave (" + std::to_string(lit) + ")");
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(60));   // (the worker tells the MPC every 10 ms)
    std::set<int> toldNow;
    { std::lock_guard<std::mutex> g(toldM); toldNow = told; }
    check(toldNow.count(pos) && toldNow.count(w1) && toldNow.count(step), "the display is told to the MPC (" +
                                                                    std::to_string(toldNow.size()) + " parameters)");
    bool autoOk = true;
    for (int i : toldNow) autoOk = autoOk && fx->dispatcher(fx, effCanBeAutomated, i, 0, nullptr, 0.0f) == 0;
    check(autoOk, "what the plugin tells the MPC is never automated");

    // 2. the order: every step slice 5 -> only slice 5 sounds
    for (int i = 0; i < 32; ++i) setChoice(ord[i], 2 + 4, 66);
    std::set<std::string> sl;
    render(2.0, [&] { sl.insert(D(slice)); });
    std::string all;
    for (auto& s : sl) all += s + " ";
    check(sl.size() <= 2 && sl.count("SL 5  B05"), "an order of slice 5 plays slice 5 alone (and says its pad): " + all);
    fx->setParameter(fx, ordOn, 0.0f);         // Order Off: the loop again
    sl.clear();
    render(2.0, [&] { sl.insert(D(slice)); });
    check(sl.size() > 8, "Order Off plays the loop's own slices (" + std::to_string(sl.size()) + " seen)");
    fx->setParameter(fx, ordOn, 1.0f);

    // 3. SLICES 8, GRID then HITS: the loop in 8, the info says so
    fx->setParameter(fx, clr, 1.0f);
    render(0.1, [] {});
    std::vector<float> w32(64), w8(64);
    for (int c = 0; c < 64; ++c) w32[c] = fx->getParameter(fx, w1 + c);
    setChoice(slices, 2, 7);
    sl.clear();
    render(3.2, [&] { sl.insert(D(slice)); });
    for (int c = 0; c < 64; ++c) w8[c] = fx->getParameter(fx, w1 + c);
    check(w8 != w32, "the wave shows the new cut (its slices' colours)");
    int top = 0;
    for (auto& s : sl) if (s.size() > 3) top = std::max(top, std::atoi(s.c_str() + 3));
    check(top == 8, "SLICES 8: slices up to " + std::to_string(top) + " (" + D(info) + ")");
    setChoice(mode, 1, 4);
    render(0.5, [] {});
    check(D(info).find("8 SL HITS") != std::string::npos, "HITS: " + D(info));
    setChoice(slices, 0, 7);
    setChoice(mode, 0, 4);

    // 4. CHOP REC ALWAYS: slice pad 3 (note 55) pressed while playing goes into the order; Ord Undo takes it back
    fx->setParameter(fx, clr, 1.0f);
    render(0.1, [] {});
    setChoice(rec, 2, 3);
    render(1.0, [] {}, 55, 0.4);
    int got = -1;
    for (int i = 0; i < 32; ++i) if (D(ord[i]) == "3") got = i;
    check(got >= 0, "CHOP REC wrote slice 3 into Ord " + std::to_string(got + 1));
    setChoice(rec, 0, 3);
    fx->setParameter(fx, undo, 1.0f);
    render(0.1, [] {});
    check(got >= 0 && D(ord[got]) == "--", "Ord Undo takes the take back (Ord " + std::to_string(got + 1) + " " +
                                               (got >= 0 ? D(ord[got]) : "") + ")");

    // 5. PAD FX: every slice GHOST -> the loop much quieter (the RAW sound: LOAF's and CHOPPAH's limiter push it back up)
    setChoice(P("Sound"), 2, 3);
    plain = render(3.0, [] {});
    for (int i = 0; i < 32; ++i) setChoice(padfx[i], 16, 18);
    std::vector<float> ghost = render(3.0, [] {});
    std::printf("      loop RMS %.4f, every pad GHOST %.4f\n", rms(plain), rms(ghost));
    check(rms(ghost) < rms(plain) * 0.6, "PAD FX GHOST quiets its slices");

    // 6. the slice editor: a touch on the wave opens the slice under the finger; its settings are its own
    for (int i = 0; i < 32; ++i) setChoice(padfx[i], 0, 18);
    int edit = P("Edit Slice"), touch = P("Wave Touch"), pre = P("Slice Preset"), sfx = P("Slice FX"), amt = P("FX Amount"),
        lvl = P("Slice Level"), ppitch = P("Pad Pitch"), next = P("Next Slice"), prev = P("Prev Slice"),
        all2 = P("Copy To All"), reset = P("Reset Slice"), hear = P("Hear Slice"), count = P("Slice Count");
    plain = render(3.0, [] {});
    check(D(count) == "32 SLICES", "Slice Count: " + D(count));
    setChoice(touch, 11, 65);                  // column 11 of 64: slice 6 of 32
    check(D(edit) == "SLICE 6  PAD B06", "a touch on the wave's column 11 edits " + D(edit));
    check(D(sfx) == "OFF" && D(lvl).find("100") == 0, "the editor shows slice 6: " + D(sfx) + ", level " + D(lvl));
    render(0.1, [] {});
    int w11 = hueOf(w1 + 11), w30 = hueOf(w1 + 30);
    check(w11 == 7 && w30 != 7, "the wave shows slice 6 in the editor's colour (" + std::to_string(w11) + ", " +
                                    std::to_string(w30) + ")");
    fx->setParameter(fx, lvl, 0.2f);
    check(D(padfx[5]) == "CUSTOM" && D(pre) == "CUSTOM", "a slice edited by hand: FX B06 " + D(padfx[5]) + ", preset " + D(pre));
    fx->setParameter(fx, next, 1.0f);
    render(0.05, [] {});
    check(D(edit) == "SLICE 7  PAD B07" && D(lvl).find("100") == 0, "NEXT: " + D(edit) + ", level " + D(lvl));
    fx->setParameter(fx, prev, 1.0f);
    render(0.05, [] {});
    check(D(edit) == "SLICE 6  PAD B06" && D(lvl).find("20") == 0, "PREV: " + D(edit) + ", level " + D(lvl));
    setChoice(pre, 12, 18);                    // ECHO +
    check(D(padfx[5]) == "ECHO +" && D(sfx) == "ECHO" && D(amt) == "SEND 100%",
          "a preset in the editor: FX B06 " + D(padfx[5]) + ", " + D(sfx) + " " + D(amt));
    fx->setParameter(fx, lvl, 0.15f);
    fx->setParameter(fx, all2, 1.0f);
    render(0.05, [] {});
    check(D(padfx[31]) == "CUSTOM", "COPY TO ALL: FX C16 " + D(padfx[31]));
    std::vector<float> quiet = render(3.0, [] {});
    std::printf("      loop RMS %.4f, every slice at level 15 %.4f\n", rms(plain), rms(quiet));
    check(rms(quiet) < rms(plain) * 0.6, "every slice's level from the editor quiets the loop");
    // the slices' settings saved with the project
    void* chunk = nullptr;
    VstIntPtr sz = fx->dispatcher(fx, effGetChunk, 0, 0, &chunk, 0.0f);
    std::vector<uint8_t> saved((uint8_t*)chunk, (uint8_t*)chunk + sz);
    fx->setParameter(fx, reset, 1.0f);
    render(0.05, [] {});
    check(D(padfx[5]) == "OFF" && D(sfx) == "OFF" && D(lvl).find("100") == 0, "RESET: slice 6 " + D(padfx[5]) + ", level " + D(lvl));
    fx->dispatcher(fx, effSetChunk, 0, (VstIntPtr)saved.size(), saved.data(), 0.0f);
    check(D(edit) == "SLICE 6  PAD B06", "a project loaded: the editor where it was (" + D(edit) + ")");
    setChoice(touch, 11, 65);
    check(D(padfx[5]) == "CUSTOM" && D(sfx) == "ECHO" && D(lvl).find("15") == 0,
          "a project loaded: slice 6 as saved (" + D(padfx[5]) + ", " + D(sfx) + ", level " + D(lvl) + ")");
    fx->setParameter(fx, P("Key Pitch"), 17.0f / 24.0f);   // BREAK's KEY PITCH +5: every slice's pad
    check(D(ppitch).find("5") == 0, "Key Pitch sets every slice's pad pitch (" + D(ppitch) + ")");
    // stopped, a slice touched is heard
    {
        const int B = 128;
        std::vector<float> l(B), r(B);
        float* o[2] = {l.data(), r.data()};
        ti = VstTimeInfo();
        ti.sampleRate = 44100.0;
        ti.tempo = 170.0;
        ti.flags = kVstTempoValid;
        fx->setParameter(fx, reset, 1.0f);       // (slice 6 as new, then every slice as it: no echo left ringing)
        fx->processReplacing(fx, nullptr, o, B);
        fx->setParameter(fx, all2, 1.0f);
        double e0 = 0.0, e1 = 0.0;
        for (int k = 0; k < 1500; ++k) fx->processReplacing(fx, nullptr, o, B);
        for (int k = 0; k < 60; ++k) { fx->processReplacing(fx, nullptr, o, B); for (float v : l) e0 += (double)v * v; }
        setChoice(touch, 40, 65);
        for (int k = 0; k < 60; ++k) { fx->processReplacing(fx, nullptr, o, B); for (float v : l) e1 += (double)v * v; }
        std::printf("      stopped: energy %.5f before, %.5f after the touch\n", e0, e1);
        check(e1 > 10.0 * e0 + 1e-6, "stopped, the slice touched is heard (" + D(edit) + ")");
        fx->setParameter(fx, hear, 1.0f);
        fx->processReplacing(fx, nullptr, o, B);
        check(fx->getParameter(fx, hear) < 0.5f, "HEAR goes back up after its press");
    }

    // 7. a slice's pad held: the editor on its slice (not heard again), HELD shown; its filter
    {
        int held = P("Held Slice"), sfilt = P("Slice Filter"), scut = P("Slice Cutoff"), sres = P("Slice Res");
        fx->setParameter(fx, reset, 1.0f);
        render(0.05, [] {});
        fx->setParameter(fx, all2, 1.0f);       // (every slice as new)
        std::set<std::string> hs;
        render(1.0, [&] { hs.insert(D(held)); }, 53 + 9, 0.3);   // pad B10
        check(D(edit) == "SLICE 10  PAD B10", "pad B10 pressed: the editor on " + D(edit));
        check(hs.count("HELD  B10") == 1, "while it is held: HELD  B10 shown");
        check(D(held) == "", "let go: nothing held (" + D(held) + ")");
        check(D(sfilt) == "OFF" && D(scut) == "1.3 kHz", "a slice's filter: " + D(sfilt) + " " + D(scut) + " " + D(sres));
        plain = render(3.0, [] {});
        setChoice(sfilt, 2, 4);                  // HI-PASS
        fx->setParameter(fx, scut, 0.9f);
        fx->setParameter(fx, sres, 0.0f);
        check(D(sfilt) == "HI-PASS" && D(scut).find("kHz") != std::string::npos, "the filter set: " + D(sfilt) + " " + D(scut));
        check(D(padfx[9]) == "OFF", "a filter is not an effect: FX B10 still " + D(padfx[9]));
        fx->setParameter(fx, all2, 1.0f);
        render(0.05, [] {});
        std::vector<float> thin = render(3.0, [] {});
        std::printf("      loop RMS %.4f, every slice HI-PASS %.4f\n", rms(plain), rms(thin));
        check(rms(thin) < rms(plain) * 0.5, "every slice's HI-PASS thins the loop");
        void* ch2 = nullptr;
        VstIntPtr n2 = fx->dispatcher(fx, effGetChunk, 0, 0, &ch2, 0.0f);
        std::vector<uint8_t> sv((uint8_t*)ch2, (uint8_t*)ch2 + n2);
        fx->setParameter(fx, reset, 1.0f);
        render(0.05, [] {});
        check(D(sfilt) == "OFF", "RESET: the filter off");
        fx->dispatcher(fx, effSetChunk, 0, (VstIntPtr)sv.size(), sv.data(), 0.0f);
        setChoice(touch, 19, 65);                // column 19: slice 10
        check(D(sfilt) == "HI-PASS", "a project loaded: slice 10's filter as saved (" + D(sfilt) + ")");
        check(fx->dispatcher(fx, effCanBeAutomated, sfilt, 0, nullptr, 0.0f) == 0, "the editor's own knobs never automated");
    }

    // 9. TRANSIENT: the loop cut on its hits (its 8ths here); CHOP SENS; the chop editor: a slice's start moved (its
    //    neighbour's end with it: MANUAL), SPLIT, MERGE, SNAP TO HIT, the cut kept with the project, AUTO CHOP
    {
        int sens = P("Chop Sens"), cst = P("Slice Start"), cen = P("Slice End"), zoom = P("Zoom"), split = P("Split"),
            merge = P("Merge"), snap = P("Snap To Hit"), autoc = P("Auto Chop"), cinfo = P("Cut Info"), zs = P("Zoom Start"),
            zz = P("Zoom 1"), cundo = P("Cut Undo");
        auto nSl = [&] { std::string i = D(info); size_t k = i.find(" SL"); size_t b = i.rfind("  ", k);
                         return k == std::string::npos || b == std::string::npos ? -1 : std::atoi(i.c_str() + b + 2); };
        fx->setParameter(fx, edit, 0.0f);
        setChoice(mode, 2, 4);
        setChoice(slices, 0, 7);
        render(0.3, [] {});
        int nAuto = nSl();
        check(D(mode) == "TRANSIENT" && nAuto == 16, "TRANSIENT, AUTO: the loop's 16 hits (" + D(info) + ")");
        fx->setParameter(fx, sens, 0.0f);
        render(0.1, [] {});
        int nLow = nSl();
        fx->setParameter(fx, sens, 0.5f);
        render(0.1, [] {});
        check(nLow >= 4 && nLow < nAuto, "CHOP SENS 0: the loudest hits alone (" + std::to_string(nLow) + " slices)");
        check(nSl() == nAuto, "CHOP SENS 50 again: " + std::to_string(nSl()) + " slices");
        setChoice(slices, 2, 7);
        render(0.1, [] {});
        check(nSl() == 8, "TRANSIENT, SLICES 8: the 8 strongest hits (" + D(info) + ")");
        setChoice(slices, 0, 7);
        render(0.1, [] {});

        // the editor on slice 5: FIT SLICE; its start moved earlier by the knob
        setChoice(zoom, 0, 8);
        setChoice(edit, 5, 33);
        render(0.1, [] {});
        double s0 = std::atof(D(cst).c_str()), e0 = std::atof(D(cen).c_str());
        float k0 = fx->getParameter(fx, cst);
        check(e0 > s0 && s0 > 0.0 && k0 > 0.05f && k0 < 0.5f, "EDIT slice 5: " + D(cst) + " to " + D(cen) + " (" + D(cinfo) + ")");
        check(fx->getParameter(fx, zs) < 1.0f && fx->getParameter(fx, zz) >= 0.0f, "the zoom shows its start marker");
        fx->setParameter(fx, cst, k0 * 0.5f);
        render(0.1, [] {});
        double s1 = std::atof(D(cst).c_str());
        check(s1 < s0 - 0.005 && D(mode) == "MANUAL" && D(cinfo).find("MANUAL") != std::string::npos,
              "START moved: " + D(cst) + " (was " + std::to_string(s0) + "), " + D(mode) + " (" + D(cinfo) + ")");
        setChoice(edit, 4, 33);
        render(0.05, [] {});
        check(std::fabs(std::atof(D(cen).c_str()) - s1) < 0.0005, "slice 4 ends where 5 starts now (" + D(cen) + ")");
        setChoice(edit, 5, 33);
        render(0.05, [] {});
        fx->setParameter(fx, snap, 1.0f);
        render(0.05, [] {});
        check(std::fabs(std::atof(D(cst).c_str()) - s0) < 0.003, "SNAP TO HIT: back on its hit (" + D(cst) + ")");
        check(fx->getParameter(fx, snap) < 0.5f, "SNAP TO HIT goes back up");
        fx->setParameter(fx, cst, k0 * 0.5f);
        render(0.05, [] {});
        s1 = std::atof(D(cst).c_str());

        // SPLIT, MERGE
        fx->setParameter(fx, split, 1.0f);
        render(0.05, [] {});
        check(nSl() == nAuto + 1, "SPLIT: " + std::to_string(nSl()) + " slices");
        double sEnd = std::atof(D(cen).c_str());
        check(sEnd > s1 && sEnd < e0, "SPLIT: slice 5 ends inside (" + D(cst) + " to " + D(cen) + ")");
        fx->setParameter(fx, merge, 1.0f);
        render(0.05, [] {});
        check(nSl() == nAuto && std::fabs(std::atof(D(cen).c_str()) - e0) < 0.0005, "MERGE: " + std::to_string(nSl()) +
                                                                                       " slices, slice 5 to " + D(cen));
        // the cut kept with the project; AUTO CHOP lets it go
        void* c9 = nullptr;
        VstIntPtr n9 = fx->dispatcher(fx, effGetChunk, 0, 0, &c9, 0.0f);
        std::vector<uint8_t> sv9((uint8_t*)c9, (uint8_t*)c9 + n9);
        fx->setParameter(fx, autoc, 1.0f);
        render(0.1, [] {});
        check(D(mode) == "TRANSIENT" && std::fabs(std::atof(D(cst).c_str()) - s0) < 0.0005,
              "AUTO CHOP: TRANSIENT again, slice 5 from " + D(cst));
        // UNDO: step by step back (AUTO CHOP, MERGE, SPLIT, the second move)
        fx->setParameter(fx, cundo, 1.0f);
        render(0.05, [] {});
        check(D(mode) == "MANUAL" && nSl() == nAuto && std::fabs(std::atof(D(cst).c_str()) - s1) < 0.0005,
              "UNDO: AUTO CHOP undone, the player's cut back (" + D(mode) + ", slice 5 from " + D(cst) + ")");
        check(fx->getParameter(fx, cundo) < 0.5f, "UNDO goes back up");
        fx->setParameter(fx, cundo, 0.0f);      // (as the MPC presses it again: its toggle back to 0)
        render(0.05, [] {});
        check(nSl() == nAuto + 1 && std::fabs(std::atof(D(cen).c_str()) - sEnd) < 0.0005,
              "UNDO: MERGE undone (" + std::to_string(nSl()) + " slices, slice 5 to " + D(cen) + ")");
        fx->setParameter(fx, cundo, 1.0f);
        render(0.05, [] {});
        check(nSl() == nAuto && std::fabs(std::atof(D(cst).c_str()) - s1) < 0.0005, "UNDO: SPLIT undone (" +
              std::to_string(nSl()) + " slices)");
        fx->setParameter(fx, cundo, 1.0f);
        render(0.05, [] {});
        check(std::fabs(std::atof(D(cst).c_str()) - s0) < 0.003 && D(mode) == "MANUAL",
              "UNDO: the start's move undone, on its hit again (" + D(cst) + ")");
        fx->dispatcher(fx, effSetChunk, 0, (VstIntPtr)sv9.size(), sv9.data(), 0.0f);
        render(0.2, [] {});
        check(D(mode) == "MANUAL" && std::fabs(std::atof(D(cst).c_str()) - s1) < 0.0005,
              "a project loaded: its own cut again (" + D(mode) + ", slice 5 from " + D(cst) + ")");
        fx->setParameter(fx, cundo, 1.0f);
        render(0.05, [] {});
        check(D(mode) == "MANUAL" && std::fabs(std::atof(D(cst).c_str()) - s1) < 0.0005,
              "UNDO after a project loaded: nothing (its steps let go)");
        std::set<std::string> heard;
        render(3.0, [&] { heard.insert(D(slice)); });
        check(heard.size() > 8, "the cut played (" + std::to_string(heard.size()) + " slices seen)");
        fx->setParameter(fx, autoc, 1.0f);
        fx->setParameter(fx, edit, 0.0f);
        setChoice(mode, 0, 4);
        setChoice(slices, 0, 7);
        render(0.1, [] {});
    }

    // 7b. REPEAT: each pad's LENGTH and MODE, the slice editor's PAD LENGTH / PAD MODE the same; a beat length repeats on
    //     the tempo (1/2 BEAT at 170 BPM: every 7782 samples), whatever the slice's own length
    {
        int len5 = P("Len B05"), mode5 = P("Mode B05"), edit = P("Edit Slice"), slLen = P("Pad Length"), slMode = P("Pad Mode");
        setChoice(len5, 7, 22);                    // (REPEAT's list: 1/8 .. 1 BAR in beats, then in slices)
        render(0.1, [] {});
        check(D(len5) == "1 BEAT", "REPEAT Len B05: " + D(len5));
        setChoice(edit, 5, 33);
        render(0.1, [] {});
        check(D(slLen) == "1 BEAT", "the editor on slice 5 shows the same PAD LENGTH (" + D(slLen) + ")");
        setChoice(slLen, 2, 22);                   // (the editor's: slices first, then beats)
        setChoice(slMode, 2, 4);
        render(0.1, [] {});
        check(D(len5) == D(slLen) && D(mode5) == D(slMode), "and back: Len B05 " + D(len5) + ", Mode B05 " + D(mode5));
        setChoice(mode5, 0, 4);
        fx->setParameter(fx, edit, 0.0f);
        auto corr = [](const std::vector<float>& x, size_t a, size_t z, size_t lag) {   // (of the envelopes, 3.3 ms a point)
            std::vector<double> e;
            for (size_t i = a; i + 441 < z + lag; i += 147) {
                double q = 0;
                for (size_t j = i; j < i + 441; ++j) q += (double)x[j] * x[j];
                e.push_back(std::sqrt(q / 441));
            }
            size_t L = (size_t)std::lround(lag / 147.0), N = e.size() - L;
            double ma = 0, mb = 0, xy = 0, xx = 0, yy = 0;
            for (size_t i = 0; i < N; ++i) { ma += e[i]; mb += e[i + L]; }
            ma /= N, mb /= N;
            for (size_t i = 0; i < N; ++i) {
                xy += (e[i] - ma) * (e[i + L] - mb); xx += (e[i] - ma) * (e[i] - ma); yy += (e[i + L] - mb) * (e[i + L] - mb);
            }
            return xx > 0 && yy > 0 ? xy / std::sqrt(xx * yy) : 0.0;
        };
        int lplay = P("Loop Play");
        setChoice(lplay, 1, 3);                    // (PADS ONLY: the pad alone, no loop under it)
        setChoice(len5, 4, 22);                    // 1/2 BEAT
        render(0.1, [] {});
        std::vector<float> half = render(2.2, [] {}, 53 + 4, 0.2, 600);
        setChoice(len5, 10, 22);                   // 1 BAR
        render(0.1, [] {});
        std::vector<float> bar = render(2.2, [] {}, 53 + 4, 0.2, 600);
        size_t a0 = 44100 / 2, z0 = a0 + 30000;
        double ch = corr(half, a0, z0, 7782), cb = corr(bar, a0, z0, 7782);
        std::printf("      REPEAT 1/2 BEAT: the sound again a half beat on %.3f (1 BAR: %.3f)\n", ch, cb);
        check(D(len5) == "1 BAR" && ch > 0.9 && cb < ch - 0.2, "a held pad on 1/2 BEAT repeats every half beat");
        setChoice(lplay, 0, 3);
        setChoice(len5, 14, 22);                   // (back to 1 SLICE)
        render(0.1, [] {});
    }

    // 7c. MIX's meters: the output's peaks while the loop plays, nothing once it is quiet
    {
        int ml = P("Meter L"), mr = P("Meter R"), gr = P("Meter GR");
        float hi = 0.0f, hiR = 0.0f;
        render(1.0, [&] { hi = std::max(hi, fx->getParameter(fx, ml)); hiR = std::max(hiR, fx->getParameter(fx, mr)); });
        std::printf("      meters: L %.2f R %.2f, limiter %s\n", hi, hiR, D(gr).c_str());
        check(hi > 0.5f && hiR > 0.5f, "the meters show the loop playing");
        check(fx->dispatcher(fx, effCanBeAutomated, ml, 0, nullptr, 0.0f) == 0, "and are never automated");
    }

    // 8. the SAMPLE page: the drive browsed, a loop and a clap loaded from it; the exports; LOOP PLAY; the velocity;
    //    the places loaded again with the project
    {
        std::string root = std::getenv("MPC_PLUGIN_FOLDER");
        for (int k = 0; k < 2; ++k) root = root.substr(0, root.find_last_of('/'));
        int brs = P("Browse"), row = P("Browse Row"), up = P("Folder Up"), to = P("Load To"), path = P("Browse Path"),
            info = P("Browse Info"), r1 = P("Browse 1"), autoH = P("Auto Hear"), clapS = P("Clap Smp"),
            expM = P("Export MIDI"), expS = P("Export Slices"), lplay = P("Loop Play"), velo = P("Velocity"),
            resmp = P("Resample"), rinfo = P("Rec Info");
        (void)brs;
        const int B = 128;
        std::vector<float> l(B), r(B);
        float* o[2] = {l.data(), r.data()};
        ti = VstTimeInfo();
        ti.sampleRate = 44100.0;
        ti.tempo = 170.0;
        ti.flags = kVstTempoValid;
        auto pump = [&](double sec) {
            for (int k = 0; k < (int)(sec * 44100.0) / B; ++k) {
                fx->processReplacing(fx, nullptr, o, B);
                if (k % 8 == 0) usleep(1000);
            }
        };
        auto until = [&](auto cond, double sec) {
            for (int k = 0; k < (int)(sec * 50) && !cond(); ++k) pump(0.02);
            return cond();
        };
        auto rowOf = [&](const std::string& s) {
            for (int k = 0; k < 10; ++k)
                if (D(r1 + 2 * k).find(s) != std::string::npos) return k;
            return -1;
        };
        auto touch = [&](int k, int times = 2) {   // a touch on the row (a folder opens), again: a file loads
            for (int t = 0; t < times; ++t) {
                fx->setParameter(fx, row, (float)(k + 1) / 10.0f);
                pump(0.03);
            }
        };
        fx->setParameter(fx, autoH, 0.0f);
        CHECKU(until([&] { return D(path) == "DRIVES" && rowOf("(THIS DRIVE)") >= 0; }, 3.0),
              "the SAMPLE page lists the drives (" + D(path) + ", " + D(r1) + ")");
        touch(rowOf("(THIS DRIVE)"), 1);
        CHECKU(until([&] { return rowOf("Loops /") >= 0; }, 3.0), "one touch: the drive opened: " + D(path) + " (" + D(r1) + ")");
        check(D(r1) == ".. BACK", "a folder's first row: " + D(r1));
        touch(rowOf("Loops /"), 1);
        CHECKU(until([&] { return rowOf("dnb loop 172.wav") >= 0; }, 3.0), "its folder Loops: " + D(r1) + " / " + D(r1 + 2));
        touch(0, 1);                            // .. BACK: the drive again, then Loops once more
        CHECKU(until([&] { return rowOf("Loops /") >= 0; }, 3.0), ".. BACK: " + D(path));
        // UP as the MPC presses it: its one-button toggle sends 1, then 0, then 1 ... (each a press)
        fx->setParameter(fx, up, 1.0f);
        CHECKU(until([&] { return D(path) == "DRIVES"; }, 3.0), "UP (the MPC's 1): " + D(path));
        touch(rowOf("(THIS DRIVE)"), 1);
        CHECKU(until([&] { return rowOf("Loops /") >= 0; }, 3.0), "the drive again: " + D(path));
        fx->setParameter(fx, up, 0.0f);
        CHECKU(until([&] { return D(path) == "DRIVES"; }, 3.0), "UP again (the MPC's 0): " + D(path));
        touch(rowOf("(THIS DRIVE)"), 1);
        CHECKU(until([&] { return rowOf("Loops /") >= 0; }, 3.0), "and the drive: " + D(path));
        touch(rowOf("Loops /"), 1);
        CHECKU(until([&] { return rowOf("dnb loop 172.wav") >= 0; }, 3.0), "Loops: " + D(r1 + 2));
        setChoice(to, 0, 4);
        touch(rowOf("dnb loop 172.wav"));
        CHECKU(until([&] { return D(ub) == "DNB LOOP 172"; }, 5.0), "loaded as a break: User Break " + D(ub) + " (" + D(info) + ")");
        render(0.3, [] {});
        check(D(info) == "DNB LOOP 172: 8 SLICES" && D(P("Loop Info")).find("172.0 BPM  1 BAR  8 SL") == 0,
              "it plays, chopped on its 8 hits: " + D(P("Loop Info")));
        check(D(mode) == "TRANSIENT" && D(slices) == "AUTO", "an import chops on the hits: " + D(mode) + " " + D(slices));
        setChoice(to, 3, 4);
        touch(rowOf("clap one.wav"));
        CHECKU(until([&] { return D(clapS) == "CLAP ONE"; }, 5.0), "loaded as the clap's one-shot: " + D(clapS));
        fx->setParameter(fx, up, 1.0f);
        CHECKU(until([&] { return rowOf("Loops /") >= 0; }, 3.0), "FOLDER UP: " + D(path));

        // EXPORT MIDI: the order as notes (slice 5, a rest, then the loop's own slices on the 8ths: 2..8)
        for (int i = 0; i < 32; ++i) setChoice(ord[i], 0, 66);
        setChoice(ord[0], 2 + 4, 66);
        setChoice(ord[1], 1, 66);
        fx->setParameter(fx, ordOn, 1.0f);
        fx->setParameter(fx, expM, 1.0f);
        CHECKU(until([&] { return D(info) == "MIDI IN K-GLITCH/EXPORTS"; }, 3.0), "EXPORT MIDI: " + D(info));
        std::string mid = root + "/K-GLITCH/Exports/DNB LOOP 172 ORDER 170.mid";
        std::ifstream mf(mid, std::ios::binary);
        std::vector<uint8_t> m((std::istreambuf_iterator<char>(mf)), std::istreambuf_iterator<char>());
        int ons = 0, first = -1;
        for (size_t i = 22; i + 2 < m.size(); ++i)
            if (m[i] == 0x90 && m[i + 2] == 100) { ++ons; if (first < 0) first = m[i + 1]; }
        check(m.size() > 22 && m[0] == 'M' && m[1] == 'T' && ons == 8 && first == 57,
              "the .mid: " + std::to_string(ons) + " notes, the first " + std::to_string(first) + " (" + mid + ")");
        fx->setParameter(fx, expS, 1.0f);
        CHECKU(until([&] { return D(info) == "8 SLICES + .XPM IN EXPORTS"; }, 3.0), "EXPORT SLICES: " + D(info));
        int wavs = 0;
        if (DIR* dd = opendir((root + "/K-GLITCH/Exports/DNB LOOP 172 SLICES").c_str())) {
            while (dirent* e = readdir(dd)) wavs += std::strstr(e->d_name, ".wav") != nullptr;
            closedir(dd);
        }
        check(wavs == 8, "8 .wav in its folder (" + std::to_string(wavs) + ")");
        {                                       // the MPC drum program: 128 pads, the 8 slices on B01-B08 (notes 53-60)
            std::ifstream xf(root + "/K-GLITCH/Exports/DNB LOOP 172 SLICES/DNB LOOP 172.xpm", std::ios::binary);
            std::string x((std::istreambuf_iterator<char>(xf)), std::istreambuf_iterator<char>());
            auto count = [&](const std::string& s) { size_t n = 0; for (size_t a = x.find(s); a != std::string::npos; a = x.find(s, a + 1)) ++n; return n; };
            size_t b01 = x.find("<Instrument number=\"17\">"), b01s = x.find("<SampleName>DNB LOOP 172 B01</SampleName>");
            size_t pn17 = x.find("<PadNote number=\"17\">");
            check(x.compare(0, 5, "<?xml") == 0 && x.size() > 20 && x.compare(x.size() - 15, 15, "</MPCVObject>\r\n") == 0 &&
                  count("<Instrument number=") == 128 && count("<SampleName>DNB LOOP 172 ") == 8 &&
                  b01 != std::string::npos && b01s > b01 && b01s < x.find("<Instrument number=\"18\">") &&
                  pn17 != std::string::npos && x.find("<Note>53</Note>", pn17) == pn17 + 31,
                  "the .xpm: 128 pads, 8 slices from B01 (note 53), " + std::to_string(x.size()) + " bytes");
        }
        for (int i = 0; i < 32; ++i) setChoice(ord[i], 0, 66);

        // RESAMPLE: a press records K-GLITCH's output, a press again ends it: a 24-bit stereo .wav, the SAMPLE page on it
        check(D(rinfo) == "PRESS RESAMPLE TO RECORD", "RESAMPLE: " + D(rinfo));
        fx->setParameter(fx, resmp, 1.0f);
        render(1.0, [] {});
        check(D(rinfo).compare(0, 5, "REC  ") == 0, "RESAMPLE recording: " + D(rinfo));
        fx->setParameter(fx, resmp, 1.0f);
        CHECKU(until([&] { return D(info).compare(0, 10, "RESAMPLED ") == 0; }, 3.0), "RESAMPLE ended: " + D(info));
        {
            std::ifstream rf(root + "/K-GLITCH/Exports/Resample/RESAMPLE 170 BPM.wav", std::ios::binary);
            std::vector<uint8_t> w((std::istreambuf_iterator<char>(rf)), std::istreambuf_iterator<char>());
            auto u32 = [&](size_t a) { return (uint32_t)w[a] | (uint32_t)w[a + 1] << 8 | (uint32_t)w[a + 2] << 16 | (uint32_t)w[a + 3] << 24; };
            uint32_t frames = w.size() >= 44 ? u32(40) / 6u : 0u;
            double e = 0.0;
            for (size_t a = 44; a + 3 <= w.size(); a += 3) {
                int32_t v = (int32_t)((uint32_t)w[a] << 8 | (uint32_t)w[a + 1] << 16 | (uint32_t)w[a + 2] << 24) >> 8;
                e += (double)v * v;
            }
            double lv = frames ? std::sqrt(e / (2.0 * frames)) / 8388607.0 : 0.0;
            check(w.size() >= 44 && w[22] == 2 && w[34] == 24 && u32(24) == 44100u && w.size() == 44u + frames * 6u &&
                  frames > 43000u && frames < 45100u && lv > 0.01,
                  "the .wav: " + std::to_string(frames) + " frames, 24-bit stereo, level " + std::to_string(lv));
        }
        check(D(path).find("Resample") != std::string::npos && D(rinfo).find("S IN EXPORTS/RESAMPLE") != std::string::npos,
              "the SAMPLE page on it (" + D(path) + "), " + D(rinfo));
        check(fx->getParameter(fx, resmp) < 0.5f, "RESAMPLE goes back up");
        fx->setParameter(fx, up, 1.0f);
        CHECKU(until([&] { return rowOf("Resample /") >= 0; }, 3.0), "FOLDER UP: " + D(path));

        // LOOP PLAY: PADS ONLY: nothing plays with the MPC but the pads (its sequence); D01 GATE: the loop while D01 held
        setChoice(lplay, 1, 3);
        std::vector<float> nv = render(2.0, [] {});
        double none = rms(std::vector<float>(nv.begin() + nv.size() / 4, nv.end()));   // (after the loop's last tail)
        double pad = rms(render(2.0, [] {}, 53 + 4, 0.3, 120, 127));
        double soft = rms(render(2.0, [] {}, 53 + 4, 0.3, 120, 20));
        std::printf("      PADS ONLY: MPC playing %.5f, pad B05 %.4f, softly %.4f\n", none, pad, soft);
        check(none < 1e-3 && pad > 0.01, "PADS ONLY: the loop silent with the MPC, its pads heard");
        check(soft < pad * 0.5, "the pads' velocity on the slices");
        fx->setParameter(fx, velo, 0.0f);
        double flat = rms(render(2.0, [] {}, 53 + 4, 0.3, 120, 20));
        check(flat > pad * 0.8, "Velocity off: every hit full");
        fx->setParameter(fx, velo, 1.0f);
        setChoice(lplay, 2, 3);
        double g0 = rms(render(2.0, [] {})), g1 = rms(render(2.0, [] {}, 85, 0.2, 400));
        std::printf("      D01 GATE: without D01 %.5f, D01 held %.4f\n", g0, g1);
        check(g0 < 1e-3 && g1 > 0.01, "D01 GATE: the loop plays while D01 is held");
        setChoice(lplay, 0, 3);

        // the places come back with the project (a new instance: the loop and the clap loaded again from their files)
        void* c3 = nullptr;
        VstIntPtr n3 = fx->dispatcher(fx, effGetChunk, 0, 0, &c3, 0.0f);
        std::vector<uint8_t> sv((uint8_t*)c3, (uint8_t*)c3 + n3);
        fx->dispatcher(fx, effClose, 0, 0, nullptr, 0.0f);
        fx = ((AEffect * (*)(audioMasterCallback)) dlsym(h, "VSTPluginMain"))(host);
        fx->dispatcher(fx, effOpen, 0, 0, nullptr, 0.0f);
        fx->dispatcher(fx, effSetSampleRate, 0, 0, nullptr, 44100.0f);
        fx->dispatcher(fx, effSetBlockSize, 0, 128, nullptr, 0.0f);
        fx->dispatcher(fx, effMainsChanged, 0, 1, nullptr, 0.0f);
        fx->dispatcher(fx, effSetChunk, 0, (VstIntPtr)sv.size(), sv.data(), 0.0f);
        CHECKU(until([&] { return D(ub) == "DNB LOOP 172" && D(clapS) == "CLAP ONE"; }, 5.0),
              "a project loaded: its places again (" + D(ub) + ", " + D(clapS) + ")");
        render(0.3, [] {});
        check(D(P("Loop Info")).find("172.0 BPM") == 0, "and its loop plays: " + D(P("Loop Info")));

        // CAPTURE: the MPC stopped, a take at once: 1 BAR at 170 BPM, 62259 frames to the frame, the loop on the GRID
        {
            int cap = P("Capture"), capLen = P("Capture Len"), capTo = P("Capture To"), cinfo = P("Cap Info"),
                loop = P("Loop Info"), cmode = P("Chop Mode");
            setChoice(capLen, 0, 3);
            setChoice(capTo, 0, 2);
            ti.flags = kVstTempoValid;             // (the MPC stopped again: render() left it playing)
            check(D(cinfo) == "PRESS CAPTURE", "CAPTURE: " + D(cinfo));
            VstMidiEvent e{};
            e.type = kVstMidiType;
            e.byteSize = sizeof e;
            e.midiData[0] = (char)0x90;
            e.midiData[1] = (char)(53 + 4);
            e.midiData[2] = (char)110;
            VstEvents ev{};
            ev.numEvents = 1;
            ev.events[0] = (VstEvent*)&e;
            fx->dispatcher(fx, effProcessEvents, 0, 0, &ev, 0.0f);   // (pad B05 held through the take)
            fx->setParameter(fx, cap, 1.0f);
            bool armed = false, recd = false;
            CHECKU(until([&] { armed |= D(cinfo).compare(0, 5, "ARMED") == 0; recd |= D(cinfo).compare(0, 4, "REC ") == 0;
                               return D(cinfo).find("THE LOOP") != std::string::npos; }, 6.0),
                   "CAPTURE ended: " + D(cinfo));
            e.midiData[0] = (char)0x80;
            e.midiData[2] = 0;
            fx->dispatcher(fx, effProcessEvents, 0, 0, &ev, 0.0f);
            check(recd, "CAPTURE showed the bar it records");
            std::ifstream cf(root + "/K-GLITCH/Exports/Capture/CAP 01 - 170 BPM.wav", std::ios::binary);
            std::vector<uint8_t> w((std::istreambuf_iterator<char>(cf)), std::istreambuf_iterator<char>());
            auto u32 = [&](size_t a) { return (uint32_t)w[a] | (uint32_t)w[a + 1] << 8 | (uint32_t)w[a + 2] << 16 | (uint32_t)w[a + 3] << 24; };
            uint32_t frames = w.size() >= 44 ? u32(40) / 6u : 0u;
            check(w.size() >= 44 && w[34] == 24 && frames == 62259u, "the take: CAP 01 - 170 BPM.wav, " +
                  std::to_string(frames) + " frames (1 bar at 170 BPM: 62259)");
            CHECKU(until([&] { return D(loop).find("170.0 BPM") == 0; }, 3.0), "the take is the loop: " + D(loop));
            check(D(loop).find("1 BAR") != std::string::npos && D(cmode) == "GRID", "on the grid, whole: " + D(loop) +
                  " " + D(cmode));
            check(fx->getParameter(fx, cap) < 0.5f, "CAPTURE goes back up");
            setChoice(cmode, 0, 4);
        }
    }
    fx->dispatcher(fx, effClose, 0, 0, nullptr, 0.0f);
    std::printf("%s\n", fails ? "Result: FAIL" : "Result: PASS");
    return fails ? 1 : 0;
}
