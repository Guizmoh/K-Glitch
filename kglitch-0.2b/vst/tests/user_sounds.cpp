// SPDX-License-Identifier: MPL-2.0
// K-GLITCH for MPC: the player's own sounds, end to end. The plugin (native build) loaded as the MPC loads it, with a
// break and a snare one-shot in its Content/User Breaks and Content/User Samples (vst/tests/user_sounds.sh makes them):
// they must be listed by name, a break picked must play (and differ from the bank's), a snare picked must be heard.
#include "mpc_vst2_abi.h"

#include <dlfcn.h>
#include <cmath>
#include <cstdio>
#include <cstring>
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
static void check(bool ok, const char* what)
{
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++fails;
}

static int param(const char* name)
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

static std::string display(int i)
{
    char b[64] = {0};
    fx->dispatcher(fx, effGetParamDisplay, i, 0, b, 0.0f);
    return b;
}

// seconds of the transport playing from bar 1 at 170 BPM: the left channel
static std::vector<float> render(double sec)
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
    for (int n = 0; n < (int)(sec * 44100.0) / B; ++n) {
        fx->processReplacing(fx, nullptr, o, B);
        out.insert(out.end(), l.begin(), l.end());
        ti.samplePos += B;
        ti.ppqPos = ti.samplePos / 44100.0 * 170.0 / 60.0;
        ti.flags &= ~kVstTransportChanged;
    }
    return out;
}

static double rms(const std::vector<float>& a) { double s = 0; for (float v : a) s += (double)v * v; return std::sqrt(s / a.size()); }
static double diff(const std::vector<float>& a, const std::vector<float>& b)
{
    double s = 0;
    for (size_t i = 0; i < a.size() && i < b.size(); ++i) s += (double)(a[i] - b[i]) * (a[i] - b[i]);
    return std::sqrt(s / a.size());
}

int main(int argc, char** argv)
{
    void* h = dlopen(argv[1], RTLD_NOW);
    if (!h) { std::printf("FAIL  %s\n", dlerror()); return 1; }
    auto main_ = (AEffect* (*)(audioMasterCallback))dlsym(h, "VSTPluginMain");
    fx = main_(host);
    fx->dispatcher(fx, effOpen, 0, 0, nullptr, 0.0f);
    fx->dispatcher(fx, effSetSampleRate, 0, 0, nullptr, 44100.0f);
    fx->dispatcher(fx, effSetBlockSize, 0, 128, nullptr, 0.0f);

    int ub = param("User Break"), sn = param("Snare Smp"), bl = param("Break Lvl"), kv = param("Kick Vol");
    const std::string want = argc > 2 ? argv[2] : "";
    fx->setParameter(fx, ub, 1.0f / 32.0f);
    check(display(ub) == want, ("User Break 1 is the file: " + display(ub)).c_str());
    fx->setParameter(fx, sn, 1.0f / 32.0f);
    check(display(sn) == "MY SNARE", ("Snare Smp 1 is the file: " + display(sn)).c_str());
    fx->setParameter(fx, sn, 0.0f);

    fx->setParameter(fx, ub, 0.0f);
    std::vector<float> bank = render(3.0);
    fx->setParameter(fx, ub, 1.0f / 32.0f);
    std::vector<float> mine = render(3.0);
    std::printf("      bank break RMS %.4f, own break RMS %.4f, apart %.4f\n", rms(bank), rms(mine), diff(bank, mine));
    check(rms(mine) > 0.01, "the own break plays");
    check(diff(bank, mine) > 0.01, "and it is not the bank's");

    fx->setParameter(fx, bl, 0.0f);          // the drums alone: no break, no kick, the snare on every step
    fx->setParameter(fx, kv, 0.0f);
    for (int s = 1; s <= 16; ++s) fx->setParameter(fx, param(("S " + std::to_string(s)).c_str()), 1.0f);
    fx->setParameter(fx, sn, 0.0f);
    std::vector<float> synth = render(2.0);
    fx->setParameter(fx, sn, 1.0f / 32.0f);
    std::vector<float> smp = render(2.0);
    std::printf("      synth snare RMS %.4f, own snare RMS %.4f, apart %.4f\n", rms(synth), rms(smp), diff(synth, smp));
    check(rms(smp) > 0.005, "the own snare sample is heard");
    check(diff(synth, smp) > 0.005, "instead of the synthesised snare");

    fx->dispatcher(fx, effClose, 0, 0, nullptr, 0.0f);
    std::printf("%s\n", fails ? "Result: FAIL" : "Result: PASS");
    return fails ? 1 : 0;
}
