// SPDX-License-Identifier: MPL-2.0
// K-GLITCH for MPC: CHOP end to end, through the native build as the MPC loads it (vst/tests/chop.sh): the order plays
// the slices asked, SLICES cuts the loop, CHOP REC writes the pads into the order, PAD FX changes a slice, the display
// (playhead, slice, step, wave, spectrum) follows the sound.
#include "mpc_vst2_abi.h"

#include <dlfcn.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include <vector>

static VstTimeInfo ti;
static VstIntPtr host(AEffect*, VstInt32 op, VstInt32, VstIntPtr, void*, float)
{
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
static void setChoice(int i, int k, int n) { fx->setParameter(fx, i, (float)k / (float)(n - 1)); }

// render sec seconds playing at 170 BPM; each 20 ms call probe(); note n (if >= 0) pressed at noteAt seconds
template <class F> static std::vector<float> render(double sec, F probe, int n = -1, double noteAt = 0.0)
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
        if (k == noteBlock || k == noteBlock + 20) {
            VstMidiEvent e{};
            e.type = kVstMidiType;
            e.byteSize = sizeof e;
            e.midiData[0] = (char)(k == noteBlock ? 0x90 : 0x80);
            e.midiData[1] = (char)n;
            e.midiData[2] = 100;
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
        std::snprintf(nm, sizeof nm, "FX %c%02d", i < 16 ? 'B' : 'D', i % 16 + 1);
        padfx[i] = P(nm);
    }
    fx->setParameter(fx, kv, 0.0f);            // the loop alone
    fx->setParameter(fx, dv, 0.0f);
    setChoice(ub, 1, 17);                      // the test's own loop

    // 1. the display: the loop's info, the wave, the playhead moving, the steps counting
    std::set<std::string> posSeen, stepSeen;
    std::vector<float> plain = render(3.0, [&] { posSeen.insert(D(pos)); stepSeen.insert(D(step)); });
    check(D(info).find("170.0 BPM  2 BARS  32 SL") == 0, "Loop Info: " + D(info));
    check(fx->getParameter(fx, w1) > 0.0f, "the wave is drawn (Wave 1 " + D(w1) + ")");
    check(posSeen.size() > 30, "the playhead moves across the wave (" + std::to_string(posSeen.size()) + " columns)");
    check(stepSeen.size() >= 32, "Play Step counts the order's 32 steps (" + std::to_string(stepSeen.size()) + ")");
    float spec = 0.0f;
    for (int b = 1; b <= 16; ++b) spec += fx->getParameter(fx, P(("Spec " + std::to_string(b)).c_str()));
    check(spec > 1.0f, "the spectrum shows the sound (sum " + std::to_string(spec) + ")");

    // 2. the order: every step slice 5 -> only slice 5 sounds
    for (int i = 0; i < 32; ++i) setChoice(ord[i], 2 + 4, 66);
    std::set<std::string> sl;
    render(2.0, [&] { sl.insert(D(slice)); });
    std::string all;
    for (auto& s : sl) all += s + " ";
    check(sl.size() <= 2 && sl.count("SLICE 5"), "an order of slice 5 plays slice 5 alone: " + all);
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
    for (auto& s : sl) if (s.size() > 6) top = std::max(top, std::atoi(s.c_str() + 6));
    check(top == 8, "SLICES 8: slices up to " + std::to_string(top) + " (" + D(info) + ")");
    setChoice(mode, 1, 2);
    render(0.5, [] {});
    check(D(info).find("8 SL HITS") != std::string::npos, "HITS: " + D(info));
    setChoice(slices, 0, 7);
    setChoice(mode, 0, 2);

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
    for (int i = 0; i < 32; ++i) setChoice(padfx[i], 16, 17);
    std::vector<float> ghost = render(3.0, [] {});
    std::printf("      loop RMS %.4f, every pad GHOST %.4f\n", rms(plain), rms(ghost));
    check(rms(ghost) < rms(plain) * 0.6, "PAD FX GHOST quiets its slices");

    fx->dispatcher(fx, effClose, 0, 0, nullptr, 0.0f);
    std::printf("%s\n", fails ? "Result: FAIL" : "Result: PASS");
    return fails ? 1 : 0;
}
