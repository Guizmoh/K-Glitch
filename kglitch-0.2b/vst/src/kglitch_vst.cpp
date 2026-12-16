// SPDX-License-Identifier: MPL-2.0
// K-GLITCH for MPC: the FM-1 firmware's EXPERT mode as a VST2 instrument for Akai MPC standalone (MPC OS 3.10.1+).
//
// The sound is the firmware's own engine, unchanged (app/dsp: brk.c, brk_fx.c, kick.c, perc.c, ovl.c, plain C): the break
// cut into slices and played in time, K-GLITCH's 48 GLITCH effects (CHOP, DESTROY, BEAT) live and on a 16-step lane with
// its TRIG conditions, the black keys' performance pads, the white keys' slice loops, the generator and CHAOS, the 4-slot
// FX chain, the kick and the drums. This file is the plugin around it (the MPC Plugin SDK's framework, sdk/framework):
// parameters, the MPC's transport and pads, the break bank.
//
// The engine is one set of globals (it was written for one FM-1): one K-GLITCH plays at a time. A second instance in the
// same project stays silent and says so on its MAIN page (Status).
//
// MIDI (any channel), on the MPC's default pad notes:
//   bank A  37..47   the performance pads (the FM-1's black keys): ROLL 1/8 ROLL 1/16 ROLL 1/32 REVERSE FREEZE HALF
//                    VINYL GATE RANDOM FILTER DUB
//           48..51   KICK SNARE HAT CLAP     52  KILL BREAK (the break out while held)
//   bank B  53..68   slices 1..16 (a white key: held, it loops its slice)
//   bank C  69..84   slices 17..32
//   bank E  101..116 the GLITCH bank's 16 effects, on while the pad is held (REC + GLITCH REC: into the lane)
//
// CHOP (F1): the loop seen as it plays (its wave, the playhead, the slice sounding and its pad, coloured by its bands), cut into 4 to 32
// slices on the grid or on its hits, played in an order of your own (32 steps: a slice, reversed or a rest), the order
// recorded from the pads (CHOP REC), and an effect on each pad's slice (PAD FX) whenever it plays.
//
// Your own sounds (read when the plugin loads; MAIN › USER picks them):
//   <drive>/K-GLITCH/Breaks/*.wav   (or Content/User Breaks/)   breaks: cut on an even grid, 16 slices a bar; the tempo
//                                    from a number in the name ("MY LOOP 172.wav"), else from the length (1, 2 or 4 bars)
//   <drive>/K-GLITCH/Samples/*.wav  (or Content/User Samples/)  one-shots for the snare, the hat or the clap

#include "mpc_plugin.h"
#include "dsp/wav.h"

#include <dirent.h>
#include <sys/stat.h>
#include <chrono>
#include <cstdio>
#include <memory>
#include <mutex>
#include <thread>
#include <algorithm>
#include <cctype>
#include <cmath>

#define _Static_assert static_assert   // (brk_bank.h is C11)
extern "C" {
#include "brk.h"
#include "brk_fx.h"
#include "brk_bank.h"
#include "kick.h"
#include "perc.h"
#include "ovl.h"
}

#include <algorithm>
#include <atomic>
#include <string>
#include <vector>

namespace {

constexpr int kBlock = 128;                       // the engine's block (the MPC's can be 32..512)
constexpr uint32_t kDubLen = 176400u;             // the dub delay's line: 2 s a side (the VST's, app.c CH_DUB_LEN)
constexpr int kLaneSteps = 16;
constexpr int kLimLA = 64;                        // the output limiter's look-ahead (app.c LIM_LA)

constexpr int NOTE_PAD = 37, NOTE_KICK = 48, NOTE_SNARE = 49, NOTE_HAT = 50, NOTE_CLAP = 51, NOTE_KILL = 52,
              NOTE_SLICE_A = 53, NOTE_SLICE_B = 69, NOTE_GATE = 85, NOTE_GLITCH = 101;   // (the player's choice: A, B and C, then E)

const char* const SOUND_NAME[3] = {"LOAF", "CHOPPAH", "RAW"};
const char* const KGQ_NAME[KGQ_N] = {"ALWAYS", "1:2", "2:2", "1:3", "2:3", "3:3", "1:4", "2:4", "3:4", "4:4",
                                     "FIRST", "NOT FIRST", "PREV", "NOT PREV"};
const float SNAP_SL[7] = {0.0f, 0.125f, 0.25f, 0.5f, 1.0f, 2.0f, 4.0f};
const char* const SNAP_NAME[7] = {"FREE", "1/8 SL", "1/4 SL", "1/2 SL", "1 SLICE", "2 SL", "4 SL"};
const char* const FRZ_NAME[4] = {"SLICE", "1/2", "1/4", "1/8"};
const char* const DFT_NAME[BRK_DFTS] = {"CLASSIC", "SMOOTH", "SOFT", "RESO"};
const uint32_t MATH_N[6] = {0u, 3u, 5u, 7u, 11u, 13u};
const char* const MATH_NAME[6] = {"OFF", "3", "5", "7", "11", "13"};
const uint32_t PHRASE_N[5] = {0u, 2u, 4u, 8u, 16u};
const char* const PHRASE_NAME[5] = {"OFF", "2 BARS", "4 BARS", "8 BARS", "16 BARS"};
const char* const PAD_NAME[BRK_NPADS] = {"ROLL 1/8", "ROLL 1/16", "ROLL 1/32", "REVERSE", "FREEZE", "HALF",
                                         "VINYL", "GATE", "RANDOM", "FILTER", "DUB"};

std::vector<std::string> names(const char* const* a, int n)
{
    std::vector<std::string> v;
    for (int i = 0; i < n; ++i) v.push_back(a[i]);
    return v;
}

inline float softLim(float x)                     // app.c lim_soft: over 0.95 rounded off, never reaching 1
{
    float a = x < 0.0f ? -x : x;
    if (a <= 0.95f) return x;
    a = 0.95f + 0.05f * (1.0f - 1.0f / (1.0f + (a - 0.95f) * 20.0f));
    return x < 0.0f ? -a : a;
}

// One break of the bank, decoded: its PCM and the engine's description of it.
constexpr int kChops = 7;                // SLICES: AUTO (as loaded), then 4 8 12 16 24 32 over the loop
const int CHOP_N[kChops] = {0, 4, 8, 12, 16, 24, 32};
const char* const CHOP_NAME[kChops] = {"AUTO", "4", "8", "12", "16", "24", "32"};
constexpr int kWaveCols = 64, kWaveLv = 14;   // the wave on CHOP: 64 columns, 14 heights in eight colours: the loop's
constexpr int kWaveHues = 6, kWaveColours = 8;  // own six (its bands, as the FM-1's RGB strip), the slice playing, the one edited
constexpr int kOrdSteps = 32;            // the order: 32 steps (a 1-bar loop the first 16; 4 bars: twice round)
constexpr int kOrdChoices = 2 + 2 * 32;  // "--" (as the loop), REST, slice 1..32, slice 1..32 reversed
const char* const PADFX_NAME[] = {"OFF", "LP SOFT", "LP DARK", "HP SOFT", "HP THIN", "CRUNCH", "CRUSH", "DRIVE",
                                  "DRIVE +", "RING LOW", "RING HIGH", "ECHO", "ECHO +", "VERB", "VERB +", "QUIET", "GHOST"};
constexpr int kPadFx = (int)(sizeof PADFX_NAME / sizeof PADFX_NAME[0]);
// type, amount, tone (resonance / ring mix), level
const uint8_t PADFX[kPadFx][4] = {{SLX_OFF, 0, 0, 100}, {SLX_LOPASS, 45, 20, 100}, {SLX_LOPASS, 85, 45, 100},
    {SLX_HIPASS, 45, 20, 100}, {SLX_HIPASS, 85, 40, 100}, {SLX_CRUNCH, 50, 0, 100}, {SLX_CRUNCH, 90, 0, 100},
    {SLX_DRIVE, 50, 0, 100}, {SLX_DRIVE, 90, 0, 100}, {SLX_RING, 25, 60, 100}, {SLX_RING, 75, 70, 100},
    {SLX_ECHO, 55, 0, 100}, {SLX_ECHO, 100, 0, 100}, {SLX_VERB, 55, 0, 100}, {SLX_VERB, 100, 0, 100},
    {SLX_OFF, 0, 0, 55}, {SLX_OFF, 0, 0, 25}};
constexpr int kPadFxCustom = kPadFx;     // the FX Bxx / Slice Preset choice after the presets: the slice's own settings

// One slice's own settings (CHOP's slice editor): its effect whenever it plays, and how its pad plays it
// CHOP › REPEAT's LENGTH list: the lengths in beats first (the slice's own LENGTH values 11..21), then in slices, shortest
// first (BRK_KEY_ORDER): its place j is LENGTH REP_LEN[j]
constexpr int kRepLens = (int)BRK_KEY_LENS_ALL;
const uint8_t REP_LEN[kRepLens] = {11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 0, 1, 2, 10, 3, 8, 4, 9, 5, 6, 7};
static_assert(BRK_KEY_LENS == 11u && BRK_KEY_NOTES == 11u, "REP_LEN lists every LENGTH");
inline int repOf(int len)
{
    for (int j = 0; j < kRepLens; ++j)
        if (REP_LEN[j] == len) return j;
    return 0;
}
struct SliceSet
{
    uint8_t fx = SLX_OFF, amt = 0, tone = 0, lvl = 100;   // brk_slicefx_t
    uint8_t len = 3, mode = 0, decay = 0;                // brk_keyset_t (len 3: one slice)
    int8_t pitch = 0;
    uint8_t filt = SLF_OFF, cut = 60, res = 20;          // brk_slicefilt_t: after its effect
};

// CHOP MODE: GRID (even), HITS (the grid's cuts moved onto the hits near them), TRANSIENT (a cut on each hit found, as many
// as SLICES asks or as CHOP SENS finds), MANUAL (the player's own, from the chop editor)
enum { CM_GRID, CM_HITS, CM_TRANS, CM_MANUAL, kChopModes };
const char* const CHOP_MODE_NAME[kChopModes] = {"GRID", "HITS", "TRANSIENT", "MANUAL"};
struct Hit
{
    uint32_t at;                         // where it begins (its attack, on a zero crossing)
    float str;                           // how strong: its rise over the loop around it, in dB
};
constexpr int kMaxHits = 256;
constexpr uint32_t kPeakHop = 32u;       // the chop editor's wave: a peak every 32 samples
struct Break
{
    std::vector<int16_t> pcm;
    brk_break_t b{};
    brk_break_t var[3][kChops];          // [GRID, HITS, TRANSIENT][SLICES]: the same PCM cut another way
    brk_break_t man{};                   // MANUAL: the player's own cuts (hasMan), seeded from the cut shown
    bool hasMan = false;
    int transSens = -1;                  // the CHOP SENS the TRANSIENT cuts were made with
    std::vector<Hit> hits;               // the loop's hits, in order (kMaxHits at most)
    std::vector<uint16_t> peaks;         // |x| at its highest every kPeakHop samples
    float wave[kWaveCols];               // each column's peak, 0..1 of the loop's
    uint8_t hue[kWaveCols];              // each column's colour (0..5): where its energy lies, low / mid / high
};
inline const brk_break_t& cutOf(const Break& b, int cut)
{
    int m = cut >> 8 & 3, c = cut & 0xFF;
    if (m == CM_MANUAL) return b.hasMan ? b.man : b.var[CM_TRANS][0];
    return b.var[m][c < kChops ? c : 0];
}

// Each column of the wave coloured as the FM-1's RGB strip: red its lows, green its mids, blue its highs (each band against
// its level over the whole loop), in six colours: red, yellow, green, cyan, blue, magenta.
void waveHues(Break& b)
{
    const size_t n = b.pcm.size();
    float lo = 0.0f, lo2 = 0.0f;
    float e[kWaveCols][3] = {};
    const float rate = (float)(b.b.rate ? b.b.rate : 44100u);
    const float kl = 1.0f - std::exp(-6.2832f * 200.0f / rate), kh = 1.0f - std::exp(-6.2832f * 2500.0f / rate);
    for (size_t i = 0; i < n; ++i) {
        float x = (float)b.pcm[i] * (1.0f / 32768.0f);
        lo += kl * (x - lo);
        lo2 += kh * (x - lo2);
        float m = lo2 - lo, h = x - lo2;
        float* c = e[std::min((size_t)kWaveCols - 1, i * kWaveCols / (n ? n : 1))];
        c[0] += lo * lo;
        c[1] += m * m;
        c[2] += h * h;
    }
    float tot[3] = {1e-9f, 1e-9f, 1e-9f};
    for (auto& c : e)
        for (int k = 0; k < 3; ++k) tot[k] += c[k];
    for (int c = 0; c < kWaveCols; ++c) {
        float v[3];
        for (int k = 0; k < 3; ++k) v[k] = std::sqrt(e[c][k] / tot[k]);
        int a = v[0] >= v[1] && v[0] >= v[2] ? 0 : v[1] >= v[2] ? 1 : 2;   // the strongest band
        int s = (a + 1) % 3, t = (a + 2) % 3;
        int b2 = v[s] >= v[t] ? s : t;                                      // the next
        static const uint8_t PURE[3] = {0, 2, 4}, PAIR[3][3] = {{0, 1, 5}, {1, 2, 3}, {5, 3, 4}};
        b.hue[c] = v[b2] >= 0.72f * v[a] ? PAIR[a][b2] : PURE[a];
    }
}

// Where the loop's hits begin: an onset strength every hop samples (the rise of a high-passed energy, in dB)
std::vector<float> onsets(const std::vector<int16_t>& x, uint32_t hop)
{
    size_t nf = x.size() / hop;
    std::vector<float> e(nf, 0.0f), o(nf, 0.0f);
    for (size_t f = 0; f < nf; ++f) {
        double acc = 1e-9;
        for (uint32_t i = 1; i < hop; ++i) {
            double d = (double)x[f * hop + i] - x[f * hop + i - 1];
            acc += d * d;
        }
        e[f] = (float)(10.0 * std::log10(acc / hop));
    }
    for (size_t f = 1; f < nf; ++f) o[f] = std::max(0.0f, e[f] - std::max(e[f - 1], f > 1 ? e[f - 2] : e[f - 1]));
    return o;
}

void cutRoles(const brk_break_t& src, brk_break_t& out);
// The loop cut into n slices: on the grid, or each cut moved onto the strongest hit within a third of a slice
void cutLoop(const Break& src, int n, bool hits, const std::vector<float>& ons, uint32_t hop, brk_break_t& out)
{
    out = src.b;
    if (n <= 0) n = (int)src.b.nslices;
    n = std::min(n, (int)BRK_MAX_SLICES);
    out.nslices = (uint32_t)n;
    uint32_t len = src.b.len;
    for (int k = 0; k <= n; ++k) out.slice[k] = (uint32_t)((uint64_t)len * (uint32_t)k / (uint32_t)n);
    if (hits && !ons.empty()) {
        uint32_t reach = len / (uint32_t)n / 3u, gap = len / (uint32_t)n / 4u;
        for (int k = 1; k < n; ++k) {
            uint32_t g = out.slice[k];
            long lo = (long)(g > reach ? g - reach : 0) / (long)hop, hi = (long)std::min(len - 1u, g + reach) / (long)hop;
            float best = 3.0f;           // (a rise of 3 dB at least, else the grid)
            long at = -1;
            for (long f = lo; f <= hi && f < (long)ons.size(); ++f)
                if (ons[(size_t)f] > best) { best = ons[(size_t)f]; at = f; }
            if (at >= 0) {
                uint32_t c = (uint32_t)at * hop;
                c = c > hop / 2u ? c - hop / 2u : 0u;   // (just before the rise)
                if (c > out.slice[k - 1] + gap && c + gap < len) out.slice[k] = c;
            }
        }
        for (int k = 1; k < n; ++k)      // (still rising, else that cut back on the grid)
            if (out.slice[k] <= out.slice[k - 1] || out.slice[k] >= len)
                out.slice[k] = (uint32_t)((uint64_t)len * (uint32_t)k / (uint32_t)n);
    }
    cutRoles(src.b, out);                // each slice's role (for CHAOS)
}

// The roles of a cut's slices (for CHAOS): the loaded cut's role where each begins
void cutRoles(const brk_break_t& src, brk_break_t& out)
{
    for (uint32_t k = 0; k < out.nslices && k < BRK_MAX_SLICES; ++k) {
        uint32_t at = out.slice[k], j = 0;
        while (j + 1u < src.nslices && src.slice[j + 1u] <= at) ++j;
        out.roles[k] = src.roles[j];
    }
}

// Where the loop's hits begin. Three bands' energies every 2.5 ms (lows, the whole, highs); a frame's onset strength is the
// rise of each over the two before (in dB, the highs and lows weighted), against its mean over 90 ms around it; a peak of
// that is a hit (2 dB at least: CHOP SENS picks among them later), no two closer than a 32nd note (30 ms at least). Each
// hit's place is then found to the sample: where the signal's slope first jumps, moved back to the zero crossing before.
void detectHits(const std::vector<int16_t>& x, uint32_t rate, float bpm, std::vector<Hit>& out)
{
    out.clear();
    const size_t n = x.size();
    const uint32_t H = std::max(32u, rate / 400u);
    const size_t nf = n / H;
    if (nf < 8u) return;
    std::vector<float> eF(nf), eL(nf), eH(nf);
    {
        const float kl = 1.0f - std::exp(-6.2832f * 180.0f / (float)rate), kh = 1.0f - std::exp(-6.2832f * 3000.0f / (float)rate);
        float lo = 0.0f, lo2 = 0.0f;
        for (size_t f = 0; f < nf; ++f) {
            double a = 0.0, l = 0.0, h = 0.0;
            for (uint32_t i = 0; i < H; ++i) {
                float v = (float)x[f * H + i] * (1.0f / 32768.0f);
                lo += kl * (v - lo);
                lo2 += kh * (v - lo2);
                a += (double)v * v;
                l += (double)lo * lo;
                h += (double)(v - lo2) * (v - lo2);
            }
            eF[f] = (float)(10.0 * std::log10(a / H + 1e-12));
            eL[f] = (float)(10.0 * std::log10(l / H + 1e-12));
            eH[f] = (float)(10.0 * std::log10(h / H + 1e-12));
        }
    }
    float top = -200.0f;
    for (float e : eF) top = std::max(top, e);
    for (size_t f = 0; f < nf; ++f) {           // (quiet frames: no rise counted from nothing)
        eF[f] = std::max(eF[f], top - 60.0f);
        eL[f] = std::max(eL[f], top - 60.0f);
        eH[f] = std::max(eH[f], top - 60.0f);
    }
    std::vector<float> od(nf, 0.0f), mean(nf, 0.0f);
    for (size_t f = 2; f < nf; ++f) {
        auto rise = [&](const std::vector<float>& e) { return std::max(0.0f, e[f] - std::max(e[f - 1], e[f - 2])); };
        od[f] = eF[f] < top - 45.0f ? 0.0f : rise(eF) + 0.8f * rise(eH) + 0.6f * rise(eL);
    }
    const int M = std::max(4, (int)(0.045 * rate / H));
    {
        double acc = 0.0;
        int a = 0, z = 0;
        for (int f = 0; f < (int)nf; ++f) {
            while (z < (int)nf && z <= f + M) acc += od[(size_t)z++];
            while (a < f - M) acc -= od[(size_t)a++];
            mean[(size_t)f] = (float)(acc / (double)(z - a));
        }
    }
    std::vector<Hit> c;
    for (int f = 2; f < (int)nf; ++f) {
        float v = od[(size_t)f];
        bool peak = v > 0.0f;
        for (int d = -3; d <= 3 && peak; ++d)
            if (d && f + d >= 0 && f + d < (int)nf && od[(size_t)(f + d)] > v) peak = false;
        float str = v - mean[(size_t)f];
        if (peak && str >= 2.0f) c.push_back({(uint32_t)f, str});
    }
    std::sort(c.begin(), c.end(), [](const Hit& a, const Hit& b) { return a.str > b.str; });
    double gap = std::max(0.030 * rate, 60.0 / std::max(40.0f, bpm) / 8.0 * rate * 0.9);
    std::vector<Hit> keep;
    for (const Hit& h : c) {
        bool ok = true;
        for (const Hit& k : keep)
            if (std::fabs((double)k.at * H - (double)h.at * H) < gap) { ok = false; break; }
        if (ok) keep.push_back(h);
        if (keep.size() >= (size_t)kMaxHits) break;
    }
    const uint32_t edge = rate / 100u;          // (10 ms: the loop's own start, and nothing at its very end)
    for (Hit& h : keep) {
        long f = (long)h.at;
        long a0 = std::max(1L, (f - 2) * (long)H), a1 = std::min((long)n - 1, (f + 2) * (long)H);
        long b0 = std::max(1L, (f - 5) * (long)H), b1 = std::max(1L, (f - 2) * (long)H);
        float base = 0.0f, pk = 0.0f;
        for (long i = b0; i < b1; ++i) base += std::fabs((float)x[(size_t)i] - (float)x[(size_t)i - 1]);
        base /= (float)std::max(1L, b1 - b0);
        for (long i = std::max(1L, (f - 1) * (long)H); i < a1; ++i) pk = std::max(pk, std::fabs((float)x[(size_t)i] - (float)x[(size_t)i - 1]));
        float th = std::max(4.0f * base, 0.3f * pk);
        long at = f * (long)H;
        for (long i = a0; i < a1; ++i)
            if (std::fabs((float)x[(size_t)i] - (float)x[(size_t)i - 1]) >= th) { at = i; break; }
        for (long i = at, lim = std::max(1L, at - (long)rate / 500); i > lim; --i)   // (back to a zero crossing, 2 ms at most)
            if ((x[(size_t)i] >= 0) != (x[(size_t)i - 1] >= 0)) { at = i; break; }
        h.at = (uint32_t)std::max(0L, at);
    }
    for (const Hit& h : keep)
        if (h.at >= edge && h.at + edge < n) out.push_back(h);
    std::sort(out.begin(), out.end(), [](const Hit& a, const Hit& b) { return a.at < b.at; });
}

// TRANSIENT: a cut on each hit. n slices (4..32): the n - 1 strongest hits; n 0 (AUTO): those CHOP SENS keeps (0: the
// strongest only, 100: every hit found), 31 at most. None found: the grid's 16 a bar. Never allocates (the audio thread).
void cutsFromHits(const Break& b, int n, int sens, brk_break_t& out)
{
    out = b.b;
    const int nh = (int)std::min(b.hits.size(), (size_t)kMaxHits);
    uint16_t pick[kMaxHits];
    int np = 0;
    float thr = 16.0f - 0.14f * (float)std::max(0, std::min(100, sens));
    int want = n > 0 ? std::min(n, (int)BRK_MAX_SLICES) - 1 : (int)BRK_MAX_SLICES - 1;
    for (int i = 0; i < nh; ++i)
        if (n > 0 || b.hits[(size_t)i].str >= thr) pick[np++] = (uint16_t)i;
    while (np > want) {                          // (too many: the weakest out)
        int w = 0;
        for (int i = 1; i < np; ++i)
            if (b.hits[pick[i]].str < b.hits[pick[w]].str) w = i;
        for (int i = w; i + 1 < np; ++i) pick[i] = pick[i + 1];
        --np;
    }
    if (np == 0 && n <= 0) {
        int g = std::min((int)BRK_MAX_SLICES, 16 * (int)std::max(1u, b.b.bars));
        out.nslices = (uint32_t)g;
        for (int k = 0; k <= g; ++k) out.slice[k] = (uint32_t)((uint64_t)b.b.len * (uint32_t)k / (uint32_t)g);
    } else {
        out.nslices = (uint32_t)np + 1u;         // (pick is in order: the hits are)
        out.slice[0] = 0u;
        for (int k = 0; k < np; ++k) out.slice[k + 1] = b.hits[pick[k]].at;
        out.slice[np + 1] = b.b.len;
    }
    cutRoles(b.b, out);
}

// A one-shot of the player's for a drum: IMA ADPCM, as the engine plays the FM-1's imported samples (perc_set_sample).
struct UserSample
{
    std::vector<uint8_t> adpcm;
    uint32_t len = 0, rate = 0;
    std::string name;
};

constexpr int kUserSlots = 32;           // the player's breaks and samples: 32 places each (the choices' count is fixed),
                                         // filled from K-GLITCH/Breaks and /Samples at load, then from the SAMPLE page
constexpr double kUserBreakMaxSec = 30.0, kUserSampleMaxSec = 4.0;
constexpr int kRows = 10, kBrMax = 4000;  // the SAMPLE page: ten rows a page, 4000 entries a folder at most
constexpr int kZoomCols = 96, kZoomLv = 14;  // the chop editor's wave: 96 columns, 14 heights, outside / the slice / playing,
constexpr int kZoomFrames = 2 * 3 * kZoomLv; // each with a cut in it or not
constexpr int kMeterLv = 25;               // the MIX page's meters: 0 nothing, then 2 dB a step up to 0 dBFS (24)
constexpr int kShown = kWaveCols + 16 + 2 * kRows + kZoomCols + 8 + 3;   // (the last three: the meters)

// The .wav files of a folder, sorted by name.
std::vector<std::string> listWavs(const std::string& dir)
{
    std::vector<std::string> v;
    DIR* d = opendir(dir.c_str());
    if (!d) return v;
    while (dirent* e = readdir(d)) {
        std::string n = e->d_name;
        if (n.size() < 5 || n[0] == '.') continue;
        std::string x = n.substr(n.size() - 4);
        for (char& c : x) c = (char)std::tolower((unsigned char)c);
        if (x == ".wav") v.push_back(dir + "/" + n);
    }
    closedir(d);
    std::sort(v.begin(), v.end());
    return v;
}

// The drive the plugin is on (the folder holding "VST2 Plugins"), "" if not found; its K-GLITCH folder
std::string driveRoot()
{
    const std::string& pf = mpc::pluginFolder();
    size_t a = pf.find_last_of('/');
    size_t b = a == std::string::npos || a == 0 ? std::string::npos : pf.find_last_of('/', a - 1);
    return b == std::string::npos ? std::string() : pf.substr(0, b);
}
std::string kgDir()
{
    std::string r = driveRoot();
    return r.empty() ? mpc::contentFolder() : r + "/K-GLITCH";
}
bool isDir(const std::string& p)
{
    struct stat st;
    return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}
bool exists(const std::string& p)
{
    struct stat st;
    return stat(p.c_str(), &st) == 0;
}
bool makeDirs(const std::string& p)
{
    for (size_t i = 1; i <= p.size(); ++i)
        if (i == p.size() || p[i] == '/') {
            std::string d = p.substr(0, i);
            if (!isDir(d) && mkdir(d.c_str(), 0775) != 0 && !isDir(d)) return false;
        }
    return true;
}
std::string baseName(const std::string& p)
{
    size_t a = p.find_last_of('/');
    return a == std::string::npos ? p : p.substr(a + 1);
}
bool wavName(const std::string& n)
{
    if (n.size() < 5) return false;
    std::string x = n.substr(n.size() - 4);
    for (char& c : x) c = (char)std::tolower((unsigned char)c);
    return x == ".wav";
}
// A file name of the plugin's own: letters, digits, spaces and - _ ( ) . only
std::string safeName(const std::string& n)
{
    std::string o;
    for (char c : n) o += std::isalnum((unsigned char)c) || c == ' ' || c == '-' || c == '_' || c == '(' || c == ')' ||
                             c == '.' ? c : '_';
    return o.empty() ? std::string("K-GLITCH") : o;
}
// path + ext, or path (2) + ext ... : never over a file already there
std::string freePath(const std::string& stem, const std::string& ext)
{
    std::string p = stem + ext;
    for (int k = 2; exists(p) && k < 1000; ++k) p = stem + " (" + std::to_string(k) + ")" + ext;
    return p;
}
bool writeWav16(const std::string& path, const int16_t* x, size_t n, uint32_t rate)
{
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    auto u32 = [&](uint32_t v) { uint8_t b[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)}; std::fwrite(b, 1, 4, f); };
    auto u16 = [&](uint16_t v) { uint8_t b[2] = {(uint8_t)v, (uint8_t)(v >> 8)}; std::fwrite(b, 1, 2, f); };
    std::fwrite("RIFF", 1, 4, f);
    u32((uint32_t)(36 + n * 2));
    std::fwrite("WAVEfmt ", 1, 8, f);
    u32(16);
    u16(1);
    u16(1);
    u32(rate);
    u32(rate * 2u);
    u16(2);
    u16(16);
    std::fwrite("data", 1, 4, f);
    u32((uint32_t)(n * 2));
    for (size_t i = 0; i < n; ++i) u16((uint16_t)x[i]);
    return std::fclose(f) == 0;
}

// An MPC drum program (.xpm, the MPC 2.x format): 128 pads, each the program's own blank settings, the pads given a sample
// playing it whole (its layer 1: the .wav of that name next to the .xpm). note[p] is pad p's MIDI note (pad 1 = A01).
struct XpmPad
{
    std::string sample;                  // the .wav's name without .wav ("": an empty pad)
    uint32_t frames = 0u;
    int muteGroup = 0;
};
std::string xmlEsc(const std::string& v)
{
    std::string o;
    for (char c : v) {
        if (c == '&') o += "&amp;";
        else if (c == '<') o += "&lt;";
        else if (c == '>') o += "&gt;";
        else if (c == '"') o += "&quot;";
        else if (c == '\'') o += "&apos;";
        else o += c;
    }
    return o;
}
bool writeXpm(const std::string& path, const std::string& name, const XpmPad (&pad)[128], const int (&note)[128])
{
    std::string x;
    x.reserve(1u << 21);
    auto L = [&](int ind, const std::string& t) { x.append((size_t)ind, ' '); x += t; x += '\n'; };
    auto T = [&](int ind, const char* tag, const std::string& v) { L(ind, std::string("<") + tag + ">" + v + "</" + tag + ">"); };
    auto F = [&](int ind, const char* tag, double v) { char b[32]; std::snprintf(b, sizeof b, "%.6f", v); T(ind, tag, b); };
    auto I = [&](int ind, const char* tag, long v) { T(ind, tag, std::to_string(v)); };
    auto B = [&](int ind, const char* tag, bool v) { T(ind, tag, v ? "True" : "False"); };
    auto route = [&](int ind, int r) {
        L(ind, "<AudioRoute>");
        I(ind + 2, "AudioRoute", r);
        I(ind + 2, "AudioRouteSubIndex", 0);
        I(ind + 2, "AudioRouteChannelBitmap", 3);
        B(ind + 2, "InsertsEnabled", true);
        L(ind, "</AudioRoute>");
    };
    auto common = [&](int ind, double vol) {
        B(ind, "CueBusEnable", false);
        route(ind, ind == 4 ? 2 : 0);
        for (const char* sn : {"Send1", "Send2", "Send3", "Send4"}) F(ind, sn, 0.0);
        F(ind, "Volume", vol);
        B(ind, "Mute", false);
        B(ind, "Solo", false);
        F(ind, "Pan", 0.5);
        I(ind, "AutomationFilter", 1);
    };
    L(0, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>");
    L(0, "");
    L(0, "<MPCVObject>");
    L(2, "<Version>");
    T(4, "File_Version", "2.1");
    T(4, "Application", "MPC-V");
    T(4, "Application_Version", "2.15.1.1");
    T(4, "Platform", "Linux");
    L(2, "</Version>");
    L(2, "<Program type=\"Drum\">");
    T(4, "ProgramName", xmlEsc(name));
    {                                    // (a JSON object, written escaped as the MPC writes it)
        const std::string q = "&quot;";
        x += "    <ProgramPads-v2.10>{\n";
        x += "    " + q + "ProgramPads-v2.10" + q + ": {\n";
        x += "        " + q + "Universal" + q + ": {\n            " + q + "value0" + q + ": true\n        },\n";
        x += "        " + q + "Type" + q + ": {\n            " + q + "value0" + q + ": 1\n        },\n";
        x += "        " + q + "universalPad" + q + ": 32512,\n";
        x += "        " + q + "pads" + q + ": {\n";
        for (int i = 0; i < 128; ++i)
            x += "            " + q + "value" + std::to_string(i) + q + ": 0" + (i < 127 ? ",\n" : "\n");
        x += "        },\n";
        x += "        " + q + "UnusedPads" + q + ": {\n            " + q + "value0" + q + ": 1\n        }\n";
        x += "    }\n}</ProgramPads-v2.10>\n";
    }
    common(4, 0.706562);
    F(4, "Pitch", 0.0);
    I(4, "TuneCoarse", 0);
    I(4, "TuneFine", 0);
    B(4, "Mono", false);
    I(4, "Program_Polyphony", 16);
    F(4, "PortamentoTime", 0.0);
    B(4, "PortamentoLegato", false);
    B(4, "PortamentoQuantized", false);
    I(4, "Program.Xfader.Route", 0);
    L(4, "<Instruments>");
    for (int p = 0; p < 128; ++p) {
        const XpmPad& P = pad[p];
        const int in = 8;
        L(6, "<Instrument number=\"" + std::to_string(p + 1) + "\">");
        common(in, 0.707946);
        F(in, "FilterKeytrack", 0.0);
        I(in, "FilterType", P.sample.empty() ? 2 : 0);   // (a pad with a sample: no filter, as the MPC loads one)
        F(in, "Cutoff", 1.0);
        for (const char* t : {"Resonance", "FilterEnvAmt", "AfterTouchToFilter", "VelocityToFilter", "VelocityToFilterEnvelope",
                              "VelocityToStart", "VelocityToFilterAttack"})
            F(in, t, 0.0);
        for (const char* e : {"Filter", "Volume", "Pitch"}) {
            std::string E = e;
            auto adsr = [&]() {
                F(in, (E + "Attack").c_str(), 0.0);
                F(in, (E + "Decay").c_str(), 0.047244);
                F(in, (E + "Sustain").c_str(), 1.0);
                F(in, (E + "Release").c_str(), 0.0);
                F(in, (E + "AttackCurve").c_str(), 0.375);
                F(in, (E + "DecayCurve").c_str(), 0.375);
                F(in, (E + "ReleaseCurve").c_str(), 0.375);
            };
            auto hold = [&]() {
                F(in, (E + "Hold").c_str(), 0.0);
                B(in, (E + "DecayType").c_str(), true);
                B(in, (E + "ADEnvelope").c_str(), true);
            };
            if (E == "Filter") { adsr(); hold(); }
            else { hold(); adsr(); }
        }
        F(in, "PitchEnvAmount", 0.5);
        F(in, "VelocityToPitch", 0.0);
        F(in, "VelocityToVolumeAttack", 0.0);
        F(in, "VelocitySensitivity", 1.0);
        F(in, "VelocityToPan", 0.0);
        F(in, "RandomizationScale", 1.0);
        for (const char* t : {"AttackRandom", "DecayRandom", "CutoffRandom", "ResonanceRandom"}) F(in, t, 0.0);
        L(in, "<LFO LfoNum=\"0\">");
        T(in + 2, "Type", "Sine");
        F(in + 2, "Rate", 0.5);
        I(in + 2, "Sync", 0);
        B(in + 2, "Reset", false);
        for (const char* t : {"LfoPitch", "LfoCutoff", "LfoVolume", "LfoPan"}) F(in + 2, t, 0.0);
        L(in, "</LFO>");
        L(in, "<DrumPadEffects>");
        static const int FXT[8] = {0, 9, 1, 2, 3, 7, 4, 13};
        for (int k = 0; k < 8; ++k)
            L(in + 2, "<DrumPadEffect Num=\"" + std::to_string(k) + "\" Parameter=\"0.0\" Type=\"" + std::to_string(FXT[k]) + "\"/>");
        L(in, "</DrumPadEffects>");
        I(in, "TuneCoarse", 0);
        I(in, "TuneFine", 0);
        B(in, "Mono", true);
        I(in, "Polyphony", 1);
        I(in, "LowNote", 0);
        I(in, "HighNote", 127);
        B(in, "IgnoreBaseNote", false);
        I(in, "ZonePlay", 1);
        I(in, "MuteGroup", P.muteGroup);
        for (const char* t : {"MuteTarget1", "MuteTarget2", "MuteTarget3", "MuteTarget4", "SimultTarget1", "SimultTarget2",
                              "SimultTarget3", "SimultTarget4", "TriggerMode"})
            I(in, t, 0);
        F(in, "WarpTempo", 120.0);
        B(in, "BpmLock", true);
        B(in, "WarpEnable", false);
        I(in, "StretchPercentage", 100);
        B(in, "EditAllLayers", false);
        L(in, "<Layers>");
        for (int ly = 1; ly <= 4; ++ly) {
            const int il = in + 4;
            bool has = ly == 1 && !P.sample.empty();
            L(in + 2, "<Layer number=\"" + std::to_string(ly) + "\">");
            B(il, "Active", true);
            F(il, "Volume", 1.0);
            F(il, "Pan", 0.5);
            F(il, "Pitch", 0.0);
            I(il, "TuneCoarse", 0);
            I(il, "TuneFine", 0);
            I(il, "VelStart", 0);
            I(il, "VelEnd", 127);
            for (const char* t : {"SampleStart", "SampleEnd", "LoopStart", "LoopEnd", "LoopCrossfadeLength", "LoopTune", "RootNote"})
                I(il, t, 0);
            B(il, "KeyTrack", false);
            T(il, "SampleName", has ? xmlEsc(P.sample) : std::string());
            for (const char* t : {"PitchRandom", "VolumeRandom", "PanRandom", "OffsetRandom"}) F(il, t, 0.0);
            T(il, "SampleFile", "");
            I(il, "SliceIndex", 129);
            I(il, "Direction", 0);
            I(il, "Offset", 0);
            I(il, "SliceStart", 0);
            I(il, "SliceEnd", has && P.frames ? (long)P.frames - 1 : 0);
            I(il, "SliceLoopStart", 0);
            I(il, "SliceLoop", 0);
            I(il, "SliceLoopCrossFadeLength", -1);
            F(il, "SliceTailPosition", 0.5);
            F(il, "SliceTailLength", 0.0);
            L(in + 2, "</Layer>");
        }
        L(in, "</Layers>");
        L(6, "</Instrument>");
    }
    L(4, "</Instruments>");
    L(4, "<PadNoteMap>");
    for (int p = 0; p < 128; ++p) {
        L(6, "<PadNote number=\"" + std::to_string(p + 1) + "\">");
        I(8, "Note", note[p] & 127);
        L(6, "</PadNote>");
    }
    L(4, "</PadNoteMap>");
    L(4, "<PadGroupMap>");
    for (int p = 0; p < 128; ++p) {
        L(6, "<PadGroup number=\"" + std::to_string(p + 1) + "\">");
        I(8, "Group", 0);
        L(6, "</PadGroup>");
    }
    L(4, "</PadGroupMap>");
    L(4, "<QLinkAssignments/>");
    L(2, "</Program>");
    L(0, "</MPCVObject>");
    std::string crlf;                    // (the MPC's own line ends)
    crlf.reserve(x.size() + x.size() / 16u);
    for (char c : x) {
        if (c == '\n') crlf += '\r';
        crlf += c;
    }
    std::FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    bool ok = std::fwrite(crlf.data(), 1, crlf.size(), f) == crlf.size();
    return std::fclose(f) == 0 && ok;
}

// The folders the player's sounds are read from: K-GLITCH/<what> at the root of the drive the plugin is on (next to
// "VST2 Plugins", kept when the plugin is updated), then the plugin's own Content/User <what>.
std::vector<std::string> userWavs(const char* what)
{
    std::vector<std::string> all;
    const std::string& pf = mpc::pluginFolder();
    size_t a = pf.find_last_of('/');
    size_t b = a == std::string::npos || a == 0 ? std::string::npos : pf.find_last_of('/', a - 1);
    if (b != std::string::npos) {
        std::vector<std::string> v = listWavs(pf.substr(0, b) + "/K-GLITCH/" + what);
        all.insert(all.end(), v.begin(), v.end());
    }
    std::vector<std::string> v = listWavs(mpc::contentPath(std::string("User ") + what));
    all.insert(all.end(), v.begin(), v.end());
    if (all.size() > (size_t)kUserSlots) all.resize(kUserSlots);
    return all;
}

// "my_loop-172 bpm.wav" -> "MY LOOP 172 BPM" (12 characters at most, as the bank's names)
std::string shortName(const std::string& path)
{
    std::string n = path.substr(path.find_last_of('/') + 1);
    n = n.substr(0, n.size() - 4);
    std::string o;
    for (char c : n) {
        char u = (char)std::toupper((unsigned char)c);
        if (u == '_' || u == '-' || u == '.') u = ' ';
        if ((unsigned char)u < 32 || (unsigned char)u > 126) continue;
        if (u == ' ' && (o.empty() || o.back() == ' ')) continue;
        o += u;
    }
    while (!o.empty() && o.back() == ' ') o.pop_back();
    if (o.size() > 12) o.resize(12);
    while (!o.empty() && o.back() == ' ') o.pop_back();
    return o.empty() ? std::string("USER") : o;
}

// The tempo a name gives: its last number between 60 and 300 ("AMEN 172", "loop_86.5bpm"); 0 none.
double bpmFromName(const std::string& path)
{
    std::string n = path.substr(path.find_last_of('/') + 1);
    double found = 0.0;
    for (size_t i = 0; i < n.size();) {
        if (!std::isdigit((unsigned char)n[i])) { ++i; continue; }
        size_t j = i;
        while (j < n.size() && (std::isdigit((unsigned char)n[j]) || n[j] == '.')) ++j;
        double v = std::atof(n.substr(i, j - i).c_str());
        if (v >= 60.0 && v <= 300.0) found = v;
        i = j;
    }
    return found;
}

// A WAV as mono floats at 48 kHz or below (a 88.2 / 96 kHz file halved), at most maxSec long.
bool readMono(const std::string& path, double maxSec, std::vector<float>& x, uint32_t& rate)
{
    dsp::WavData w;
    if (!dsp::loadWav(path, w) || w.numFrames() < 64 || w.sampleRate < 8000.0) return false;
    size_t n = w.numFrames();
    int nc = w.numChannels();
    int dec = w.sampleRate > 48000.0 ? (int)std::lround(w.sampleRate / 44100.0) : 1;
    if (dec < 1) dec = 1;
    double r = w.sampleRate / dec;
    size_t m = n / (size_t)dec;
    if (m > (size_t)(maxSec * r)) m = (size_t)(maxSec * r);
    x.assign(m, 0.0f);
    for (size_t i = 0; i < m; ++i) {
        float acc = 0.0f;
        for (int k = 0; k < dec; ++k)
            for (int c = 0; c < nc; ++c) acc += w.channels[(size_t)c][i * (size_t)dec + (size_t)k];
        x[i] = acc / (float)(dec * nc);
    }
    rate = (uint32_t)std::lround(r);
    return m >= 64;
}

// IMA ADPCM, low nibble first: tools/prep_breaks.py's encoder, as app/dsp/adpcm.c decodes it.
std::vector<uint8_t> adpcmEncode(const std::vector<int16_t>& x)
{
    static const int STEP[89] = {7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60,
        66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598,
        658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026,
        4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350,
        22385, 24623, 27086, 29794, 32767};
    static const int ADJ[8] = {-1, -1, -1, -1, 2, 4, 6, 8};
    std::vector<uint8_t> out((x.size() + 1) / 2, 0);
    int pred = 0, idx = 0;
    for (size_t i = 0; i < x.size(); ++i) {
        int d = x[i] - pred, step = STEP[idx], code = 0, diff = step >> 3;
        if (d < 0) { code = 8; d = -d; }
        if (d >= step) { code |= 4; d -= step; diff += step; }
        if (d >= step >> 1) { code |= 2; d -= step >> 1; diff += step >> 1; }
        if (d >= step >> 2) { code |= 1; diff += step >> 2; }
        pred = code & 8 ? pred - diff : pred + diff;
        pred = pred < -32768 ? -32768 : pred > 32767 ? 32767 : pred;
        idx += ADJ[code & 7];
        idx = idx < 0 ? 0 : idx > 88 ? 88 : idx;
        out[i >> 1] = (uint8_t)(out[i >> 1] | code << (4 * (i & 1)));
    }
    return out;
}

void finishBreak(Break& b);
// A loop of the player's made ready to play: read, trimmed, its tempo (from its name, or the bars that give a break's
// tempo), its level, its cuts (every SLICES and CHOP MODE), its wave and colours. Any thread (it touches nothing shared).
bool buildUserBreak(const std::string& f, Break& b)
{
    std::vector<float> x;
    uint32_t rate = 0;
    if (!readMono(f, kUserBreakMaxSec, x, rate)) return false;
    double nb = bpmFromName(f), bpm = 0.0;
    bool exact = false;                  // (a loop exactly as long as its name's tempo says, a capture: taken as it is)
    if (nb > 0.0) {
        long bn = std::lround(nb * (double)x.size() / rate / 240.0);
        exact = bn >= 1 && bn <= 4 && std::fabs((double)x.size() - (double)bn * 240.0 / nb * rate) <= rate * 0.005;
    }
    if (!exact) {                        // digital silence (nothing above 16-bit dither) at the start out, and at
        size_t a = 0, z = x.size();      // the end without a tempo in the name (with one, the length follows it)
        const float th = 2.0f / 32768.0f;
        while (a < z && std::fabs(x[a]) < th) ++a;
        if (nb <= 0.0)
            while (z > a && std::fabs(x[z - 1]) < th) --z;
        if (z > a + 64 && (a > 0 || z < x.size())) x = std::vector<float>(x.begin() + (long)a, x.begin() + (long)z);
    }
    double dur = (double)x.size() / rate;
    int bars = 2;
    if (nb > 0.0) {                      // the name's tempo: the bars it makes, the loop exactly that long
        bars = (int)std::lround(nb * dur / 240.0);
        bars = bars < 1 ? 1 : bars > 4 ? 4 : bars;
        size_t want = (size_t)std::lround(bars * 240.0 / nb * rate);
        if (want > 64) x.resize(want, 0.0f);
        dur = (double)x.size() / rate;
    } else {                             // none: the one of 2, 1, 4 bars that gives a break's tempo
        for (int t : {2, 1, 4})
            if (t * 240.0 / dur >= 85.0 && t * 240.0 / dur <= 190.0) { bars = t; break; }
    }
    bpm = bars * 240.0 / dur;            // the loop's own tempo, exactly its length
    if (bpm < 40.0 || bpm > 300.0) return false;
    double rms = 0.0, peak = 0.0;        // its level: about the bank's (RMS -14 dBFS), never clipped
    for (float v : x) { rms += (double)v * v; peak = std::max(peak, (double)std::fabs(v)); }
    rms = std::sqrt(rms / (double)x.size());
    if (peak < 1e-4) return false;
    double g = rms > 1e-6 ? 0.2 / rms : 1.0;
    g = std::min(g, 8.0);
    g = std::min(g, 0.98 / peak);
    b = Break();
    b.pcm.resize(x.size());
    for (size_t i = 0; i < x.size(); ++i) b.pcm[i] = (int16_t)std::lround(std::max(-1.0, std::min(1.0, x[i] * g)) * 32767.0);
    b.b.len = (uint32_t)x.size();
    b.b.rate = rate;
    b.b.bpm_x100 = (uint32_t)std::lround(bpm * 100.0);
    b.b.bars = (uint32_t)bars;
    b.b.nslices = (uint32_t)std::min(16 * bars, (int)BRK_MAX_SLICES);   // on an even grid, as the bank's
    for (uint32_t k = 0; k <= b.b.nslices; ++k) b.b.slice[k] = (uint32_t)((uint64_t)b.b.len * k / b.b.nslices);
    b.b.split = 0u;
    std::string nm = shortName(f);
    std::memset(b.b.name, 0, sizeof b.b.name);
    std::memcpy(b.b.name, nm.data(), std::min(nm.size(), (size_t)12));
    finishBreak(b);
    return true;
}
// Its cuts, its wave and colours (the bank's too). Its PCM never moves after this (the cuts point into it).
void finishBreak(Break& b)
{
    b.b.pcm = b.pcm.data();
    brk_auto_roles(&b.b);                 // its Slice Map (kick, snare, hat), for CHAOS
    uint32_t hop = std::max(64u, b.b.rate / 200u);   // (5 ms)
    std::vector<float> ons = onsets(b.pcm, hop);
    for (int m = 0; m < 2; ++m)
        for (int c = 0; c < kChops; ++c) cutLoop(b, CHOP_N[c], m == 1, ons, hop, b.var[m][c]);
    float bpm = b.b.bpm_x100 ? (float)b.b.bpm_x100 * 0.01f : 170.0f;
    detectHits(b.pcm, b.b.rate ? b.b.rate : 44100u, bpm, b.hits);
    for (int c = 0; c < kChops; ++c) cutsFromHits(b, CHOP_N[c], 50, b.var[CM_TRANS][c]);
    b.transSens = 50;
    b.hasMan = false;
    b.peaks.assign((b.pcm.size() + kPeakHop - 1) / kPeakHop, 0);
    for (size_t i = 0; i < b.pcm.size(); ++i) {
        uint16_t a = (uint16_t)std::min(32767, std::abs((int)b.pcm[i]));
        if (a > b.peaks[i / kPeakHop]) b.peaks[i / kPeakHop] = a;
    }
    float pk = 1.0f;
    for (int c = 0; c < kWaveCols; ++c) {
        size_t a = b.pcm.size() * (size_t)c / kWaveCols, z = b.pcm.size() * (size_t)(c + 1) / kWaveCols;
        int m = 0;
        for (size_t i = a; i < z; ++i) m = std::max(m, std::abs((int)b.pcm[i]));
        b.wave[c] = (float)m;
        pk = std::max(pk, (float)m);
    }
    for (float& w : b.wave) w /= pk;
    waveHues(b);
}
// A one-shot of the player's for a drum, its peak at -1 dBFS
bool buildUserSample(const std::string& f, UserSample& s)
{
    std::vector<float> x;
    uint32_t rate = 0;
    if (!readMono(f, kUserSampleMaxSec, x, rate)) return false;
    double peak = 0.0;
    for (float v : x) peak = std::max(peak, (double)std::fabs(v));
    if (peak < 1e-4) return false;
    double g = 0.89 / peak;
    std::vector<int16_t> p(x.size());
    for (size_t i = 0; i < x.size(); ++i) p[i] = (int16_t)std::lround(x[i] * g * 32767.0);
    s.adpcm = adpcmEncode(p);
    s.len = (uint32_t)p.size();
    s.rate = rate;
    s.name = shortName(f);
    return true;
}

// The engine's globals belong to one instance at a time.
std::atomic<void*> g_owner{nullptr};
thread_local bool t_audio = false;       // (true on the thread that runs process())
thread_local bool t_self = false;        // (true while the plugin sets its own buttons back up)

} // namespace

class KGlitch : public mpc::Plugin
{
public:
    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo i;
        i.name = "K-GLITCH";
        i.vendor = "OMNIPOTARD";
        i.uniqueId = MPC_FOURCC('O', 'K', 'g', 'l');   // == "uid" in plugin.json
        i.version = 1000;
        i.isInstrument = true;
        i.numInputs = 0;
        i.numOutputs = 2;
        i.tailSamples = 44100 * 4;
        return i;
    }

    KGlitch() : mpc::Plugin(makeInfo())
    {
        void* none = nullptr;
        owner_ = g_owner.compare_exchange_strong(none, this);
        loadBank();
        loadUser();
        declareParams();
        captureKickPresets();
        std::fill(shown_, shown_ + kShown, -1);
        for (auto& c : smpCur_) c.store(-1);
        for (uint32_t i = 0; i < kPQ; ++i) pq_[i].seq.store(i);
        if (owner_) recRing_.assign((size_t)kRecRing * 2u, 0.0f);
        if (owner_) worker_ = std::thread([this] { work(); });   // the SAMPLE page's files, the exports
    }

    ~KGlitch() override
    {
        quit_.store(true);
        if (worker_.joinable()) worker_.join();
        if (owner_) g_owner.store(nullptr);
    }

    // ------------------------------------------------------------------ parameters --
    // Every index is kept in a member; the order below is the order on the MPC and in saved projects (ids never change).
    int pBreak, pSound, pPitch, pPMode, pGate, pSwing, pSnap, pHalf, pBank, pKgAmt, pDensity, pLaneOn, pDJ, pFxWet,
        pBrkLvl, pMaster;
    int pKickVol, pPercVol, pDuck, pDuckRel, pDrumsChain, pDrumFlt, pDrumFltType, pStatus;
    int pLaneFx[kLaneSteps], pLaneCond[kLaneSteps], pLaneChance[kLaneSteps];
    int pGlitchRec, pLaneClear, pLaneUndo, pLaneRnd;
    int pCplx, pAnchor, pRoll, pFill, pPhrase, pChAmt, pChMath, pChRolls, pChSeed, pKeyLen, pKeyPitch, pKeyMode,
        pKeyDecay;
    int pRollDiv[3], pRollLvl, pRollDecay, pRevSpeed, pFrzLen, pFrzPitch, pHalfSpeed, pStopBeats, pSpinSteps, pGateDiv,
        pGateLen, pRndAmt, pRndPitch;
    int pFxType[BRK_FX_SLOTS], pFxOn[BRK_FX_SLOTS], pFxA[BRK_FX_SLOTS], pFxB[BRK_FX_SLOTS], pFxC[BRK_FX_SLOTS],
        pFxMix[BRK_FX_SLOTS];
    int pDubDiv, pDubFb, pDubTone, pDubMix, pFltRes, pFltSpeed;
    int pKickPre, pKickInt, pKickTerror, pKickTerror2, pSubLvl, pSubPitch, pSubDecay, pSubTone, pPunchLvl, pPunchPitch,
        pPunchDecay, pGritLvl, pClickLvl;
    int pPercPre[3], pPercLvl[3], pPercTune[3], pPercDecay[3], pPercTone[3];
    int pSeq[4][16];
    int pSeqOn;
    int pUserBrk, pPercSmp[3], pSmpTune[3], pSmpFade[3];
    int pChops, pChopMode, pOrdOn, pChopRec, pOrdRnd, pOrdUndo, pOrdClear, pOrd[kOrdSteps], pPadFx[32];
    int pRepLen[32], pRepMode[32];         // CHOP › REPEAT: each pad's LENGTH and MODE (the slice's own, shown and set there)
    // what CHOP shows, written by the plugin (read only, never saved as anything that matters): first..last in a row
    int pEdit, pWaveTouch, pSlPre, pSlFx, pSlAmt, pSlTone, pSlLvl, pSlLen, pSlPitch, pSlMode, pSlDecay;
    int pSlHear, pSlPrev, pSlNext, pSlAll, pSlReset, pSlFilt, pSlCut, pSlRes;
    int pLoopPlay, pVel, pChopSens, pBrSel, pBrRowT, pBrOpen, pBrUp, pBrHear, pBrPgUp, pBrPgDn, pBrTo, pBrAuto, pExpMidi, pExpSl;
    int pBrPath, pBrInfo, pBrPage, pBrHi, pBrRow[10], pBrKind[10];
    int pCutStart, pCutEnd, pCutZoom, pCutTouch, pCutSplit, pCutMerge, pCutHit, pCutAuto, pZeroSnap, pCutUndo, pResample,
        pCapture, pCapLen, pCapTo, pUiLast = -2;
    int pZw[kZoomCols], pZStart, pZEnd, pZPos, pCutInfo, pRecInfo, pCapInfo, pMeterL, pMeterR, pMeterGr;
    int pInfo, pPlayPos, pPlaySlice, pPlayStep, pBarStep, pSlCount, pHeld, pWave[kWaveCols];
    int pDispFirst = -1, pDispLast = -2;

    void declareParams()
    {
        using namespace mpc;
        std::vector<std::string> brkNames;
        for (const Break& b : breaks_) brkNames.push_back(b.b.name);
        if (brkNames.empty()) brkNames.push_back("NO BANK");
        if (brkNames.size() == 1) brkNames.push_back(brkNames[0]);   // (a choice needs two)

        // MAIN › PLAY
        pBreak = addParam(choiceParam("brk", "Break", brkNames, 0));
        pSound = addParam(choiceParam("snd", "Sound", names(SOUND_NAME, 3), 0));
        pPitch = addParam(intParam("pitch", "Pitch", -12, 12, 0, "st"));
        pPMode = addParam(choiceParam("pmode", "Pitch Mode", {"KEEP LEN", "SPEED"}, 0));
        pGate = addParam(intParam("gate", "Gate", 5, 100, 100, "%"));
        pSwing = addParam(intParam("swing", "Swing", 50, 75, 50, "%"));
        pSnap = addParam(choiceParam("snap", "Key Snap", names(SNAP_NAME, 7), 4));
        pHalf = addParam(boolParam("half", "Half Time", false));
        pBank = addParam(choiceParam("kgbank", "Glitch Bank", names(KGC_BANK_NAME, KGC_BANKS), 0));
        pKgAmt = addParam(intParam("kgamt", "Glitch Amt", 0, 100, 60, "%"));
        pDensity = addParam(intParam("kgdens", "Density", 0, 100, 100, "%"));
        pLaneOn = addParam(boolParam("kglane", "Glitch Lane", true));
        pDJ = addParam(intParam("dj", "DJ Filter", -100, 100, 0));
        pFxWet = addParam(intParam("fxwet", "FX Wet", 0, 100, 100, "%"));
        pBrkLvl = addParam(intParam("brklvl", "Break Lvl", 0, 100, 100, "%"));
        pMaster = addParam(floatParam("master", "Master", -24.0f, 6.0f, 0.0f, "dB", 1));
        // MAIN › MIX
        pKickVol = addParam(intParam("kickvol", "Kick Vol", 0, 100, 80, "%"));
        pPercVol = addParam(intParam("percvol", "Drums Vol", 0, 100, 80, "%"));
        pDuck = addParam(intParam("duck", "Duck", 0, 100, 0, "%"));
        pDuckRel = addParam(intParam("duckrel", "Duck Rel", 10, 500, 75, "ms"));
        pDrumsChain = addParam(choiceParam("drchain", "Drums Path", {"AROUND FX", "INTO FX"}, 0));
        pDrumFlt = addParam(intParam("drflt", "Drum Filter", -100, 100, 0));
        pDrumFltType = addParam(choiceParam("drflttype", "Drum Flt", names(DFT_NAME, BRK_DFTS), 1));
        pStatus = addParam(choiceParam("status", "Status", {"READY", "2ND INSTANCE", "NO BANK"}, 0));
        // GLITCH: the lane, a step each
        std::vector<std::string> fxNames;
        fxNames.push_back("--");
        for (int e = 1; e < KGC_N; ++e) fxNames.push_back(KGC_NAME[e]);
        std::vector<std::string> chNames;
        for (int k = 0; k < 16; ++k) chNames.push_back(std::to_string(100 - k * 625 / 100) + "%");
        for (int s = 0; s < kLaneSteps; ++s) {
            std::string n = std::to_string(s + 1);
            pLaneFx[s] = addParam(choiceParam(("lfx" + n).c_str(), ("Step " + n).c_str(), fxNames, 0));
        }
        for (int s = 0; s < kLaneSteps; ++s) {
            std::string n = std::to_string(s + 1);
            pLaneCond[s] = addParam(choiceParam(("lcn" + n).c_str(), ("Cond " + n).c_str(), names(KGQ_NAME, KGQ_N), 0));
        }
        for (int s = 0; s < kLaneSteps; ++s) {
            std::string n = std::to_string(s + 1);
            pLaneChance[s] = addParam(choiceParam(("lch" + n).c_str(), ("Chance " + n).c_str(), chNames, 0));
        }
        pGlitchRec = addParam(boolParam("kgrec", "Glitch REC", false));
        pLaneClear = addParam(boolParam("kgclear", "Clear Lane", false));
        pLaneUndo = addParam(boolParam("kgundo", "Undo Lane", false));
        pLaneRnd = addParam(boolParam("kgrnd", "Random Lane", false));
        // BREAK › GEN
        pCplx = addParam(intParam("cplx", "Complexity", 0, 100, 0, "%"));
        pAnchor = addParam(intParam("anchor", "Anchor", 0, 100, 70, "%"));
        pRoll = addParam(intParam("groll", "Rolls", 0, 100, 30, "%"));
        pFill = addParam(intParam("fill", "Fills", 0, 100, 50, "%"));
        pPhrase = addParam(choiceParam("phrase", "Phrase", names(PHRASE_NAME, 5), 2));
        pChAmt = addParam(intParam("chamt", "Chaos", 0, 100, 0, "%"));
        pChMath = addParam(choiceParam("chmath", "Math", names(MATH_NAME, 6), 0));
        pChRolls = addParam(intParam("chrolls", "Chaos Rolls", 0, 100, 0, "%"));
        pChSeed = addParam(intParam("chseed", "Chaos Seed", 0, 255, 1));
        std::vector<std::string> keyLens;
        for (int i = 0; i < (int)BRK_KEY_LENS; ++i) {
            float v = BRK_KEY_SLICES[i];
            char t[16];
            if (v < 1.0f) std::snprintf(t, sizeof t, "1/%d SL", (int)(1.0f / v + 0.5f));
            else if (v == (float)(int)v) std::snprintf(t, sizeof t, "%d SL", (int)v);
            else std::snprintf(t, sizeof t, "%.2g SL", (double)v);
            if (BRK_KEY_SLICES[i] == 0.75f) std::snprintf(t, sizeof t, "3/4 SL");
            keyLens.push_back(t);
        }
        for (int i = 0; i < (int)BRK_KEY_NOTES; ++i) keyLens.push_back(BRK_KEY_NOTE_NAME[i]);   // (then in beats)
        pKeyLen = addParam(choiceParam("keylen", "Key Length", keyLens, 3));
        pKeyPitch = addParam(intParam("keypitch", "Key Pitch", -12, 12, 0, "st"));
        pKeyMode = addParam(choiceParam("keymode", "Key Mode", names(BRK_KEY_MODE_NAME, BRK_KEY_MODES), 0));
        pKeyDecay = addParam(intParam("keydecay", "Key Decay", 0, 15, 0));
        // BREAK › PADS
        brk_padset_t pd;
        brk_padset_defaults(&pd);
        for (int i = 0; i < 3; ++i) {
            std::string n = std::to_string(i + 1);
            pRollDiv[i] = addParam(choiceParam(("rolldiv" + n).c_str(), ("Roll " + n + " Rate").c_str(),
                                               names(BRK_ROLL_DIV_NAME, BRK_ROLL_DIVS), pd.roll_div[i]));
        }
        pRollLvl = addParam(intParam("rolllvl", "Roll Level", 5, 100, 100, "%"));
        pRollDecay = addParam(intParam("rolldecay", "Roll Decay", -90, 90, 0, "%"));
        pRevSpeed = addParam(floatParam("revspeed", "Rev Speed", 0.5f, 2.0f, 1.0f, "x", 2));
        pFrzLen = addParam(choiceParam("frzlen", "Freeze Len", names(FRZ_NAME, 4), 0));
        pFrzPitch = addParam(intParam("frzpitch", "Freeze Pitch", -12, 12, 0, "st"));
        pHalfSpeed = addParam(floatParam("halfspeed", "Half Speed", 0.25f, 0.75f, 0.5f, "x", 2));
        pStopBeats = addParam(floatParam("stopbeats", "Vinyl Stop", 0.25f, 16.0f, 1.0f, "beats", 2, 0.5f));
        pSpinSteps = addParam(floatParam("spinsteps", "Vinyl Spin", 0.25f, 8.0f, 1.0f, "16th", 2, 0.5f));
        pGateDiv = addParam(choiceParam("gatediv", "Gate Rate", names(BRK_GATE_DIV_NAME, BRK_GATE_DIVS), 1));
        pGateLen = addParam(intParam("gatelen", "Gate Len", 10, 90, 50, "%"));
        pRndAmt = addParam(intParam("rndamt", "Random Amt", 0, 100, 100, "%"));
        pRndPitch = addParam(intParam("rndpitch", "Rnd Pitch", 0, 12, 0, "st"));
        // FX: the chain's four slots, then the pads' DUB and FILTER
        brk_fx_t fd;
        brk_fx_defaults(&fd);
        for (int k = 0; k < (int)BRK_FX_SLOTS; ++k) {
            std::string n = std::to_string(k + 1);
            pFxType[k] = addParam(choiceParam(("fx" + n + "type").c_str(), ("FX" + n + " Type").c_str(),
                                              names(BRK_FXT_NAME, BRK_NFXT), fd.slot[k].type));
            pFxOn[k] = addParam(boolParam(("fx" + n + "on").c_str(), ("FX" + n + " On").c_str(), fd.slot[k].on != 0));
            pFxA[k] = addParam(floatParam(("fx" + n + "a").c_str(), ("FX" + n + " A").c_str(), 0, 1, fd.slot[k].p[0]));
            pFxB[k] = addParam(floatParam(("fx" + n + "b").c_str(), ("FX" + n + " B").c_str(), 0, 1, fd.slot[k].p[1]));
            pFxC[k] = addParam(floatParam(("fx" + n + "c").c_str(), ("FX" + n + " C").c_str(), 0, 1, fd.slot[k].p[2]));
            pFxMix[k] = addParam(intParam(("fx" + n + "mix").c_str(), ("FX" + n + " Mix").c_str(), 0, 100,
                                          (int)(fd.slot[k].mix * 100.0f + 0.5f), "%"));
            fxTypeSeen_[k] = fd.slot[k].type;
        }
        pDubDiv = addParam(choiceParam("dubdiv", "Dub Time", names(BRK_DUB_DIV_NAME, BRK_DUB_DIVS), fd.dub_div));
        pDubFb = addParam(intParam("dubfb", "Dub Fdbk", 0, 95, (int)(fd.dub_fb * 100.0f + 0.5f), "%"));
        pDubTone = addParam(intParam("dubtone", "Dub Tone", 0, 100, (int)(fd.dub_tone * 100.0f + 0.5f), "%"));
        pDubMix = addParam(intParam("dubmix", "Dub Mix", 0, 100, (int)(fd.dub_mix * 100.0f + 0.5f), "%"));
        pFltRes = addParam(intParam("fltres", "Filter Res", 0, 95, (int)(fd.flt_res * 100.0f + 0.5f), "%"));
        pFltSpeed = addParam(intParam("fltspeed", "Filter Speed", 0, 100, (int)(fd.flt_speed * 100.0f + 0.5f), "%"));
        // KICK
        std::vector<std::string> kickNames;
        for (int i = 0; i < (int)KICK_PRESETS_ON; ++i) kickNames.push_back(KICK_PRESET_NAME[KICK_PRESET_ORD[i]]);
        int rotterdam = 0;
        for (int i = 0; i < (int)KICK_PRESETS_ON; ++i)
            if (KICK_PRESET_ORD[i] == KICK_PRESET_ROTTERDAM) rotterdam = i;
        pKickPre = addParam(choiceParam("kickpre", "Kick Preset", kickNames, rotterdam));
        kickPreSeen_ = rotterdam;
        kick_t kd;
        kick_defaults(&kd);
        pKickInt = addParam(intParam("kickint", "Intensity", 0, 100, (int)(kd.intensity * 100.0f + 0.5f), "%"));
        pKickTerror = addParam(intParam("kickterr", "Terror", 0, 100, KICK_TERROR(&kd), "%"));
        pKickTerror2 = addParam(intParam("kickterr2", "Terror 2", 0, 100, KICK_TERROR2(&kd), "%"));
        pSubLvl = addParam(intParam("sublvl", "Sub Level", 0, 100, pct(kd.l[KL_SUB].level), "%"));
        pSubPitch = addParam(intParam("subpitch", "Sub Pitch", 0, 100, pct(kd.l[KL_SUB].pitch), "%"));
        pSubDecay = addParam(intParam("subdecay", "Sub Decay", 0, 100, pct(kd.l[KL_SUB].decay), "%"));
        pSubTone = addParam(intParam("subtone", "Sub Tone", 0, 100, pct(kd.l[KL_SUB].tone), "%"));
        pPunchLvl = addParam(intParam("punchlvl", "Punch Level", 0, 100, pct(kd.l[KL_PUNCH].level), "%"));
        pPunchPitch = addParam(intParam("punchpitch", "Punch Pitch", 0, 100, pct(kd.l[KL_PUNCH].pitch), "%"));
        pPunchDecay = addParam(intParam("punchdecay", "Punch Decay", 0, 100, pct(kd.l[KL_PUNCH].decay), "%"));
        pGritLvl = addParam(intParam("gritlvl", "Grit Level", 0, 100, pct(kd.l[KL_GRIT].level), "%"));
        pClickLvl = addParam(intParam("clicklvl", "Click Level", 0, 100, pct(kd.l[KL_CLICK].level), "%"));
        // DRUMS: the snare, the hat, the clap
        static const char* const DRUM[3] = {"Snare", "Hat", "Clap"};
        static const char* const DRUM_ID[3] = {"sn", "hat", "clap"};
        perc_t pdf;
        perc_defaults(&pdf);
        for (int d = 0; d < 3; ++d) {
            std::string id = DRUM_ID[d], nm = DRUM[d];
            pPercPre[d] = addParam(choiceParam((id + "pre").c_str(), (nm + " Preset").c_str(),
                                               names(PERC_PRESET_NAME[d], PERC_PRESETS), 0));
            pPercLvl[d] = addParam(intParam((id + "lvl").c_str(), (nm + " Level").c_str(), 0, 100, pct(pdf.v[d].level), "%"));
            pPercTune[d] = addParam(intParam((id + "tune").c_str(), (nm + " Tune").c_str(), 0, 100, pct(pdf.v[d].tune), "%"));
            pPercDecay[d] = addParam(intParam((id + "dec").c_str(), (nm + " Decay").c_str(), 0, 100, pct(pdf.v[d].decay), "%"));
            pPercTone[d] = addParam(intParam((id + "tone").c_str(), (nm + " Tone").c_str(), 0, 100, pct(pdf.v[d].tone), "%"));
            percPreSeen_[d] = 0;
        }
        // SEQ: the drums' 16 steps
        static const char* const SEQ[4] = {"K", "S", "H", "C"};
        static const char* const SEQ_ID[4] = {"sk", "ss", "sh", "sc"};
        for (int d = 0; d < 4; ++d)
            for (int s = 0; s < 16; ++s) {
                std::string n = std::to_string(s + 1);
                pSeq[d][s] = addParam(boolParam((std::string(SEQ_ID[d]) + n).c_str(), (std::string(SEQ[d]) + " " + n).c_str(),
                                                false));
            }
        pSeqOn = addParam(boolParam("seqon", "Drum Seq", true));
        // USER: the player's own breaks and one-shots (32 places each, OFF first; their names as loaded: formatValue)
        std::vector<std::string> ub{"OFF"}, us{"OFF"};
        for (int i = 0; i < kUserSlots; ++i) {
            ub.push_back("USER " + std::to_string(i + 1));
            us.push_back("USER " + std::to_string(i + 1));
        }
        pUserBrk = addParam(choiceParam("ubrk", "User Break", ub, 0));
        static const char* const SMP_NAME[3] = {"Snare Smp", "Hat Smp", "Clap Smp"};
        static const char* const SMP_ID[3] = {"snsmp", "hatsmp", "clapsmp"};
        for (int d = 0; d < 3; ++d) pPercSmp[d] = addParam(choiceParam(SMP_ID[d], SMP_NAME[d], us, 0));
        // a sample's own pitch and fade (the synthesis keeps its TUNE and DECAY): as recorded, whole, to begin with
        static const char* const SMP_SHORT[3] = {"Snare", "Hat", "Clap"};
        for (int d = 0; d < 3; ++d) {
            std::string id = SMP_ID[d], nm = SMP_SHORT[d];
            pSmpTune[d] = addParam(intParam((id + "tune").c_str(), (nm + " S.Tune").c_str(), -12, 12, 0, "st"));
            pSmpFade[d] = addParam(intParam((id + "fade").c_str(), (nm + " S.Fade").c_str(), 0, 100, 100, ""));
        }
        // CHOP: the loop's cut, the order, the pads' effects
        pChops = addParam(choiceParam("chops", "Slices", names(CHOP_NAME, kChops), 0));
        pChopMode = addParam(choiceParam("chopmode", "Chop Mode", names(CHOP_MODE_NAME, kChopModes), 0));
        pOrdOn = addParam(boolParam("ordon", "Order On", true));
        pChopRec = addParam(choiceParam("choprec", "Chop REC", {"OFF", "MPC REC", "ALWAYS"}, 0));
        pOrdRnd = addParam(boolParam("ordrnd", "Ord Random", false));
        pOrdUndo = addParam(boolParam("ordundo", "Ord Undo", false));
        pOrdClear = addParam(boolParam("ordclr", "Ord Clear", false));
        // how the loop plays when the MPC plays: with it (the loop, its order), never (the pads alone: the MPC's sequence
        // plays the slices), or while pad D01 is held (one note in the MPC's sequence plays the chop in time)
        pLoopPlay = addParam(choiceParam("loopplay", "Loop Play", {"WITH MPC", "PADS ONLY", "D01 GATE"}, 0));
        pVel = addParam(boolParam("slvel", "Velocity", true));   // the pads' velocity on the slices they play
        pChopSens = addParam(intParam("chopsens", "Chop Sens", 0, 100, 50, "%"));   // TRANSIENT, AUTO: how many hits cut
        std::vector<std::string> padFxChoices = names(PADFX_NAME, kPadFx);
        padFxChoices.push_back("CUSTOM");
        std::vector<std::string> oc{"--", "REST"};
        for (int k = 1; k <= 32; ++k) oc.push_back(std::to_string(k));
        for (int k = 1; k <= 32; ++k) oc.push_back(std::to_string(k) + " REV");
        for (int i = 0; i < kOrdSteps; ++i)
            pOrd[i] = addParam(choiceParam(("ord" + std::to_string(i + 1)).c_str(), ("Ord " + std::to_string(i + 1)).c_str(),
                                           oc, 0));
        for (int i = 0; i < 32; ++i)
        {                                         // named as the pad playing the slice: B01..B16, C01..C16 (ids kept)
            char nm[16];
            std::snprintf(nm, sizeof nm, "FX %c%02d", i < 16 ? 'B' : 'C', i % 16 + 1);
            pPadFx[i] = addParam(choiceParam(("padfx" + std::to_string(i + 1)).c_str(), nm, padFxChoices, 0));
        }
        {                                         // REPEAT: in beats first, then in slices, shortest first
            std::vector<std::string> rl;
            for (int j = 0; j < kRepLens; ++j) rl.push_back(keyLens[(size_t)REP_LEN[j]]);
            auto ui = [&](mpc::Param p) { p.automatable = false; return addParam(p); };
            for (int i = 0; i < 32; ++i) {
                char nm[16];
                std::snprintf(nm, sizeof nm, "Len %c%02d", i < 16 ? 'B' : 'C', i % 16 + 1);
                pRepLen[i] = ui(choiceParam(("replen" + std::to_string(i + 1)).c_str(), nm, rl, repOf(3)));
            }
            for (int i = 0; i < 32; ++i) {
                char nm[16];
                std::snprintf(nm, sizeof nm, "Mode %c%02d", i < 16 ? 'B' : 'C', i % 16 + 1);
                pRepMode[i] = ui(choiceParam(("repmode" + std::to_string(i + 1)).c_str(), nm,
                                             names(BRK_KEY_MODE_NAME, BRK_KEY_MODES), 0));
            }
        }
        // the slice editor: the slice touched on the wave, its settings (the plugin copies them in and out of the slice)
        {
            auto ui = [&](mpc::Param p) { p.automatable = false; return addParam(p); };
            pEdit = ui(intParam("edsl", "Edit Slice", 0, 32, 0));                  // 0: closed
            pWaveTouch = ui(intParam("wtouch", "Wave Touch", 0, kWaveCols, 0));     // a column touched (1..64)
            pSlPre = ui(choiceParam("slpre", "Slice Preset", padFxChoices, 0));
            pSlFx = ui(choiceParam("slfx", "Slice FX", names(BRK_SLX_NAME, BRK_SLX), 0));
            pSlAmt = ui(intParam("slamt", "FX Amount", 0, 100, 0));
            pSlTone = ui(intParam("sltone", "FX Tone", 0, 100, 0));
            pSlLvl = ui(intParam("sllvl", "Slice Level", 0, 100, 100, "%"));
            pSlLen = ui(choiceParam("sllen", "Pad Length", keyLens, 3));
            pSlPitch = ui(intParam("slpitch", "Pad Pitch", -12, 12, 0, "st"));
            pSlMode = ui(choiceParam("slmode", "Pad Mode", names(BRK_KEY_MODE_NAME, BRK_KEY_MODES), 0));
            pSlDecay = ui(intParam("sldecay", "Pad Decay", 0, 15, 0));
            pSlHear = ui(boolParam("slhear", "Hear Slice", false));
            pSlPrev = ui(boolParam("slprev", "Prev Slice", false));
            pSlNext = ui(boolParam("slnext", "Next Slice", false));
            pSlAll = ui(boolParam("slall", "Copy To All", false));
            pSlReset = ui(boolParam("slreset", "Reset Slice", false));
            pSlFilt = ui(choiceParam("slfilt", "Slice Filter", names(BRK_SLF_NAME, BRK_SLF), 0));
            pSlCut = ui(intParam("slcut", "Slice Cutoff", 0, 100, 60));
            pSlRes = ui(intParam("slres", "Slice Res", 0, 100, 20, "%"));
            // the SAMPLE page: a file browser over the drives (a .wav loaded as a break or a drum's one-shot), the exports
            pBrSel = ui(intParam("brsel", "Browse", 0, kBrMax - 1, 0));
            pBrRowT = ui(intParam("brrow", "Browse Row", 0, kRows, 0));
            pBrOpen = ui(boolParam("bropen", "Load", false));
            pBrUp = ui(boolParam("brup", "Folder Up", false));
            pBrHear = ui(boolParam("brhear", "Hear File", false));
            pBrPgUp = ui(boolParam("brpgup", "Page Up", false));
            pBrPgDn = ui(boolParam("brpgdn", "Page Down", false));
            pBrTo = ui(choiceParam("brto", "Load To", {"BREAK", "SNARE", "HAT", "CLAP"}, 0));
            pBrAuto = ui(boolParam("brauto", "Auto Hear", true));
            pExpMidi = ui(boolParam("expmidi", "Export MIDI", false));
            pExpSl = ui(boolParam("expsl", "Export Slices", false));
            // the chop editor: the slice's start and end (per mille of the editor's view), the view, a touch on it, its tools
            pCutStart = ui(intParam("cutst", "Slice Start", 0, 1000, 0));
            pCutEnd = ui(intParam("cuten", "Slice End", 0, 1000, 1000));
            pCutZoom = ui(choiceParam("cutzoom", "Zoom", {"FIT SLICE", "WHOLE LOOP", "1 BAR", "2 BEATS", "1 BEAT", "1/2 BEAT",
                                                          "1/4 BEAT", "1/8 BEAT"}, 0));
            pCutTouch = ui(intParam("cuttouch", "Cut Touch", 0, kZoomCols, 0));
            pCutSplit = ui(boolParam("cutsplit", "Split", false));
            pCutMerge = ui(boolParam("cutmerge", "Merge", false));
            pCutHit = ui(boolParam("cuthit", "Snap To Hit", false));
            pCutAuto = ui(boolParam("cutauto", "Auto Chop", false));
            pZeroSnap = ui(boolParam("zerosnap", "Zero Snap", true));
            pCutUndo = ui(boolParam("cutundo", "Cut Undo", false));
            pResample = ui(boolParam("resample", "Resample", false));
            // CAPTURE: 1, 2 or 4 bars of what K-GLITCH plays, from the next bar line, made the loop (and a .wav)
            pCapture = ui(boolParam("capture", "Capture", false));
            pCapLen = ui(choiceParam("caplen", "Capture Len", {"1 BAR", "2 BARS", "4 BARS"}, 1));
            pCapTo = ui(choiceParam("capto", "Capture To", {"LOOP + WAV", "WAV ONLY"}, 0));
            pUiLast = pCapTo;
        }
        // the display (last, so nothing saved moves when it grows)
        auto ro = [&](mpc::Param p) { p.automatable = false; return addParam(p); };
        pInfo = ro(intParam("info", "Loop Info", 0, 1, 0));
        pDispFirst = pInfo;
        pPlayPos = ro(intParam("playpos", "Play Pos", 0, kWaveCols, kWaveCols));       // kWaveCols: none
        pPlaySlice = ro(intParam("playsl", "Play Slice", 0, 32, 0));                    // 0: none
        pPlayStep = ro(intParam("playstep", "Play Step", 0, kOrdSteps, 0));             // 0: none
        pBarStep = ro(intParam("barstep", "Bar Step", 0, 16, 0));                       // 0: none
        pSlCount = ro(intParam("slcount", "Slice Count", 0, 32, 0));
        pHeld = ro(intParam("held", "Held Slice", 0, 32, 0));                          // 0: no slice pad held
        for (int c = 0; c < kWaveCols; ++c)
            pWave[c] = ro(intParam(("wave" + std::to_string(c + 1)).c_str(), ("Wave " + std::to_string(c + 1)).c_str(), 0,
                                   2 * kWaveColours * kWaveLv - 1, 0));   // (the second half: a cut in the column)
        pBrPath = ro(intParam("brpath", "Browse Path", 0, 999, 0));
        pBrInfo = ro(intParam("brinfo", "Browse Info", 0, 999, 0));
        pBrPage = ro(intParam("brpage", "Browse Page", 0, 999, 0));
        pBrHi = ro(intParam("brhi", "Browse Hi", 0, kRows, 0));
        for (int r = 0; r < kRows; ++r) {
            std::string n = std::to_string(r + 1);
            pBrRow[r] = ro(intParam(("brrow" + n + "t").c_str(), ("Browse " + n).c_str(), 0, 999, 0));
            pBrKind[r] = ro(intParam(("brkind" + n).c_str(), ("Browse Kind " + n).c_str(), 0, 2, 0));
        }
        for (int c = 0; c < kZoomCols; ++c)
            pZw[c] = ro(intParam(("zoom" + std::to_string(c + 1)).c_str(), ("Zoom " + std::to_string(c + 1)).c_str(), 0,
                                 kZoomFrames - 1, 0));
        pZStart = ro(intParam("zstart", "Zoom Start", 0, kZoomCols, kZoomCols));   // kZoomCols: not in view
        pZEnd = ro(intParam("zend", "Zoom End", 0, kZoomCols, kZoomCols));
        pZPos = ro(intParam("zpos", "Zoom Pos", 0, kZoomCols, kZoomCols));
        pCutInfo = ro(intParam("cutinfo", "Cut Info", 0, 999, 0));
        pRecInfo = ro(intParam("recinfo", "Rec Info", 0, 999, 0));
        pCapInfo = ro(intParam("capinfo", "Cap Info", 0, 999, 0));
        pMeterL = ro(intParam("meterl", "Meter L", 0, kMeterLv - 1, 0));     // the output, left and right
        pMeterR = ro(intParam("meterr", "Meter R", 0, kMeterLv - 1, 0));
        pMeterGr = ro(intParam("metergr", "Meter GR", 0, kMeterLv - 1, 0)); // the limiter's reduction, 0.5 dB a step
        pDispLast = pMeterGr;
        int st = !owner_ ? 1 : nBank_ == 0 ? 2 : 0;
        set(pStatus, (float)st);
    }
    static int pct(float v) { return (int)(v * 100.0f + 0.5f); }

    // A preset chosen, or an effect put in a slot: its own settings into the knobs (as the firmware does). A project's
    // load restores the knobs after it (they come later in the saved order), so a saved sound comes back as saved.
    void parameterChanged(int index, float plain) override
    {
        if (index >= pDispFirst && index <= pDispLast && pDispFirst > 0) return;   // (the display: the plugin's own writes)
        dirty_.store(true, std::memory_order_release);
        if ((index == pOrdRnd || index == pOrdUndo || index == pOrdClear) && pressed(index, plain >= 0.5f))
            ordCmd_.store((index == pOrdClear ? 1 : index == pOrdUndo ? 2 : 3) | (plain >= 0.5f ? 0 : 0x100),
                          std::memory_order_release);
        int v = (int)std::lround(plain);
        if (uiParam(index)) {                     // the pages' own logic: on the audio thread (queued from the others)
            if (t_audio) uiChanged(index, v);
            else if (!pqPush(index, v)) pqLost_.store(true);
            return;
        }
        if (index == pKickPre && v != kickPreSeen_) {
            kickPreSeen_ = v;
            const kick_t& k = kickPresets_[(size_t)clampi(v, 0, (int)KICK_PRESETS_ON - 1)];
            set(pKickInt, (float)pct(k.intensity));
            set(pKickTerror, (float)KICK_TERROR(&k));
            set(pKickTerror2, (float)KICK_TERROR2(&k));
            set(pSubLvl, (float)pct(k.l[KL_SUB].level));
            set(pSubPitch, (float)pct(k.l[KL_SUB].pitch));
            set(pSubDecay, (float)pct(k.l[KL_SUB].decay));
            set(pSubTone, (float)pct(k.l[KL_SUB].tone));
            set(pPunchLvl, (float)pct(k.l[KL_PUNCH].level));
            set(pPunchPitch, (float)pct(k.l[KL_PUNCH].pitch));
            set(pPunchDecay, (float)pct(k.l[KL_PUNCH].decay));
            set(pGritLvl, (float)pct(k.l[KL_GRIT].level));
            set(pClickLvl, (float)pct(k.l[KL_CLICK].level));
        }
        for (int d = 0; d < 3; ++d)
            if (index == pPercPre[d] && v != percPreSeen_[d]) {
                percPreSeen_[d] = v;
                perc_voice_t pv;
                perc_preset(&pv, (uint32_t)d, (uint32_t)clampi(v, 0, (int)PERC_PRESETS - 1));
                set(pPercLvl[d], (float)pct(pv.level));
                set(pPercTune[d], (float)pct(pv.tune));
                set(pPercDecay[d], (float)pct(pv.decay));
                set(pPercTone[d], (float)pct(pv.tone));
            }
        for (int k = 0; k < (int)BRK_FX_SLOTS; ++k)
            if (index == pFxType[k] && v != fxTypeSeen_[k]) {
                fxTypeSeen_[k] = v;
                brk_fxslot_t s;
                brk_fx_slot_defaults(&s, v);
                set(pFxA[k], s.p[0]);
                set(pFxB[k], s.p[1]);
                set(pFxC[k], s.p[2]);
                set(pFxMix[k], (float)pct(s.mix));
                if (v != FXT_EMPTY) set(pFxOn[k], 1.0f);
            }
        if ((index == pLaneClear || index == pLaneUndo || index == pLaneRnd) && pressed(index, plain >= 0.5f))
            laneCmd_.store((index == pLaneClear ? 1 : index == pLaneUndo ? 2 : 3) | (plain >= 0.5f ? 0 : 0x100),
                           std::memory_order_release);
    }
    static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

    // A button pressed (the skin's one-button toggles, bound to a parameter the plugin sets back to 0): the MPC flips the
    // value it holds at each press (1, 0, 1 ...) whatever the plugin set, other hosts send 1 each time; so a press is a
    // 1, or any value from the host other than its last one. The plugin's own writes are not presses, nor a project's
    // values (a 0 while a project is taken in).
    bool pressed(int index, int v)
    {
        if (t_self || index < 0 || index >= kHostV) return false;
        int was = hostV_[index].exchange(v ? 1 : 0);
        if (v >= 1) return true;
        return was != 0 && !staged_.ready.load() && !justLoaded_.load();
    }
    void selfReset(int i)                    // (audio thread) a button back up, the MPC told
    {
        t_self = true;
        set(i, 0.0f);
        t_self = false;
        notify(i);
    }
    // Parameter changes come from any thread (the MPC's screen, a project loading); the slice editor's, the SAMPLE page's
    // and the chop's own logic keeps state the audio thread reads as it plays, so it runs on the audio thread only: a
    // change from another thread is queued (a bounded queue, never a lock) and replayed at the start of the next block.
    bool uiParam(int i) const
    {
        if (i >= pEdit && i <= pUiLast) return true;   // (the editor's, the SAMPLE page's, the chop editor's: in a row)
        if (i == pKeyLen || i == pKeyPitch || i == pKeyMode || i == pKeyDecay) return true;
        if (i >= pRepLen[0] && i <= pRepMode[31]) return true;
        return i >= pPadFx[0] && i <= pPadFx[31];
    }
    void uiChanged(int index, int v)
    {
        if (browseChanged(index, v)) return;
        if (cutChanged(index, v)) return;
        sliceChanged(index, v);
    }
    struct PQ
    {
        std::atomic<uint32_t> seq;
        int idx, v;
    };
    static constexpr uint32_t kPQ = 2048u;
    bool pqPush(int idx, int v)              // (several writers, one reader: a slot is claimed, filled, then published)
    {
        uint32_t pos = pqW_.load(std::memory_order_relaxed);
        for (;;) {
            PQ& c = pq_[pos % kPQ];
            uint32_t sq = c.seq.load(std::memory_order_acquire);
            int32_t d = (int32_t)(sq - pos);
            if (d == 0) {
                if (pqW_.compare_exchange_weak(pos, pos + 1u, std::memory_order_relaxed)) {
                    c.idx = idx;
                    c.v = v;
                    c.seq.store(pos + 1u, std::memory_order_release);
                    return true;
                }
            } else if (d < 0)
                return false;                 // (full)
            else
                pos = pqW_.load(std::memory_order_relaxed);
        }
    }
    void pqDrain()                           // (audio thread)
    {
        for (int guard = 0; guard < (int)kPQ; ++guard) {
            PQ& c = pq_[pqR_ % kPQ];
            if ((int32_t)(c.seq.load(std::memory_order_acquire) - (pqR_ + 1u)) < 0) break;
            int idx = c.idx, v = c.v;
            c.seq.store(pqR_ + kPQ, std::memory_order_release);
            ++pqR_;
            uiChanged(idx, v);
        }
        if (pqLost_.exchange(false)) {        // (never, unless thousands of changes at once: the editor shown anew)
            syncProxies();
            waveDirty_ = true;
        }
    }
    // The MPC is told of the values the plugin writes (its screen follows them) by the worker thread, not the audio one
    void notify(int i)
    {
        if (i >= 0 && i < kNtfWords * 64) ntf_[i >> 6].fetch_or(1ull << (i & 63), std::memory_order_relaxed);
    }
    void flushNotify()                       // (worker thread)
    {
        for (int w = 0; w < kNtfWords; ++w) {
            uint64_t m = ntf_[w].exchange(0ull, std::memory_order_acq_rel);
            while (m) {
                int b = __builtin_ctzll(m);
                m &= m - 1ull;
                notifyHostParameterChanged(w * 64 + b);
            }
        }
    }

    // ------------------------------------------------------------------ the SAMPLE page, the exports --
    // A file browser in the plugin's own page (the MPC gives a VST no file dialog): the drives' folders and .wav files,
    // ten rows a page; a touch selects, a touch again (or LOAD) opens the folder or loads the file, as a break (into the
    // next free place of the 32: User Break follows it) or a drum's one-shot. The files are read, cut and saved by a
    // thread of the plugin's (never the audio thread); the audio thread only reads what it is told is ready.
    enum { BR_OPEN = 1, BR_UP, BR_HEAR, BR_EXPMIDI, BR_EXPSL };
    static constexpr const char* kBackRow = ".. BACK";   // (a folder's first row: its path empty)
    struct Entry
    {
        std::string name, path;
        bool dir;
    };

    // (audio thread) the page's controls
    bool browseChanged(int index, int v)
    {
        int n = brCount_.load();
        if (index == pBrSel) {
            int c = clampi(v, 0, std::max(0, n - 1));
            brSel_.store(c);
            if (c != v && n > 0) set(pBrSel, (float)c);
            notifySel_ = true;
            return true;
        }
        bool press = v >= 1;
        int cmd = 0;
        if (index == pBrRowT) {
            if (press) {
                int at = brSel_.load() / kRows * kRows + v - 1;
                if (at < n) {
                    bool dir = at < kBrMax && brKind_[at].load() == 1u;
                    if (at != brSel_.load()) set(pBrSel, (float)at);
                    if (dir || at == brSel_.load()) cmd = BR_OPEN;   // (a folder, BACK: at once; a file: touched again)
                }
                momentary_ |= 1u << 0;
            }
            if (cmd) brCmd_.store(cmd);
            return true;
        }
        struct { int p, cmd, bit; } B[] = {{pBrOpen, BR_OPEN, 1}, {pBrUp, BR_UP, 2}, {pBrHear, BR_HEAR, 3},
                                           {pExpMidi, BR_EXPMIDI, 4}, {pExpSl, BR_EXPSL, 5}, {pBrPgUp, -1, 6},
                                           {pBrPgDn, -2, 7}};
        for (auto& b : B)
            if (index == b.p) {
                if (!pressed(index, v)) return true;
                momentary_ |= 1u << b.bit;
                if (b.cmd > 0) brCmd_.store(b.cmd);
                else set(pBrSel, (float)clampi(brSel_.load() + (b.cmd == -1 ? -kRows : kRows), 0, std::max(0, n - 1)));
                return true;
            }
        if (index == pResample) {                 // RESAMPLE: a press starts the take, a press again ends it
            if (pressed(index, v)) {
                momentary_ |= 1u << 15;
                int st = recState_.load();
                if (st == 0) {
                    recFrames_.store(0u);
                    recState_.store(1);
                } else if (st == 1)
                    recState_.store(2);
            }
            return true;
        }
        if (index == pCapture) {                  // CAPTURE: a press arms it (the worker readies the take); again: let go
            if (pressed(index, v)) {
                momentary_ |= 1u << 16;
                int cs = capState_.load(std::memory_order_acquire);
                if (cs == 0) capWant_.store(true);
                else if (cs == 1 || cs == 2) {
                    capState_.store(0, std::memory_order_release);
                    capCancel_.store(true);
                }
            }
            return true;
        }
        return index == pBrTo || index == pBrAuto || index == pCapLen || index == pCapTo;
    }
    // (audio thread, in process) the page's buttons back up, and told to the MPC
    void browseButtons()
    {
        uint32_t m = momentary_;
        momentary_ = 0u;
        const int P[] = {pBrRowT, pBrOpen, pBrUp, pBrHear, pExpMidi, pExpSl, pBrPgUp, pBrPgDn, pCutTouch, pCutSplit,
                         pCutMerge, pCutHit, pCutAuto, pWaveTouch, pCutUndo, pResample, pCapture};
        for (int b = 0; b < 17; ++b)
            if (m >> b & 1u) selfReset(P[b]);
        if (notifySel_) {
            notifySel_ = false;
            notify(pBrSel);
        }
        int rq = selBrkReq_.exchange(0);       // a loop loaded: User Break on its place, cut on its hits (TRANSIENT, AUTO:
        if (rq > 0) {                          // the chop editor then for the finest; a capture: on the grid, in time)
            int cm = selBrkMode_.exchange(CM_TRANS);
            set(pUserBrk, (float)rq);
            set(pChopMode, (float)cm);
            if (capSeqOff_.exchange(false)) {  // (a capture with the drums in it: the drums' own steps no longer doubled)
                set(pSeqOn, 0.0f);
                notify(pSeqOn);
            }
            set(pChops, 0.0f);
            set(pEdit, 0.0f);
            for (int i : {pUserBrk, pChopMode, pChops, pEdit}) notify(i);
        }
        int sq = selSmpReq_.exchange(0);       // a one-shot loaded: the drum on it
        if (sq > 0) {
            set(pPercSmp[(sq >> 8) & 3], (float)(sq & 0xFF));
            notify(pPercSmp[(sq >> 8) & 3]);
        }
    }

    // (UI thread) what the page shows
    bool browseFormat(int index, float plain, std::string& out)
    {
        int v = (int)std::lround(plain);
        if (index == pUserBrk || index == pPercSmp[0] || index == pPercSmp[1] || index == pPercSmp[2]) {
            if (v <= 0) { out = "OFF"; return true; }
            bool brk = index == pUserBrk;
            int k = std::min(v, kUserSlots) - 1;
            std::lock_guard<std::mutex> g(mx_);
            const std::string& path = brk ? slotPath_[k] : smpPath_[k];
            bool ready = brk ? brkReady_[k].load() : smpReady_[k].load();
            out = ready && !path.empty() ? shortName(path) : path.empty() ? "EMPTY " + std::to_string(k + 1) : "LOADING";
            return true;
        }
        if (index == pBrSel) {
            int n = brCount_.load();
            char t[32];
            std::snprintf(t, sizeof t, n ? "%d / %d" : "EMPTY", v + 1, n);
            out = t;
            return true;
        }
        if (index == pBrPath || index == pBrInfo) {
            std::lock_guard<std::mutex> g(mx_);
            out = index == pBrPath ? (cwd_.empty() ? std::string("DRIVES") : cwd_) : brMsg_;
            if (out.size() > 31) out = "..." + out.substr(out.size() - 28);   // (31 characters: the folder's end)
            return true;
        }
        if (index == pBrPage) {
            int n = brCount_.load(), pg = brSel_.load() / kRows;
            char t[48];
            std::snprintf(t, sizeof t, "PAGE %d / %d   %d ITEMS", pg + 1, std::max(1, (n + kRows - 1) / kRows), n);
            out = t;
            return true;
        }
        for (int r = 0; r < kRows; ++r)
            if (index == pBrRow[r]) {
                int at = brSel_.load() / kRows * kRows + r;
                std::lock_guard<std::mutex> g(mx_);
                out = at < (int)ents_.size() ? ents_[(size_t)at].name : std::string();
                if (out.size() > 29) out = out.substr(0, 27) + "..";   // (31 characters at most)
                if (at < (int)ents_.size() && ents_[(size_t)at].dir && !ents_[(size_t)at].path.empty()) out += " /";
                return true;
            }
        return false;
    }

    // ---- the worker thread
    void message(const std::string& m)
    {
        {
            std::lock_guard<std::mutex> g(mx_);
            brMsg_ = m;
        }
        msgGen_.fetch_add(1);
    }
    // the drives: the K-GLITCH folder, the drive the plugin is on, every drive the MPC has mounted (/media/...)
    std::vector<Entry> places()
    {
        std::vector<Entry> v;
        auto add = [&](const std::string& name, const std::string& path) {
            if (path.empty() || !isDir(path)) return;
            for (const Entry& e : v)
                if (e.path == path) return;
            v.push_back({name, path, true});
        };
        add("K-GLITCH", kgDir());
        std::string root = driveRoot();
        if (!root.empty()) add(baseName(root) + " (THIS DRIVE)", root);
        for (const char* base : {"/media", "/mnt", "/run/media"})
            if (DIR* d = opendir(base)) {
                std::vector<std::string> names;
                while (dirent* e = readdir(d))
                    if (e->d_name[0] != '.') names.push_back(e->d_name);
                closedir(d);
                std::sort(names.begin(), names.end());
                for (const std::string& n : names) add(n + " (DRIVE)", std::string(base) + "/" + n);
            }
        add("PLUGIN CONTENT", mpc::contentFolder());
        return v;
    }
    void listDir(const std::string& dir, const std::string& selectPath = std::string())
    {
        std::vector<Entry> v;
        if (dir.empty()) v = places();
        else if (DIR* d = opendir(dir.c_str())) {
            while (dirent* e = readdir(d)) {
                std::string n = e->d_name;
                if (n.empty() || n[0] == '.') continue;
                std::string p = dir + "/" + n;
                bool isd = isDir(p);
                if (isd || wavName(n)) v.push_back({n, p, isd});
                if (v.size() >= (size_t)kBrMax) break;
            }
            closedir(d);
            std::sort(v.begin(), v.end(), [](const Entry& a, const Entry& b) {
                if (a.dir != b.dir) return a.dir;
                std::string x = a.name, y = b.name;
                for (char& c : x) c = (char)std::tolower((unsigned char)c);
                for (char& c : y) c = (char)std::tolower((unsigned char)c);
                return x < y;
            });
        }
        if (!dir.empty()) {                    // the first row of every folder: back to the one above (as UP)
            v.insert(v.begin(), Entry{kBackRow, std::string(), true});
            if (v.size() > (size_t)kBrMax) v.resize((size_t)kBrMax);
        }
        int sel = 0;
        for (size_t i = 0; i < v.size(); ++i)
            if (v[i].path == selectPath) sel = (int)i;
        {
            std::lock_guard<std::mutex> g(mx_);
            ents_ = std::move(v);
            cwd_ = dir;
            for (size_t i = 0; i < ents_.size() && i < (size_t)kBrMax; ++i) brKind_[i] = ents_[i].dir ? 1u : 2u;
            brCount_.store((int)ents_.size());
        }
        brSel_.store(sel);
        selAsk_.store(sel + 1);                // (the knob there too: process sets it)
        brGen_.fetch_add(1);
    }
    bool selected(Entry& e)
    {
        std::lock_guard<std::mutex> g(mx_);
        int s = brSel_.load();
        if (s < 0 || s >= (int)ents_.size()) return false;
        e = ents_[(size_t)s];
        return true;
    }
    // a place to fill: the one holding this file already, else an empty one, else the oldest not heard for 2 s
    int freeSlot(bool brk, const std::string& path)
    {
        std::lock_guard<std::mutex> g(mx_);
        std::string* paths = brk ? slotPath_ : smpPath_;
        for (int k = 0; k < kUserSlots; ++k)
            if (paths[k] == path && (brk ? brkReady_[k].load() : smpReady_[k].load())) return -(k + 1);   // (as it is)
        for (int k = 0; k < kUserSlots; ++k)
            if (paths[k].empty()) return k;
        int& next = brk ? nextBrk_ : nextSmp_;
        for (int t = 0; t < kUserSlots; ++t) {
            int k = (next + t) % kUserSlots;
            if (slotFree(brk, k)) {
                next = (k + 1) % kUserSlots;
                return k;
            }
        }
        return kUserSlots;                     // (all 32 in use)
    }
    bool slotFree(bool brk, int k)
    {
        uint32_t now = clock_.load(), used = brk ? brkUse_[k].load() : smpUse_[k].load();
        bool stale = used == 0u || now - used > 88200u;   // (never heard, or not for 2 s)
        if (brk) return brkCur_.load() != k && stale;
        for (int d = 0; d < 3; ++d)
            if (smpCur_[d].load() == k) return false;
        return stale;
    }
    // into place k: not ready first, then (the audio thread then off it) filled, then ready
    bool fillSlot(bool brk, int k, const std::string& path, int drum)
    {
        if (brk) {
            std::unique_ptr<Break> b(new Break());
            if (!buildUserBreak(path, *b)) return false;
            brkReady_[k].store(false);
            dirty_.store(true);                // (were it selected: the bank's break meanwhile)
            for (int w = 0; w < 300 && !slotFree(true, k) && !quit_.load(); ++w)
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            if (brkCur_.load() == k) return false;
            breaks_[(size_t)(nBank_ + k)] = std::move(*b);
            {
                std::lock_guard<std::mutex> g(mx_);
                slotPath_[k] = path;
            }
            brkReady_[k].store(true);
        } else {
            UserSample u;
            if (!buildUserSample(path, u)) return false;
            smpReady_[k].store(false);
            dirty_.store(true);
            for (int w = 0; w < 300 && !slotFree(false, k) && !quit_.load(); ++w)
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            for (int d = 0; d < 3; ++d)
                if (smpCur_[d].load() == k) return false;
            smps_[(size_t)k] = std::move(u);
            {
                std::lock_guard<std::mutex> g(mx_);
                smpPath_[k] = path;
            }
            smpGen_[k].fetch_add(1);
            smpReady_[k].store(true);
        }
        dirty_.store(true);
        (void)drum;
        return true;
    }
    bool loadFile(const std::string& path, int as = -1)   // (as: BREAK, SNARE, HAT, CLAP; -1 LOAD TO's)
    {
        int to = as >= 0 ? clampi(as, 0, 3) : clampi(getInt(pBrTo), 0, 3);
        bool brk = to == 0;
        message("LOADING " + shortName(path));
        int k = freeSlot(brk, path);
        if (k == kUserSlots) { message("32 PLACES IN USE: TRY AGAIN"); return false; }
        if (k < 0) k = -k - 1;
        else if (!fillSlot(brk, k, path, to - 1)) {
            message(brk ? "NOT A LOOP (WAV, 40-300 BPM)" : "NOT A WAV K-GLITCH READS");
            return false;
        }
        if (brk) {
            selBrkReq_.store(k + 1);
            const Break& B = breaks_[(size_t)(nBank_ + k)];   // (cut on its hits: said, and where to fine-tune it)
            message(std::string(B.b.name) + ": " + std::to_string(B.var[CM_TRANS][0].nslices) + " SLICES");
        } else {
            static const char* const DR[3] = {"SNARE", "HAT", "CLAP"};
            selSmpReq_.store((to - 1) << 8 | (k + 1));
            message(std::string(DR[to - 1]) + " " + std::to_string(k + 1) + ": " + shortName(path));
        }
        return true;
    }
    // HEAR: the file as it is, through the plugin's output (a new one stops the one before)
    void hear(const std::string& path)
    {
        std::vector<float> x;
        uint32_t rate = 0;
        if (!readMono(path, 20.0, x, rate)) return;
        if (pvState_.load() != 0) {
            pvState_.store(2);
            for (int w = 0; w < 50 && pvState_.load() != 0; ++w) std::this_thread::sleep_for(std::chrono::milliseconds(4));
            if (pvState_.load() != 0) return;
        }
        pv_ = std::move(x);
        pvStep_.store((float)rate / 44100.0f);
        pvState_.store(1);
    }
    // EXPORT MIDI: the chop as it plays (the order, or the loop's own slices), one note a slice from pad B01 (53), at the
    // MPC's tempo: a .mid the MPC opens as a sequence (MAIN > browser > load), on the track of a K-GLITCH program.
    void exportMidi()
    {
        int bi = showBrk_.load(), c = showCut_.load();
        if (bi < 0 || bi >= (int)breaks_.size()) { message("NO LOOP"); return; }
        const Break& B = breaks_[(size_t)bi];
        const brk_break_t& v = cutOf(B, c);
        int L = (int)v.bars * 16, rev = 0;
        bool ordOn = getBool(pOrdOn);
        struct Ev { int at, len, note; };
        std::vector<Ev> ev;
        int last = -1;                         // (the loop's own slice still sounding from the step before)
        for (int st = 0; st < L; ++st) {
            int o = ordOn ? getInt(pOrd[st % kOrdSteps]) : 0, sl = -1;
            if (o == 0) {                      // "--": the loop's own slice starting there (the one nearest the step, as the
                int k = -1;                    // engine follows the loop), else the note before held on
                for (uint32_t j = 0; j < v.nslices && j < 32u; ++j) {
                    double a = (double)v.slice[j] * L / v.len;
                    if (a >= st + 0.5) break;
                    if (a >= st - 0.5) { k = (int)j; break; }
                }
                if (k < 0 || k == last) {
                    if (!ev.empty() && last >= 0) ev.back().len++;
                    continue;
                }
                ev.push_back({st, 1, NOTE_SLICE_A + k});
                last = k;
                continue;
            } else if (o >= 2) {
                sl = (o - 2) % 32;
                rev += o >= 34;
            }
            last = -1;
            if (sl < 0 || sl >= 32) continue;
            ev.push_back({st, 1, NOTE_SLICE_A + sl});
        }
        const int TPQ = 96, T16 = TPQ / 4;
        std::vector<uint8_t> trk;
        auto vlq = [&](uint32_t d) {
            uint8_t b[5];
            int n = 0;
            b[n++] = (uint8_t)(d & 0x7F);
            while (d >>= 7) b[n++] = (uint8_t)(0x80 | (d & 0x7F));
            while (n) trk.push_back(b[--n]);
        };
        float bpm = lastBpm_.load();
        uint32_t us = (uint32_t)std::lround(60000000.0 / std::max(40.0f, bpm));
        vlq(0); trk.insert(trk.end(), {0xFF, 0x51, 0x03, (uint8_t)(us >> 16), (uint8_t)(us >> 8), (uint8_t)us});
        vlq(0); trk.insert(trk.end(), {0xFF, 0x58, 0x04, 4, 2, 24, 8});
        std::string tn = std::string("K-GLITCH ") + B.b.name;
        vlq(0); trk.insert(trk.end(), {0xFF, 0x03, (uint8_t)tn.size()}); trk.insert(trk.end(), tn.begin(), tn.end());
        struct Raw { uint32_t t; uint8_t on, note; };
        std::vector<Raw> raw;
        for (const Ev& e : ev) {
            raw.push_back({(uint32_t)(e.at * T16), 1, (uint8_t)e.note});
            raw.push_back({(uint32_t)((e.at + e.len) * T16 - 2), 0, (uint8_t)e.note});
        }
        std::stable_sort(raw.begin(), raw.end(), [](const Raw& a, const Raw& b) { return a.t != b.t ? a.t < b.t : a.on < b.on; });
        uint32_t now = 0;
        for (const Raw& r : raw) {
            vlq(r.t - now);
            now = r.t;
            trk.insert(trk.end(), {(uint8_t)(r.on ? 0x90 : 0x80), r.note, (uint8_t)(r.on ? 100 : 0)});
        }
        vlq((uint32_t)(L * T16) - now);        // (the sequence exactly the loop's bars long)
        trk.insert(trk.end(), {0xFF, 0x2F, 0x00});
        std::string dir = kgDir() + "/Exports";
        char nm[64];
        std::snprintf(nm, sizeof nm, "%s ORDER %d", B.b.name, (int)std::lround(bpm));
        std::string path = freePath(dir + "/" + safeName(nm), ".mid");
        std::FILE* f = makeDirs(dir) ? std::fopen(path.c_str(), "wb") : nullptr;
        if (!f) { message("CANNOT WRITE ON THE DRIVE"); return; }
        const uint8_t hd[] = {'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0, (uint8_t)TPQ, 'M', 'T', 'r', 'k'};
        std::fwrite(hd, 1, sizeof hd, f);
        uint32_t n = (uint32_t)trk.size();
        const uint8_t ln[4] = {(uint8_t)(n >> 24), (uint8_t)(n >> 16), (uint8_t)(n >> 8), (uint8_t)n};
        std::fwrite(ln, 1, 4, f);
        std::fwrite(trk.data(), 1, trk.size(), f);
        bool ok = std::fclose(f) == 0;
        message(!ok ? "CANNOT WRITE ON THE DRIVE" : rev ? "MIDI SAVED (REV AS FORWARD)" : "MIDI IN K-GLITCH/EXPORTS");
    }
    // EXPORT SLICES: each slice of the loop as cut now, a .wav each (B01 ...), for an MPC drum program
    void exportSlices()
    {
        int bi = showBrk_.load(), c = showCut_.load();
        if (bi < 0 || bi >= (int)breaks_.size()) { message("NO LOOP"); return; }
        const Break& B = breaks_[(size_t)bi];
        const brk_break_t& v = cutOf(B, c);
        std::string dir = freePath(kgDir() + "/Exports/" + safeName(std::string(B.b.name) + " SLICES"), "");
        if (!makeDirs(dir)) { message("CANNOT WRITE ON THE DRIVE"); return; }
        int n = 0;
        XpmPad pads[128];                      // and an MPC drum program of them: each slice on the pad K-GLITCH plays
        int notes[128];                        // it from (B01 ... C16), the pads' notes K-GLITCH's (A01 = 37): the .mid of
        for (int p = 0; p < 128; ++p) notes[p] = (NOTE_PAD + p) & 127;   // EXPORT MIDI plays it as it plays K-GLITCH
        for (uint32_t k = 0; k < v.nslices && k < 32u; ++k) {
            char nm[48];
            std::snprintf(nm, sizeof nm, "%s %c%02u", B.b.name, k < 16u ? 'B' : 'C', (unsigned)(k % 16u + 1u));
            uint32_t a = std::min(v.slice[k], v.len), z = std::min(v.slice[k + 1u], v.len);
            std::string stem = safeName(nm);
            if (z > a && writeWav16(dir + "/" + stem + ".wav", B.pcm.data() + a, z - a, v.rate)) {
                ++n;
                XpmPad& P = pads[(NOTE_SLICE_A - NOTE_PAD) + k];
                P.sample = stem;
                P.frames = z - a;
                P.muteGroup = 1;               // (one slice at a time, as the loop plays: each cuts the one before)
            }
        }
        bool prg = n > 0 && writeXpm(dir + "/" + safeName(B.b.name) + ".xpm", B.b.name, pads, notes);
        message(std::to_string(n) + (prg ? " SLICES + .XPM IN EXPORTS" : " SLICES IN K-GLITCH/EXPORTS"));
    }
    // RESAMPLE: what K-GLITCH plays (its output, after MASTER; not HEAR's file), a 24-bit stereo .wav in
    // K-GLITCH/Exports/Resample, at most 10 minutes; ended, the SAMPLE page opens its folder on it (LOAD: a new break).
    static constexpr uint32_t kRecMax = 44100u * 600u;
    void recBlock(const float* L, const float* R, int n)  // (audio thread)
    {
        if (recRing_.empty()) return;
        uint32_t w = recW_.load(std::memory_order_relaxed), r = recR_.load(std::memory_order_acquire);
        uint32_t k = (uint32_t)n, room = kRecRing - (w - r);
        if (k > room) {
            k = room;
            recLost_.store(true);
        }
        for (uint32_t i = 0; i < k; ++i) {
            size_t at = (size_t)((w + i) & (kRecRing - 1u)) * 2u;
            recRing_[at] = L[i];
            recRing_[at + 1u] = R[i];
        }
        recW_.store(w + k, std::memory_order_release);
        if (recFrames_.fetch_add(k) + k >= kRecMax) recState_.store(2);
    }
    static void wavHeader24(std::FILE* f, uint32_t frames, uint32_t rate)
    {
        uint32_t data = frames * 6u;
        uint8_t h[44] = {'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, 2, 0};
        auto put = [&](int at, uint32_t v, int nb) { for (int i = 0; i < nb; ++i) h[at + i] = (uint8_t)(v >> (8 * i)); };
        put(4, 36u + data, 4);
        put(24, rate, 4);
        put(28, rate * 6u, 4);
        put(32, 6u, 2);
        put(34, 24u, 2);
        std::memcpy(h + 36, "data", 4);
        put(40, data, 4);
        std::fwrite(h, 1, sizeof h, f);
    }
    void recPump()                             // (worker thread)
    {
        int st = recState_.load();
        if (st == 0) return;
        if (!recF_) {
            std::string dir = kgDir() + "/Exports/Resample";
            char nm[48];
            std::snprintf(nm, sizeof nm, "RESAMPLE %d BPM", (int)std::lround(lastBpm_.load()));
            recPath_ = freePath(dir + "/" + safeName(nm), ".wav");
            recF_ = makeDirs(dir) ? std::fopen(recPath_.c_str(), "wb") : nullptr;
            if (!recF_) {
                recR_.store(recW_.load());
                recState_.store(0);
                message("CANNOT WRITE ON THE DRIVE");
                return;
            }
            wavHeader24(recF_, 0u, 44100u);
            recOut_ = 0u;
            recLost_.store(false);
            message("RESAMPLING...");
        }
        uint32_t r = recR_.load(std::memory_order_relaxed), w = recW_.load(std::memory_order_acquire);
        std::vector<uint8_t> buf;
        buf.reserve((size_t)std::min<uint32_t>(w - r, 8192u) * 6u);
        while (r != w) {
            uint32_t k = std::min<uint32_t>(w - r, 8192u);
            buf.clear();
            for (uint32_t i = 0; i < k; ++i) {
                size_t at = (size_t)((r + i) & (kRecRing - 1u)) * 2u;
                for (int c = 0; c < 2; ++c) {
                    float x = recRing_[at + (size_t)c];
                    x = x > 1.0f ? 1.0f : x < -1.0f ? -1.0f : x;
                    int32_t v = (int32_t)std::lround((double)x * 8388607.0);
                    buf.push_back((uint8_t)v);
                    buf.push_back((uint8_t)(v >> 8));
                    buf.push_back((uint8_t)(v >> 16));
                }
            }
            std::fwrite(buf.data(), 1, buf.size(), recF_);
            r += k;
            recOut_ += k;
            recR_.store(r, std::memory_order_release);
        }
        if (st != 2) return;
        std::fseek(recF_, 0, SEEK_SET);           // ended: the sizes in the header, the file closed
        wavHeader24(recF_, recOut_, 44100u);
        bool ok = std::fclose(recF_) == 0;
        recF_ = nullptr;
        char t[64];
        std::snprintf(t, sizeof t, "%s%.1f S IN EXPORTS/RESAMPLE", recLost_.load() ? "GAPS! " : "", (double)recOut_ / 44100.0);
        {
            std::lock_guard<std::mutex> g(mx_);
            recLast_ = ok ? t : "CANNOT WRITE ON THE DRIVE";
        }
        if (ok && recOut_ > 0u) {
            listDir(recPath_.substr(0, recPath_.find_last_of('/')), recPath_);   // (on the SAMPLE page: LOAD)
            char m[48];
            std::snprintf(m, sizeof m, "RESAMPLED %.1f S: LOAD IT", (double)recOut_ / 44100.0);
            message(m);
        } else
            message(ok ? "RESAMPLE: NOTHING RECORDED" : "CANNOT WRITE ON THE DRIVE");
        recDone_.fetch_add(1);
        recState_.store(0);
    }
    // CAPTURE (audio thread): armed, the take begins at the MPC's next bar line (4/4; stopped: at once) and runs its bars
    // at the tempo then, sample for sample; ended, the worker's
    void capBlock(const float* L, const float* R, int n, bool synced, double ppq, float bpm)
    {
        int cs = capState_.load(std::memory_order_acquire), from = 0;
        if (cs == 1) {
            if (synced) {
                double q = ppq < 0.0 ? ppq : std::fmod(ppq, 4.0);
                double dist = q < 0.0 ? -q : q < 1e-6 ? 0.0 : 4.0 - q;
                double at = dist * 60.0 / (double)bpm * 44100.0;
                if (at >= (double)n) return;
                from = std::min(n - 1, (int)std::lround(at));
            }
            double len = (double)(1 << clampi(capBars_.load(), 0, 2)) * 240.0 / (double)bpm * 44100.0;
            capTotal_.store(std::min(kCapMax, (uint32_t)std::lround(len)));
            capPos_.store(0u);
            capBpm_.store(bpm);
            capSeq_.store(getBool(pSeqOn));
            capState_.store(2, std::memory_order_release);
            cs = 2;
        }
        if (cs != 2) return;
        uint32_t pos = capPos_.load(), tot = capTotal_.load();
        if (capBuf_.size() < (size_t)tot * 2u) return;
        for (int i = from; i < n && pos < tot; ++i, ++pos) {
            capBuf_[(size_t)pos * 2u] = L[i];
            capBuf_[(size_t)pos * 2u + 1u] = R[i];
        }
        capPos_.store(pos);
        if (pos >= tot) capState_.store(3, std::memory_order_release);
    }
    bool writeWav24(const std::string& path, const float* lr, uint32_t frames)
    {
        std::FILE* f = std::fopen(path.c_str(), "wb");
        if (!f) return false;
        wavHeader24(f, frames, 44100u);
        std::vector<uint8_t> buf;
        buf.reserve((size_t)frames * 6u);
        for (size_t i = 0; i < (size_t)frames * 2u; ++i) {
            float x = lr[i];
            x = x > 1.0f ? 1.0f : x < -1.0f ? -1.0f : x;
            int32_t v = (int32_t)std::lround((double)x * 8388607.0);
            buf.push_back((uint8_t)v);
            buf.push_back((uint8_t)(v >> 8));
            buf.push_back((uint8_t)(v >> 16));
        }
        bool ok = std::fwrite(buf.data(), 1, buf.size(), f) == buf.size();
        return std::fclose(f) == 0 && ok;
    }
    // CAPTURE (worker): room for the take, then armed; the take ended: a .wav in K-GLITCH/Exports/Capture named with its
    // tempo ("CAP 01 - 172 BPM.wav": the loop exactly its bars), and (LOOP + WAV) loaded as the loop, cut on the grid
    void capPump()
    {
        if (capCancel_.exchange(false)) {
            {
                std::lock_guard<std::mutex> g(mx_);
                capLast_ = "CANCELLED";
            }
            message("CAPTURE CANCELLED");
            capDone_.fetch_add(1);
        }
        int cs = capState_.load(std::memory_order_acquire);
        if (cs == 0 && capWant_.exchange(false)) {
            if (capBuf_.size() < (size_t)kCapMax * 2u) capBuf_.assign((size_t)kCapMax * 2u, 0.0f);
            capBars_.store(clampi(getInt(pCapLen), 0, 2));
            capState_.store(1, std::memory_order_release);
            message("CAPTURE: FROM THE NEXT BAR");
            return;
        }
        if (cs != 3) return;
        uint32_t n = capPos_.load();
        int bars = 1 << clampi(capBars_.load(), 0, 2);
        char tb[24];
        std::snprintf(tb, sizeof tb, "%.2f", (double)capBpm_.load());
        std::string tempo = tb;
        while (!tempo.empty() && tempo.back() == '0') tempo.pop_back();
        if (!tempo.empty() && tempo.back() == '.') tempo.pop_back();
        std::string dir = kgDir() + "/Exports/Capture", path;
        bool ok = makeDirs(dir);
        for (int k = 1; ok && k < 100 && path.empty(); ++k) {   // (the tempo last in the name: the loader reads it)
            char nm[64];
            std::snprintf(nm, sizeof nm, "CAP %02d - %s BPM.wav", k, tempo.c_str());
            if (!exists(dir + "/" + nm)) path = dir + "/" + nm;
        }
        ok = ok && !path.empty() && writeWav24(path, capBuf_.data(), n);
        capState_.store(0, std::memory_order_release);   // (the take written: the room free for the next)
        std::string nm = ok ? shortName(path) : std::string();
        std::string last;
        if (!ok) {
            last = "CANNOT WRITE ON THE DRIVE";
            message(last);
        } else if (getInt(pCapTo) == 1) {
            last = nm + ": .WAV IN EXPORTS";
            listDir(dir, path);                   // (on the SAMPLE page)
            message("CAPTURED " + std::to_string(bars) + (bars > 1 ? " BARS" : " BAR") + ": EXPORTS/CAPTURE");
        } else {
            selBrkMode_.store(CM_GRID);
            capSeqOff_.store(capSeq_.load());
            if (loadFile(path, 0)) {
                last = nm + ": THE LOOP";
                message("CAPTURED: NOW THE LOOP, PADS B / C" + std::string(capSeq_.load() ? ", DRUM SEQ OFF" : ""));
            } else {
                selBrkMode_.store(CM_TRANS);
                capSeqOff_.store(false);
                last = nm + ": .WAV IN EXPORTS";
            }
        }
        {
            std::lock_guard<std::mutex> g(mx_);
            capLast_ = last;
        }
        capDone_.fetch_add(1);
    }
    void work()
    {
        listDir(std::string());
        message("FOLDER: TOUCH  FILE: TWICE");
        int seen = -1, seenGen = -1;
        while (!quit_.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            flushNotify();                     // (the values the audio thread wrote, told to the MPC from here)
            std::vector<std::pair<int, std::string>> pb, ps;
            std::string dir;
            bool dirOn = false;
            {
                std::lock_guard<std::mutex> g(mx_);
                pb.swap(pendBrk_);
                ps.swap(pendSmp_);
                dirOn = pendDirOn_;
                pendDirOn_ = false;
                dir.swap(pendDir_);
            }
            if (dirOn && (dir.empty() || isDir(dir))) listDir(dir);   // (the project's folder on the SAMPLE page)
            for (auto& j : pb)                 // a project's places, as it was saved
                if (!fillSlot(true, j.first, j.second, 0)) message("MISSING: " + shortName(j.second));
            for (auto& j : ps)
                if (!fillSlot(false, j.first, j.second, 0)) message("MISSING: " + shortName(j.second));
            int c = brCmd_.exchange(0);
            Entry e;
            if (c == BR_OPEN && selected(e) && !(e.dir && e.path.empty())) {
                if (e.dir) listDir(e.path);
                else loadFile(e.path);
            } else if (c == BR_UP || (c == BR_OPEN && selected(e) && e.dir && e.path.empty())) {
                std::string cwd;
                {
                    std::lock_guard<std::mutex> g(mx_);
                    cwd = cwd_;
                }
                bool place = false;
                for (const Entry& p : places()) place = place || p.path == cwd;
                size_t a = cwd.find_last_of('/');
                listDir(place || a == std::string::npos || a == 0 ? std::string() : cwd.substr(0, a), cwd);
            } else if (c == BR_HEAR && selected(e) && !e.dir) {
                hear(e.path);
            } else if (c == BR_EXPMIDI) {
                exportMidi();
            } else if (c == BR_EXPSL) {
                exportSlices();
            }
            recPump();
            capPump();
            int s = brSel_.load(), gn = brGen_.load();   // AUTO HEAR: a file selected is heard (not a folder just opened)
            if (gn == seenGen && s != seen && getBool(pBrAuto) && selected(e) && !e.dir) hear(e.path);
            seen = s;
            seenGen = gn;
        }
        if (recF_) {                           // (the plugin closed while recording: the take kept, whole)
            recState_.store(2);
            recPump();
        }
    }

    // ------------------------------------------------------------------ the slice editor --
    // Each slice keeps its own settings (sl_); the editor's controls are one set the plugin fills with the slice touched
    // and writes back into it. FX Bxx (a preset) and the BREAK page's Key settings (every slice at once) write them too.
    int editIdx() const { return getInt(pEdit) - 1; }   // -1: closed
    void sliceDefaults(SliceSet& s) const
    {
        s = SliceSet();
        s.len = (uint8_t)clampi(getInt(pKeyLen), 0, (int)BRK_KEY_LENS_ALL - 1);
        s.pitch = (int8_t)getInt(pKeyPitch);
        s.mode = (uint8_t)clampi(getInt(pKeyMode), 0, BRK_KEY_MODES - 1);
        s.decay = (uint8_t)clampi(getInt(pKeyDecay), 0, 15);
    }
    void presetInto(SliceSet& s, int pre)
    {
        const uint8_t* e = PADFX[clampi(pre, 0, kPadFx - 1)];
        s.fx = e[0];
        s.amt = e[1];
        s.tone = e[2];
        s.lvl = e[3];
    }
    void syncProxies()                    // the editor shows the slice
    {
        int e = editIdx();
        if (e < 0 || e >= 32) return;
        const SliceSet c = sl_[e];
        bool was = syncing_;
        syncing_ = true;
        set(pSlPre, (float)getInt(pPadFx[e]));
        set(pSlFx, c.fx);
        set(pSlAmt, c.amt);
        set(pSlTone, c.tone);
        set(pSlLvl, c.lvl);
        set(pSlLen, c.len);
        set(pSlPitch, c.pitch);
        set(pSlMode, c.mode);
        set(pSlDecay, c.decay);
        set(pSlFilt, c.filt);
        set(pSlCut, c.cut);
        set(pSlRes, c.res);
        syncing_ = was;
        for (int i : {pEdit, pSlPre, pSlFx, pSlAmt, pSlTone, pSlLvl, pSlLen, pSlPitch, pSlMode, pSlDecay, pSlFilt, pSlCut, pSlRes})
            notify(i);   // (the MPC's screen shows the slice's own values)
    }
    void markCustom(int e)                // the slice's effect no longer a preset's
    {
        bool was = syncing_;
        syncing_ = true;
        set(pPadFx[e], (float)kPadFxCustom);
        set(pSlPre, (float)kPadFxCustom);
        syncing_ = was;
        notify(pPadFx[e]);
        notify(pSlPre);
    }
    void repShow(int k)                   // REPEAT shows pad k's LENGTH and MODE as its slice has them
    {
        if (k < 0 || k >= 32) return;
        bool was = syncing_;
        syncing_ = true;
        set(pRepLen[k], (float)repOf(sl_[k].len));
        set(pRepMode[k], (float)clampi(sl_[k].mode, 0, BRK_KEY_MODES - 1));
        syncing_ = was;
        notify(pRepLen[k]);
        notify(pRepMode[k]);
    }
    void repShowAll() { for (int k = 0; k < 32; ++k) repShow(k); }
    uint32_t sliceCount() const
    {
        return curBreak_ >= 0 ? cutOf(breaks_[(size_t)curBreak_], curCut_).nslices : 16u;
    }
    // true: the index was the slice editor's (nothing else to do)
    bool sliceChanged(int index, int v)
    {
        if (index >= pRepLen[0] && index <= pRepMode[31]) {   // REPEAT: a pad's LENGTH or MODE, into its slice
            bool len = index <= pRepLen[31];
            int k = index - (len ? pRepLen[0] : pRepMode[0]);
            if (syncing_ || k < 0 || k >= 32) return true;
            if (len) sl_[k].len = REP_LEN[clampi(v, 0, kRepLens - 1)];
            else sl_[k].mode = (uint8_t)clampi(v, 0, BRK_KEY_MODES - 1);
            dirty_.store(true, std::memory_order_release);
            if (k == editIdx()) syncProxies();
            return true;
        }
        for (int k = 0; k < 32; ++k)
            if (index == pPadFx[k]) {
                if (!syncing_ && v < kPadFx) presetInto(sl_[k], v);
                if (k == editIdx() && !syncing_) syncProxies();
                return true;
            }
        if (index == pKeyLen || index == pKeyPitch || index == pKeyMode || index == pKeyDecay) {
            for (SliceSet& c : sl_) {             // (the BREAK page's: every slice's pad at once)
                if (index == pKeyLen) c.len = (uint8_t)clampi(v, 0, (int)BRK_KEY_LENS_ALL - 1);
                else if (index == pKeyPitch) c.pitch = (int8_t)clampi(v, -12, 12);
                else if (index == pKeyMode) c.mode = (uint8_t)clampi(v, 0, BRK_KEY_MODES - 1);
                else c.decay = (uint8_t)clampi(v, 0, 15);
            }
            if (!syncing_) syncProxies();
            if (index == pKeyLen || index == pKeyMode) repShowAll();
            return true;
        }
        if (index == pEdit) {
            syncProxies();
            waveDirty_ = true;
            edView_ = false;                      // (the chop editor on that slice)
            if (!syncing_ && !padEdit_ && v >= 1 && !playing_) hearReq_.store(v, std::memory_order_release);   // (stopped: heard)
            return true;
        }
        if (index == pWaveTouch) {
            if (v >= 1 && v <= kWaveCols) {
                if (waveSlice_[v - 1] < 32u) set(pEdit, (float)(waveSlice_[v - 1] + 1));
                momentary_ |= 1u << 13;              // (back to none: the same column touched again counts)
            }
            return true;
        }
        bool hit = index == pSlPre || index == pSlFx || index == pSlAmt || index == pSlTone || index == pSlLvl ||
                   index == pSlLen || index == pSlPitch || index == pSlMode || index == pSlDecay || index == pSlFilt ||
                   index == pSlCut || index == pSlRes;
        bool btn = index == pSlHear || index == pSlPrev || index == pSlNext || index == pSlAll || index == pSlReset;
        if (btn) {
            if (pressed(index, v))
                slCmd_.store(index == pSlHear ? 1 : index == pSlPrev ? 2 : index == pSlNext ? 3 : index == pSlAll ? 4 : 5,
                             std::memory_order_release);
            return true;
        }
        if (!hit) return false;
        int e = editIdx();
        if (syncing_ || e < 0 || e >= 32) return true;
        SliceSet& c = sl_[e];
        if (index == pSlPre) {
            set(pPadFx[e], (float)v);             // (a preset: into the slice, and back here)
            return true;
        }
        uint8_t u = (uint8_t)clampi(v, 0, 255);
        if (index == pSlFx && c.fx != u) { c.fx = (uint8_t)clampi(v, 0, BRK_SLX - 1); markCustom(e); }
        else if (index == pSlAmt && c.amt != u) { c.amt = u; markCustom(e); }
        else if (index == pSlTone && c.tone != u) { c.tone = u; markCustom(e); }
        else if (index == pSlLvl && c.lvl != u) { c.lvl = u; markCustom(e); }
        else if (index == pSlLen) { c.len = (uint8_t)clampi(v, 0, (int)BRK_KEY_LENS_ALL - 1); repShow(e); }
        else if (index == pSlPitch) c.pitch = (int8_t)clampi(v, -12, 12);
        else if (index == pSlMode) { c.mode = (uint8_t)clampi(v, 0, BRK_KEY_MODES - 1); repShow(e); }
        else if (index == pSlDecay) c.decay = (uint8_t)clampi(v, 0, 15);
        else if (index == pSlFilt) c.filt = (uint8_t)clampi(v, 0, BRK_SLF - 1);
        else if (index == pSlCut) c.cut = (uint8_t)clampi(v, 0, 100);
        else if (index == pSlRes) c.res = (uint8_t)clampi(v, 0, 100);
        return true;
    }
    // the editor's buttons (audio thread, as the order's): 1 hear, 2 previous, 3 next, 4 copy to all, 5 reset
    void sliceCommand(int c)
    {
        int e = editIdx();
        int ns = (int)std::max(1u, std::min(32u, sliceCount()));
        if (c == 2 || c == 3) {
            e = e < 0 ? 0 : (e + (c == 3 ? 1 : ns - 1)) % ns;
            set(pEdit, (float)(e + 1));
            return;
        }
        if (e < 0 || e >= 32) return;
        if (c == 1) hearReq_.store(e + 1, std::memory_order_release);
        else if (c == 4) {
            bool was = syncing_;
            syncing_ = true;
            for (int k = 0; k < 32; ++k)
                if (k != e) {
                    sl_[k] = sl_[e];
                    set(pPadFx[k], (float)getInt(pPadFx[e]));
                }
            syncing_ = was;
            repShowAll();
        } else if (c == 5) {
            sliceDefaults(sl_[e]);
            bool was = syncing_;
            syncing_ = true;
            set(pPadFx[e], 0.0f);
            syncing_ = was;
            syncProxies();
            repShow(e);
        }
        dirty_.store(true, std::memory_order_release);
    }

    // ------------------------------------------------------------------ the chop editor --
    // F1 > EDIT: the slice edited (Edit Slice: a touch on the cells or the wave, its pad, < >) seen close up, its start and
    // end moved by the knobs (per mille of the view: ZOOM narrows it for the finest moves; at either end of the knob the
    // view moves along) or by a touch on the wave (the marker nearest). The cuts are linked, as the MPC's chops: a slice's
    // end is the next one's start. A cut moved, split or merged makes the loop's cut the player's own (CHOP MODE MANUAL),
    // kept with the project. Everything here runs on the audio thread (between two blocks: the engine sees whole cuts).
    static constexpr uint32_t kMinSlice = 256u;
    // the cut edited made the player's own, the engine on it
    brk_break_t* manual()
    {
        if (curBreak_ < 0) return nullptr;
        Break& B = breaks_[(size_t)curBreak_];
        if ((curCut_ >> 8) != CM_MANUAL || !B.hasMan) {
            brk_break_t now = cutOf(B, curCut_);
            B.man = now;
            B.hasMan = true;
            curCut_ = (curCut_ & 0xFF) | CM_MANUAL << 8;
            showCut_.store(curCut_);
            if (playing_) brk_swap_break(&B.man);
            else brk_set_break(&B.man);
            set(pChopMode, (float)CM_MANUAL);
            notify(pChopMode);
        }
        return &B.man;
    }
    void cutEdited()
    {
        waveDirty_ = zoomDirty_ = true;
        cutGen_.fetch_add(1);
        dirty_.store(true, std::memory_order_release);   // (the order's slices again)
        if (!playing_) edHear_ = 6615;                    // (stopped: the slice heard 150 ms after the last move)
    }
    uint32_t zeroSnap(const Break& B, uint32_t at) const
    {
        if (!getBool(pZeroSnap) || at == 0u || at >= B.b.len) return at;
        uint32_t lim = std::max(1u, B.b.rate / 500u);
        for (uint32_t d = 0; d < lim; ++d) {
            for (int sg = -1; sg <= 1; sg += 2) {
                long i = (long)at + sg * (long)d;
                if (i >= 1 && i < (long)B.b.len && (B.pcm[(size_t)i] >= 0) != (B.pcm[(size_t)i - 1] >= 0)) return (uint32_t)i;
            }
        }
        return at;
    }
    // cut k (0: the first slice's start .. n: the last one's end) to at, between its neighbours
    void moveCut(int k, uint32_t at, bool snap = true, int key = -2)
    {
        const brk_break_t* c = curCutP();
        if (!c) return;
        const Break& B = breaks_[(size_t)curBreak_];
        int n = (int)c->nslices;
        if (k < 0 || k > n) return;
        uint32_t lo = k > 0 ? c->slice[k - 1] + kMinSlice : 0u, hi = k < n ? (c->slice[k + 1] > kMinSlice ? c->slice[k + 1] - kMinSlice : 0u) : c->len;
        if (hi < lo) return;
        if (snap) at = zeroSnap(B, at);
        at = std::max(lo, std::min(hi, at));
        if (c->slice[k] == at) return;
        cutSnap(key == -2 ? 1000 + k : key);     // (a run of moves of one marker: one step back)
        brk_break_t* m = manual();
        m->slice[k] = at;
        cutRoles(B.b, *m);
        cutEdited();
    }
    const brk_break_t* curCutP() const
    {
        return curBreak_ >= 0 ? &cutOf(breaks_[(size_t)curBreak_], curCut_) : nullptr;
    }
    // the view: the slice with some room round it (FIT), the whole loop, or a length round the marker moved last
    void fitView()
    {
        const brk_break_t* v = curCutP();
        if (!v || !v->len) return;
        int e = editIdx(), n = (int)v->nslices;
        uint32_t len = v->len, a = e >= 0 && e < n ? v->slice[e] : 0u, z = e >= 0 && e < n ? v->slice[e + 1] : len;
        double beat = (double)len / (4.0 * std::max(1u, v->bars)), A = 0.0, W = (double)len;
        static const double ZW[8] = {0.0, 0.0, 4.0, 2.0, 1.0, 0.5, 0.25, 0.125};
        int zm = clampi(getInt(pCutZoom), 0, 7);
        if (zm == 0) {
            double m = std::max((double)(z - a) * 0.25, beat / 8.0);
            A = (double)a - m;
            W = (double)(z - a) + 2.0 * m;
        } else if (zm >= 2) {
            W = ZW[zm] * beat;
            A = (double)(edFocus_ ? z : a) - W * 0.5;
        }
        W = std::max(64.0, std::min(W, (double)len));
        A = std::max(0.0, std::min(A, (double)len - W));
        viewA_ = (uint32_t)A;
        viewZ_ = std::min(len, (uint32_t)(A + W));
        if (viewZ_ <= viewA_) viewZ_ = viewA_ + 1u;
        edView_ = true;
        zoomDirty_ = true;
        syncCutKnobs();
    }
    uint32_t viewAt(int pm) const { return viewA_ + (uint32_t)((uint64_t)(viewZ_ - viewA_) * (uint32_t)clampi(pm, 0, 1000) / 1000u); }
    int permille(uint32_t at) const
    {
        if (at <= viewA_) return 0;
        if (at >= viewZ_) return 1000;
        return (int)((uint64_t)(at - viewA_) * 1000u / (viewZ_ - viewA_));
    }
    void syncCutKnobs()                       // the START and END knobs where the markers are, in the view
    {
        const brk_break_t* v = curCutP();
        int e = editIdx();
        if (!v || e < 0 || e >= (int)v->nslices) return;
        bool was = syncing_;
        syncing_ = true;
        set(pCutStart, (float)permille(v->slice[e]));
        set(pCutEnd, (float)permille(v->slice[e + 1]));
        syncing_ = was;
        notify(pCutStart);
        notify(pCutEnd);
    }
    // the slice holding sample at (-1: none)
    static int sliceAt(const brk_break_t& v, uint32_t at)
    {
        if (v.nslices == 0u || at < v.slice[0] || at >= v.slice[v.nslices]) return -1;
        int k = 0;
        while (k + 1 < (int)v.nslices && v.slice[k + 1] <= at) ++k;
        return k;
    }
    // true: the index was the chop editor's
    bool cutChanged(int index, int v)
    {
        if (index == pCutStart || index == pCutEnd) {
            int e = editIdx();
            const brk_break_t* c = curCutP();
            if (syncing_ || !c || e < 0 || e >= (int)c->nslices) return true;
            edFocus_ = index == pCutEnd;
            moveCut(e + edFocus_, viewAt(v));
            if (v <= 0 || v >= 1000) fitView();   // (at the knob's end: the view moves on with the marker)
            else syncCutKnobs();
            return true;
        }
        if (index == pCutZoom) {
            edView_ = false;
            return true;
        }
        if (index == pZeroSnap) return true;
        bool press = v >= 1;
        if (index == pCutTouch) {
            if (!press) return true;
            momentary_ |= 1u << 8;
            const brk_break_t* c = curCutP();
            if (!c) return true;
            uint32_t at = viewA_ + (uint32_t)((uint64_t)(viewZ_ - viewA_) * (uint32_t)(2 * v - 1) / (2u * kZoomCols));
            int e = editIdx(), k = sliceAt(*c, at);
            if (e < 0 || e >= (int)c->nslices) {
                if (k >= 0) set(pEdit, (float)(k + 1));
                return true;
            }
            uint32_t ds = at > c->slice[e] ? at - c->slice[e] : c->slice[e] - at,
                     de = at > c->slice[e + 1] ? at - c->slice[e + 1] : c->slice[e + 1] - at;
            if (k >= 0 && k != e && std::min(ds, de) > (viewZ_ - viewA_) / 8u) {
                set(pEdit, (float)(k + 1));      // (far from both markers, in another slice: that slice)
                return true;
            }
            edFocus_ = de < ds;
            moveCut(e + edFocus_, at);
            syncCutKnobs();
            return true;
        }
        struct { int p, cmd, bit; } B[] = {{pCutSplit, 1, 9}, {pCutMerge, 2, 10}, {pCutHit, 3, 11}, {pCutAuto, 4, 12},
                                           {pCutUndo, 5, 14}};
        for (auto& b : B)
            if (index == b.p) {
                if (!pressed(index, v)) return true;
                momentary_ |= 1u << b.bit;
                cutCommand(b.cmd);
                return true;
            }
        return false;
    }
    // SPLIT (at the strongest hit inside, else the middle), MERGE (with the next; the last: with the one before), SNAP TO
    // HIT (the start onto the nearest hit), AUTO CHOP (back to TRANSIENT, AUTO: the player's cut let go)
    void cutCommand(int c)
    {
        if (curBreak_ < 0) return;
        Break& B = breaks_[(size_t)curBreak_];
        int e = editIdx();
        if (c == 5) {
            cutUndo();
            return;
        }
        if (c == 4) {
            if (B.hasMan || curCut_ != (CM_TRANS << 8)) cutSnap(-1);
            B.hasMan = false;
            set(pChopMode, (float)CM_TRANS);
            set(pChops, 0.0f);
            notify(pChopMode);
            notify(pChops);
            cutEdited();
            edView_ = false;
            return;
        }
        const brk_break_t* cur = curCutP();
        if (!cur || e < 0 || e >= (int)cur->nslices) return;
        if (c == 1) {
            if (cur->nslices >= BRK_MAX_SLICES || cur->slice[e + 1] - cur->slice[e] < 2u * kMinSlice) return;
            cutSnap(-1);
            brk_break_t* m = manual();
            uint32_t a = m->slice[e], z = m->slice[e + 1], at = 0u;
            float best = -1.0f;
            for (const Hit& h : B.hits)
                if (h.at > a + kMinSlice && h.at + kMinSlice < z && h.str > best) { best = h.str; at = h.at; }
            if (best < 0.0f) at = std::max(a + kMinSlice, std::min(z - kMinSlice, zeroSnap(B, a + (z - a) / 2u)));
            for (int k = (int)m->nslices; k > e; --k) m->slice[k + 1] = m->slice[k];
            m->slice[e + 1] = at;
            m->nslices++;
            cutRoles(B.b, *m);
            cutEdited();
            edView_ = false;
        } else if (c == 2) {
            if (cur->nslices <= 1u) return;
            cutSnap(-1);
            brk_break_t* m = manual();
            int k = e + 1 < (int)m->nslices ? e + 1 : e;   // (the cut taken out)
            for (int i = k; i < (int)m->nslices; ++i) m->slice[i] = m->slice[i + 1];
            m->nslices--;
            cutRoles(B.b, *m);
            if (e >= (int)m->nslices) set(pEdit, (float)m->nslices);
            cutEdited();
            edView_ = false;
        } else if (c == 3) {
            uint32_t lo = e > 0 ? cur->slice[e - 1] + kMinSlice : 0u, hi = cur->slice[e + 1] > kMinSlice ? cur->slice[e + 1] - kMinSlice : 0u;
            uint32_t a = cur->slice[e], best = a, bd = 0xFFFFFFFFu;
            for (const Hit& h : B.hits)
                if (h.at >= lo && h.at <= hi) {
                    uint32_t d = h.at > a ? h.at - a : a - h.at;
                    if (d < bd) { bd = d; best = h.at; }
                }
            if (bd != 0xFFFFFFFFu) moveCut(e, best, false, -1);
            edFocus_ = 0;
            syncCutKnobs();
        }
    }
    // UNDO: the chop editor's steps back, the loop's cut as it was before each (a move, a split, a merge, a snap, AUTO
    // CHOP); a run of moves of the same marker is one step (until it rests for a second or another marker moves). The
    // steps are the loop's being edited: another loop picked, a project loaded, they are let go.
    struct CutSnap
    {
        brk_break_t man;
        int cut, edit;
        bool hasMan;
    };
    static constexpr int kCutUndo = 32;
    void cutSnap(int key)
    {
        if (curBreak_ < 0) return;
        if (cutHistBrk_ != curBreak_) {
            cutHistN_ = 0;
            cutHistBrk_ = curBreak_;
            cutHistKey_ = -1;
        }
        uint32_t now = clock_.load();
        bool same = key >= 0 && key == cutHistKey_ && now - cutHistAt_ < 44100u && cutHistN_ > 0;
        cutHistKey_ = key;
        cutHistAt_ = now;
        if (same) return;
        if (cutHistN_ == kCutUndo) {             // (full: the oldest step let go)
            for (int i = 1; i < kCutUndo; ++i) cutHist_[i - 1] = cutHist_[i];
            --cutHistN_;
        }
        const Break& B = breaks_[(size_t)curBreak_];
        CutSnap& s = cutHist_[cutHistN_++];
        s.man = B.man;
        s.hasMan = B.hasMan;
        s.cut = curCut_;
        s.edit = getInt(pEdit);
        cutUndoN_.store(cutHistN_);
    }
    void cutUndo()
    {
        if (curBreak_ < 0 || cutHistBrk_ != curBreak_ || cutHistN_ <= 0) {
            cutHistN_ = 0;
            cutUndoN_.store(0);
            return;
        }
        const CutSnap s = cutHist_[--cutHistN_];
        cutUndoN_.store(cutHistN_);
        cutHistKey_ = -1;
        Break& B = breaks_[(size_t)curBreak_];
        B.man = s.man;
        B.hasMan = s.hasMan;
        curCut_ = s.cut;
        showCut_.store(curCut_);
        const brk_break_t* v = &cutOf(B, curCut_);
        if (playing_) brk_swap_break(v);
        else brk_set_break(v);
        set(pChopMode, (float)(s.cut >> 8));
        set(pChops, (float)(s.cut & 0xFF));
        notify(pChopMode);
        notify(pChops);
        if (s.edit != getInt(pEdit) && s.edit <= (int)v->nslices) {
            set(pEdit, (float)s.edit);
            notify(pEdit);
        }
        cutEdited();
        edView_ = false;
    }
    void cutHistClear()
    {
        cutHistN_ = 0;
        cutHistBrk_ = -1;
        cutHistKey_ = -1;
        cutUndoN_.store(0);
    }
    // a project's cut for one of the player's places, kept until that place plays (the worker leaves a place playing alone)
    struct ManPend
    {
        bool on = false;
        uint32_t len = 0u, n = 0u, cut[BRK_MAX_SLICES + 1] = {};
    };
    void applyPendingMan(int k)
    {
        ManPend& p = manPend_[k];
        if (!p.on || !brkReady_[k].load()) return;
        Break& B = breaks_[(size_t)(nBank_ + k)];
        p.on = false;
        if (B.b.len != p.len) return;            // (another file there now)
        setMan(B, p.n, p.cut);
    }
    static bool setMan(Break& B, uint32_t n, const uint32_t* cut)
    {
        if (n < 1u || n > BRK_MAX_SLICES || cut[n] > B.b.len) return false;
        for (uint32_t k = 0; k < n; ++k)
            if (cut[k + 1] <= cut[k]) return false;
        B.man = B.b;
        B.man.nslices = n;
        for (uint32_t k = 0; k <= n; ++k) B.man.slice[k] = cut[k];
        cutRoles(B.b, B.man);
        B.hasMan = true;
        return true;
    }

    // The FX slots' three settings, shown as the effect reads them (brk_fx.c's mappings).
    bool formatValue(int index, float plain, std::string& out) override
    {
        char t[32];
        if (browseFormat(index, plain, out)) return true;
        if (index == pInfo) {
            int b = showBrk_.load(std::memory_order_relaxed), c = showCut_.load(std::memory_order_relaxed);
            if (b < 0 || b >= (int)breaks_.size()) { out = "NO LOOP"; return true; }
            const brk_break_t& v = cutOf(breaks_[(size_t)b], c);
            char u[96];
            static const char* const TAG[kChopModes] = {"", " HITS", " AUTO", " EDIT"};
            std::snprintf(u, sizeof u, "%.1f BPM  %u BAR%s  %u SL%s", (double)v.bpm_x100 * 0.01, (unsigned)v.bars,
                          v.bars > 1u ? "S" : "", (unsigned)v.nslices, TAG[c >> 8 & 3]);   // (31 characters at most)
            out = u;
            return true;
        }
        if (index == pCutStart || index == pCutEnd) {   // the marker's place in the loop
            int at = index == pCutStart ? edS_.load() : edE_.load(), r = std::max(1, edRate_.load());
            if (at < 0) out = "--";
            else { std::snprintf(t, sizeof t, "%.3f s", (double)at / r); out = t; }
            return true;
        }
        if (index == pCapInfo) {                  // CAPTURE: armed, the bar it is in, saved; else the last one
            int cs = capState_.load(), bars = 1 << clampi(capBars_.load(), 0, 2);
            uint32_t bf = std::max(1u, capTotal_.load() / (uint32_t)bars);
            if (cs == 1) out = "ARMED: NEXT BAR";
            else if (cs == 2) {
                std::snprintf(t, sizeof t, "REC  BAR %u / %d", std::min<uint32_t>(capPos_.load() / bf + 1u, (uint32_t)bars), bars);
                out = t;
            } else if (cs == 3) out = "SAVING...";
            else {
                std::lock_guard<std::mutex> g(mx_);
                out = capLast_.empty() ? std::string("PRESS CAPTURE") : capLast_;
            }
            return true;
        }
        if (index == pRecInfo) {                  // RESAMPLE: the take's length while it runs, else the last one's
            if (recState_.load()) {
                std::snprintf(t, sizeof t, "REC  %.1f S", (double)recFrames_.load() / 44100.0);
                out = t;
            } else {
                std::lock_guard<std::mutex> g(mx_);
                out = recLast_.empty() ? std::string("PRESS RESAMPLE TO RECORD") : recLast_;
            }
            return true;
        }
        if (index == pCutInfo) {                  // the slice, its length, the cut's slices and how it was made
            int e = edSl_.load(), n = edN_.load(), m = clampi(edMode_.load(), 0, kChopModes - 1), r = std::max(1, edRate_.load());
            if (e < 0) std::snprintf(t, sizeof t, "%d SLICES  %s", n, CHOP_MODE_NAME[m]);
            else
                std::snprintf(t, sizeof t, "%c%02d  %d ms  %d SL  %s", e < 16 ? 'B' : 'C', e % 16 + 1,
                              (int)std::lround((double)std::max(0, edE_.load() - edS_.load()) * 1000.0 / r), n,
                              CHOP_MODE_NAME[m]);
            out = t;
            return true;
        }
        if (index == pEdit) {
            int v = (int)std::lround(plain);
            if (v <= 0) out = "--";
            else { std::snprintf(t, sizeof t, "SLICE %d  PAD %c%02d", v, v <= 16 ? 'B' : 'C', (v - 1) % 16 + 1); out = t; }
            return true;
        }
        if (index == pHeld) {
            int v = (int)std::lround(plain);
            if (v <= 0) out = "";
            else { std::snprintf(t, sizeof t, "HELD  %c%02d", v <= 16 ? 'B' : 'C', (v - 1) % 16 + 1); out = t; }
            return true;
        }
        if (index == pSlRes || index == pSlLvl) {
            std::snprintf(t, sizeof t, "%d%%", (int)std::lround(plain));
            out = t;
            return true;
        }
        if (index == pSlCut) {                // as brk.c's slice filter reads it: 30 Hz .. 16 kHz
            float f = std::min(30.0f * std::exp2(plain * 0.01f * 9.06f), 19845.0f);
            if (f >= 1000.0f) std::snprintf(t, sizeof t, "%.1f kHz", (double)(f / 1000.0f));
            else std::snprintf(t, sizeof t, "%d Hz", (int)(f + 0.5f));
            out = t;
            return true;
        }
        if (index == pSlCount) {
            std::snprintf(t, sizeof t, "%d SLICES", (int)std::lround(plain));
            out = t;
            return true;
        }
        if (index == pSlAmt || index == pSlTone) {   // as the slice's effect reads them (brk.c voice_fx)
            int e = editIdx();
            int fx = e >= 0 && e < 32 ? (int)sl_[e].fx : (int)SLX_OFF;
            float a = plain * 0.01f;
            if (index == pSlTone) {
                if (fx == SLX_LOPASS || fx == SLX_HIPASS) std::snprintf(t, sizeof t, "RES %d%%", (int)std::lround(plain));
                else if (fx == SLX_RING) std::snprintf(t, sizeof t, "MIX %d%%", (int)std::lround(50.0f + 0.5f * plain));
                else std::snprintf(t, sizeof t, "--");
            } else {
                auto hz = [&](float f) {
                    if (f >= 1000.0f) std::snprintf(t, sizeof t, "%.1f kHz", (double)(f / 1000.0f));
                    else std::snprintf(t, sizeof t, "%d Hz", (int)(f + 0.5f));
                };
                switch (fx) {
                case SLX_LOPASS: hz(16000.0f * std::exp2(-a * 6.74f)); break;
                case SLX_HIPASS: hz(30.0f * std::exp2(a * 7.38f)); break;
                case SLX_CRUNCH: std::snprintf(t, sizeof t, "%d BIT", (int)(16.0f - 12.0f * a + 0.5f)); break;
                case SLX_DRIVE: std::snprintf(t, sizeof t, "x%.1f", (double)(1.0f + 24.0f * a * a)); break;
                case SLX_RING: hz(40.0f * std::exp2(a * 5.64f)); break;
                case SLX_ECHO: case SLX_VERB: std::snprintf(t, sizeof t, "SEND %d%%", (int)std::lround(plain)); break;
                default: std::snprintf(t, sizeof t, "--"); break;
                }
            }
            out = t;
            return true;
        }
        if (index == pPlaySlice || index == pPlayStep || index == pBarStep) {
            int v = (int)std::lround(plain);
            if (v <= 0) out = "--";
            else if (index == pPlaySlice) {   // the slice sounding, and the pad that plays it
                std::snprintf(t, sizeof t, "SL %d  %c%02d", v, v <= 16 ? 'B' : 'C', (v - 1) % 16 + 1);
                out = t;
            } else { std::snprintf(t, sizeof t, "STEP %d", v); out = t; }
            return true;
        }
        for (int d = 0; d < 3; ++d)
            if (index == pSmpFade[d]) {           // the fade to -40 dB, or none
                float ms = perc_sample_ms(plain * 0.01f);
                if (ms <= 0.0f) out = "WHOLE";
                else { std::snprintf(t, sizeof t, "%d ms", (int)(ms + 0.5f)); out = t; }
                return true;
            }
        for (int k = 0; k < (int)BRK_FX_SLOTS; ++k) {
            int which = index == pFxA[k] ? 0 : index == pFxB[k] ? 1 : index == pFxC[k] ? 2 : -1;
            if (which < 0) continue;
            int type = getInt(pFxType[k]);
            float p = plain;
            auto hz = [&](float f) {
                if (f >= 1000.0f) std::snprintf(t, sizeof t, "%.1fk", (double)(f / 1000.0f));
                else std::snprintf(t, sizeof t, "%d Hz", (int)(f + 0.5f));
            };
            auto pc = [&](float f) { std::snprintf(t, sizeof t, "%d%%", (int)(f * 100.0f + 0.5f)); };
            auto ms = [&](float f) { std::snprintf(t, sizeof t, f < 10.0f ? "%.1f ms" : "%.0f ms", (double)f); };
            auto db = [&](float f) { std::snprintf(t, sizeof t, "%+.1f dB", (double)f); };
            switch (type) {
            case FXT_FILTER:
                if (which == 0) hz(30.0f * std::exp2(p * 9.06f));
                else if (which == 1) pc(p);
                else std::snprintf(t, sizeof t, "%s", p < 0.33f ? "LOW" : p < 0.67f ? "BAND" : "HIGH");
                break;
            case FXT_CRUNCH:
                if (which == 0) std::snprintf(t, sizeof t, "%d bit", (int)(16.0f - 14.0f * p + 0.5f));
                else if (which == 1) hz(44100.0f * std::exp2(-p * 5.46f));
                else pc(p);
                break;
            case FXT_DRIVE:
                if (which == 0) std::snprintf(t, sizeof t, "x%.1f", (double)(1.0f + 29.0f * p * p));
                else pc(p);
                break;
            case FXT_PUNCH:
                if (which == 0) pc(p);
                else if (which == 1) ms(0.1f + 29.9f * p * p);
                else ms(20.0f + 480.0f * p);
                break;
            case FXT_FLANGER:
                if (which == 0) std::snprintf(t, sizeof t, "%.2f Hz", (double)(0.02f * std::exp2(p * 9.0f)));
                else if (which == 1) pc(p);
                else std::snprintf(t, sizeof t, "%+d%%", (int)((2.0f * p - 1.0f) * 90.0f));
                break;
            case FXT_RING:
                if (which == 0) hz(20.0f * std::exp2(p * 6.64f));
                else if (which == 1) pc(p);
                else std::snprintf(t, sizeof t, "-");
                break;
            case FXT_TREMOLO:
                if (which == 0) std::snprintf(t, sizeof t, "%s", BRK_TREM_DIV_NAME[clampi((int)(p * (BRK_TREM_DIVS - 1) + 0.5f), 0, BRK_TREM_DIVS - 1)]);
                else if (which == 1) pc(p);
                else std::snprintf(t, sizeof t, "%s %d%%", p < 0.01f ? "TREM" : "PAN", (int)(p * 100.0f + 0.5f));
                break;
            case FXT_REVERB:
                if (which == 2) ms(p * 60.0f);
                else pc(p);
                break;
            case FXT_DELAY:
                if (which == 0) std::snprintf(t, sizeof t, "%s", BRK_DLY_DIV_NAME[clampi((int)(p * (BRK_DLY_DIVS - 1) + 0.5f), 0, BRK_DLY_DIVS - 1)]);
                else pc(which == 1 ? p * 0.95f : p);
                break;
            case FXT_EQ:
                db((p - 0.5f) * 24.0f);
                break;
            case FXT_TAPE:
                if (which == 0) db(p * 24.0f);
                else pc(p);
                break;
            case FXT_CLIP:
                if (which == 0) db(p * 24.0f);
                else if (which == 1) pc(p);
                else db(-p * 12.0f);
                break;
            default:
                pc(p);
                break;
            }
            out = t;
            return true;
        }
        if (index == pDJ || index == pDrumFlt) {
            int v = (int)std::lround(plain);
            if (v == 0) out = "OFF";
            else { std::snprintf(t, sizeof t, "%s %d", v < 0 ? "LP" : "HP", v < 0 ? -v : v); out = t; }
            return true;
        }
        if (index == pKeyDecay || index == pSlDecay) {
            int v = (int)std::lround(plain);
            if (v == 0) out = "NONE";
            else { std::snprintf(t, sizeof t, "%d ms", (int)(brk_key_decay_ms((uint32_t)v) + 0.5f)); out = t; }
            return true;
        }
        return false;
    }

    // ------------------------------------------------------------------ lifecycle --
    void prepare(double, int) override
    {
        if (!owner_ || engineReady_) return;
        dub_.assign(kDubLen * 2u, 0);
        rumble_.assign(4096, 0);
        ovlLine_.assign(2u * OVL_LINE, 0);
        kick_rumble_buf(rumble_.data(), 4096u);
        brk_init();
        brk_fx_init();
        brk_fx_delay_buffer(dub_.data(), kDubLen);
        kick_init();
        perc_init();
        smpSeen_[0] = smpSeen_[1] = smpSeen_[2] = -1;   // (the samples handed to the engine again)
        ovl_init(ovlLine_.data());
        for (int k = 0; k < (int)BRK_FX_SLOTS; ++k) {
            brk_mbc_t m;
            brk_mbc_defaults(&m);
            brk_fx_set_mbc((uint32_t)k, &m);
        }
        for (int k = 0; k < (int)BRK_KFX_SLOTS; ++k) {   // the kick's own two slots: empty
            brk_fxslot_t s;
            brk_fx_slot_defaults(&s, FXT_EMPTY);
            s.on = 0u;
            brk_fx_set_kick_slot((uint32_t)k, &s);
            brk_fxx_t x;
            brk_fxx_defaults(&x, FXT_EMPTY);
            brk_fx_set_fxx(BRK_FX_SLOTS + (uint32_t)k, &x);
        }
        static const float FLAT[8] = {0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f};
        brk_fx_set_kick_eq(FLAT);
        curBreak_ = -1;
        waveDirty_ = true;
        std::fill(shown_, shown_ + kShown, -1);
        engineReady_ = true;
        dirty_.store(true);
    }

    void reset() override
    {
        if (!engineReady_) return;
        brk_play(0);
        playing_ = false;
        held_ = 0u;
        padsHeld_ = 0u;
        padLast_ = -1;
        kill_ = false;
        dirty_.store(true);
    }

    void saveExtraState(std::vector<uint8_t>& out) override
    {
        out.assign(undo_, undo_ + sizeof undo_);   // the lane before the last take or clear (Undo Lane)
        out.push_back(undoOk_ ? 1u : 0u);
        out.insert(out.end(), ordUndo_, ordUndo_ + kOrdSteps);   // the order before its last take, clear or random
        out.push_back(ordUndoOk_ ? 1u : 0u);
        out.push_back('S');                       // the slices' own settings, and which preset each pad's FX shows
        out.push_back('L');
        out.push_back(2u);                        // (2: each slice's filter after its eight bytes)
        for (const SliceSet& c : sl_) {
            uint8_t b[11] = {c.fx, c.amt, c.tone, c.lvl, c.len, c.mode, c.decay, (uint8_t)c.pitch, c.filt, c.cut, c.res};
            out.insert(out.end(), b, b + 11);
        }
        for (int k = 0; k < 32; ++k) out.push_back((uint8_t)getInt(pPadFx[k]));
        auto u32 = [&](uint32_t v) { for (int i = 0; i < 4; ++i) out.push_back((uint8_t)(v >> (8 * i))); };
        std::lock_guard<std::mutex> g(mx_);
        out.push_back('U');                       // the files in the player's places (loaded again with the project)
        out.push_back('P');
        out.push_back(1u);
        for (int b = 0; b < 2; ++b)
            for (int k = 0; k < kUserSlots; ++k) {
                bool ready = b ? smpReady_[k].load() : brkReady_[k].load();
                std::string p = ready ? (b ? smpPath_[k] : slotPath_[k]) : std::string();
                if (p.size() > 1000) p.clear();
                out.push_back((uint8_t)(p.size() >> 8));
                out.push_back((uint8_t)p.size());
                out.insert(out.end(), p.begin(), p.end());
            }
        out.push_back('M');                       // the player's own cuts (MANUAL), each loop's
        out.push_back('C');
        out.push_back(1u);
        size_t at = out.size();
        out.push_back(0u);
        int cnt = 0;
        for (int i = 0; i < (int)breaks_.size() && cnt < 255; ++i) {
            const Break& B = breaks_[(size_t)i];
            bool user = i >= nBank_;
            if (!B.hasMan || (user && !brkReady_[i - nBank_].load())) continue;
            uint32_t n = std::min(B.man.nslices, (uint32_t)BRK_MAX_SLICES);
            out.push_back(user ? 1u : 0u);
            out.push_back((uint8_t)(user ? i - nBank_ : i));
            u32(B.b.len);
            out.push_back((uint8_t)n);
            for (uint32_t k = 0; k <= n; ++k) u32(B.man.slice[k]);
            ++cnt;
        }
        out[at] = (uint8_t)cnt;
        out.push_back('B');                       // the SAMPLE page's folder
        out.push_back('R');
        std::string d = cwd_.size() <= 1000 ? cwd_ : std::string();
        out.push_back((uint8_t)(d.size() >> 8));
        out.push_back((uint8_t)d.size());
        out.insert(out.end(), d.begin(), d.end());
    }
    // (the MPC's thread: read into staged_, then taken in by the audio thread at its next block, as the SDK asks)
    void loadExtraState(const uint8_t* d, size_t n) override
    {
        Staged& S = staged_;
        S.ready.store(false);
        S.lane = S.ord = S.sl = false;
        S.nman = 0;
        if (n >= sizeof undo_ + 1u) {
            std::memcpy(S.undo, d, sizeof undo_);
            S.undoOk = d[sizeof undo_] != 0u;
            S.lane = true;
        }
        size_t at = sizeof undo_ + 1u;
        if (n >= at + kOrdSteps + 1u) {
            std::memcpy(S.ordUndo, d + at, kOrdSteps);
            S.ordUndoOk = d[at + kOrdSteps] != 0u;
            S.ord = true;
        }
        at += kOrdSteps + 1u;
        size_t per = n > at + 2u && d[at + 2u] >= 2u ? 11u : 8u;
        if (n >= at + 3u + 32u * (per + 1u) && d[at] == 'S' && d[at + 1u] == 'L' && d[at + 2u] >= 1u) {
            const uint8_t* q = d + at + 3u;
            for (int k = 0; k < 32; ++k, q += per) {
                SliceSet& c = S.sls[k];
                c.fx = (uint8_t)clampi(q[0], 0, BRK_SLX - 1);
                c.amt = (uint8_t)clampi(q[1], 0, 100);
                c.tone = (uint8_t)clampi(q[2], 0, 100);
                c.lvl = (uint8_t)clampi(q[3], 0, 100);
                c.len = (uint8_t)clampi(q[4], 0, (int)BRK_KEY_LENS_ALL - 1);
                c.mode = (uint8_t)clampi(q[5], 0, BRK_KEY_MODES - 1);
                c.decay = (uint8_t)clampi(q[6], 0, 15);
                c.pitch = (int8_t)clampi((int8_t)q[7], -12, 12);
                SliceSet z;
                c.filt = per >= 11u ? (uint8_t)clampi(q[8], 0, BRK_SLF - 1) : z.filt;
                c.cut = per >= 11u ? (uint8_t)clampi(q[9], 0, 100) : z.cut;
                c.res = per >= 11u ? (uint8_t)clampi(q[10], 0, 100) : z.res;
            }
            for (int k = 0; k < 32; ++k) S.padfx[k] = (uint8_t)clampi(q[k], 0, kPadFxCustom);
            S.sl = true;
            size_t u = at + 3u + 32u * per + 32u;
            if (n >= u + 3u && d[u] == 'U' && d[u + 1u] == 'P') {   // the player's places as saved: their files again
                u += 3u;
                std::lock_guard<std::mutex> g(mx_);
                for (int b = 0; b < 2; ++b)
                    for (int k = 0; k < kUserSlots && u + 2u <= n; ++k) {
                        size_t len = (size_t)d[u] << 8 | d[u + 1u];
                        u += 2u;
                        if (u + len > n) { u = n; break; }
                        std::string p((const char*)d + u, len);
                        u += len;
                        if (p.empty() || p == (b ? smpPath_[k] : slotPath_[k])) continue;
                        (b ? pendSmp_ : pendBrk_).push_back({k, p});
                    }
            }
            if (n >= u + 4u && d[u] == 'M' && d[u + 1u] == 'C') {   // the player's own cuts
                int cnt = d[u + 3u];
                u += 4u;
                auto r32 = [&](size_t i) { return (uint32_t)d[i] | (uint32_t)d[i + 1] << 8 | (uint32_t)d[i + 2] << 16 | (uint32_t)d[i + 3] << 24; };
                for (int i = 0; i < cnt && u + 7u <= n && S.nman < kStagedMan; ++i) {
                    Staged::Man& m = S.man[S.nman];
                    m.user = d[u] != 0u;
                    m.idx = d[u + 1u];
                    m.len = r32(u + 2u);
                    m.n = d[u + 6u];
                    u += 7u;
                    if (m.n < 1u || m.n > BRK_MAX_SLICES || u + 4u * (m.n + 1u) > n) { u = n; break; }
                    for (uint32_t k = 0; k <= m.n; ++k) m.cut[k] = r32(u + 4u * k);
                    u += 4u * (m.n + 1u);
                    ++S.nman;
                }
            }
            if (n >= u + 4u && d[u] == 'B' && d[u + 1u] == 'R') {   // the SAMPLE page's folder
                size_t len = (size_t)d[u + 2u] << 8 | d[u + 3u];
                if (u + 4u + len <= n) {
                    std::lock_guard<std::mutex> g(mx_);
                    pendDir_ = std::string((const char*)d + u + 4u, len);
                    pendDirOn_ = true;
                }
            }
        }
        S.ready.store(true, std::memory_order_release);
    }
    void applyStaged()                            // (audio thread)
    {
        Staged& S = staged_;
        cutHistClear();                           // (another project: the chop editor's steps let go)
        if (S.lane) {
            std::memcpy(undo_, S.undo, sizeof undo_);
            undoOk_ = S.undoOk;
        }
        if (S.ord) {
            std::memcpy(ordUndo_, S.ordUndo, kOrdSteps);
            ordUndoOk_ = S.ordUndoOk;
        }
        if (S.sl) {
            for (int k = 0; k < 32; ++k) sl_[k] = S.sls[k];
            bool was = syncing_;
            syncing_ = true;                      // (the presets' names as saved, their settings not loaded again)
            for (int k = 0; k < 32; ++k) set(pPadFx[k], (float)S.padfx[k]);
            syncing_ = was;
            repShowAll();
        }
        for (int i = 0; i < S.nman; ++i) {
            const Staged::Man& m = S.man[i];
            if (m.user) {
                if (m.idx < kUserSlots) {
                    ManPend& p = manPend_[m.idx];
                    p.on = true;
                    p.len = m.len;
                    p.n = m.n;
                    std::memcpy(p.cut, m.cut, sizeof p.cut);
                }
            } else if (m.idx < nBank_ && breaks_[(size_t)m.idx].b.len == m.len) {
                setMan(breaks_[(size_t)m.idx], m.n, m.cut);
            }
        }
        curBreak_ = -1;                           // (the loop and its cut taken anew)
        hearReq_.store(0);
        waveDirty_ = zoomDirty_ = true;
        edView_ = false;
        syncProxies();
        dirty_.store(true);
    }

    // ------------------------------------------------------------------ the bank --
    void loadBank()
    {
        std::vector<uint8_t> f;
        if (!mpc::readFile(mpc::contentPath("breaks.bank"), f) || f.size() < sizeof(bank_header_t)) return;
        bank_header_t h;
        std::memcpy(&h, f.data(), sizeof h);
        if (h.magic != BANK_MAGIC || h.nslots == 0u || sizeof h + (size_t)h.nslots * sizeof(bank_slot_t) > f.size()) return;
        for (uint32_t i = 0; i < h.nslots && i < 64u; ++i) {
            bank_slot_t s;
            std::memcpy(&s, f.data() + sizeof h + i * sizeof(bank_slot_t), sizeof s);
            bool pcm16 = (s.rsv & 1u) != 0u;
            if (!pcm16 || !s.len || !s.nslices || s.nslices > BANK_SLICES || s.slice[s.nslices] != s.len ||
                (size_t)s.data_off + (size_t)s.len * 2u > f.size())
                continue;                         // (only the VST's 16-bit banks: prep_breaks.py --pcm16)
            Break b;
            b.pcm.resize(s.len);
            std::memcpy(b.pcm.data(), f.data() + s.data_off, (size_t)s.len * 2u);
            b.b.len = s.len;
            b.b.rate = s.rate;
            b.b.bpm_x100 = s.bpm_x100;
            b.b.bars = s.bars;
            b.b.nslices = s.nslices;
            for (uint32_t k = 0; k <= s.nslices; ++k) b.b.slice[k] = s.slice[k];
            b.b.split = 0u;
            std::memcpy(b.b.name, s.name, 12);
            b.b.name[12] = '\0';
            for (int k = 11; k >= 0 && (b.b.name[k] == ' ' || b.b.name[k] == '\0'); --k) b.b.name[k] = '\0';
            breaks_.push_back(std::move(b));
        }
        nBank_ = (int)breaks_.size();
    }

    // The player's breaks (after the bank's, in breaks_) and one-shots, from the folders userWavs() names.
    void loadUser()
    {
        for (Break& b : breaks_) finishBreak(b);          // the bank's
        breaks_.resize((size_t)nBank_ + kUserSlots);       // (never resized again: the engine points into them)
        smps_.resize(kUserSlots);
        int k = 0;
        for (const std::string& f : userWavs("Breaks")) {
            if (k >= kUserSlots) break;
            if (!buildUserBreak(f, breaks_[(size_t)(nBank_ + k)])) continue;
            slotPath_[k] = f;
            brkReady_[k].store(true);
            ++k;
        }
        k = 0;
        for (const std::string& f : userWavs("Samples")) {
            if (k >= kUserSlots) break;
            if (!buildUserSample(f, smps_[(size_t)k])) continue;
            smpPath_[k] = f;
            smpReady_[k].store(true);
            ++k;
        }
    }

    void captureKickPresets()
    {
        for (int i = 0; i < (int)KICK_PRESETS_ON; ++i) {
            kick_t k;
            kick_defaults(&k);
            kick_preset(&k, KICK_PRESET_ORD[i]);
            kickPresets_.push_back(k);
        }
    }

    // ------------------------------------------------------------------ settings -> engine (audio thread) --
    float g01(int i) const { return get(i) * 0.01f; }

    void applyAll()
    {
        int ub = getInt(pUserBrk);            // a break of the player's, when picked, over the bank's
        int want = nBank_ ? clampi(getInt(pBreak), 0, nBank_ - 1) : -1;
        if (ub >= 1 && ub <= kUserSlots) {        // a place of the player's, once loaded (the worker never fills the one
            brkCur_.store(ub - 1);                // in use: in use first, then ready, as the worker does the other way)
            if (brkReady_[ub - 1].load()) want = nBank_ + ub - 1;
        }
        brkCur_.store(want >= nBank_ ? want - nBank_ : -1);
        int mode = clampi(getInt(pChopMode), 0, kChopModes - 1), sens = clampi(getInt(pChopSens), 0, 100);
        int cut = clampi(getInt(pChops), 0, kChops - 1) | mode << 8;
        bool recut = false;
        if (want >= nBank_ && want - nBank_ < kUserSlots) applyPendingMan(want - nBank_);
        if (want >= 0) {
            Break& B = breaks_[(size_t)want];
            if (B.transSens != sens) {           // (CHOP SENS turned: the TRANSIENT cuts again)
                for (int c = 0; c < kChops; ++c) cutsFromHits(B, CHOP_N[c], sens, B.var[CM_TRANS][c]);
                B.transSens = sens;
                recut = mode == CM_TRANS || (mode == CM_MANUAL && !B.hasMan);
            }
            if (mode == CM_MANUAL && !B.hasMan) {   // (MANUAL picked, nothing edited yet: the cut shown, to edit)
                B.man = want == curBreak_ ? cutOf(B, curCut_) : B.var[CM_TRANS][0];
                B.hasMan = true;
                recut = true;
            }
        }
        if (want >= 0 && (want != curBreak_ || cut != curCut_ || recut)) {
            if (want != curBreak_) cutHistClear();
            const brk_break_t* v = &cutOf(breaks_[(size_t)want], cut);
            edView_ = false;                      // (the chop editor's view fitted again)
            if (curBreak_ < 0 || !playing_) brk_set_break(v);
            else brk_swap_break(v);              // (playing: at the next step)
            curBreak_ = want;
            curCut_ = cut;
            showCut_.store(cut);
            showBrk_.store(want);
            waveDirty_ = true;
        }
        pushOrder();
        for (int k = 0; k < 32; ++k) {           // each slice's own effect, whenever it plays, and how its pad plays it
            const SliceSet c = sl_[k];
            brk_slicefx_t f;
            brk_slicefx_defaults(&f);
            f.type = c.fx < BRK_SLX ? c.fx : (uint8_t)SLX_OFF;
            f.amount = c.amt;
            f.tone = c.tone;
            f.level = c.lvl;
            brk_slicefx((uint32_t)k, &f);
            brk_keyset_t ks;
            brk_keyset_defaults(&ks);
            ks.len = (uint8_t)clampi(c.len, 0, (int)BRK_KEY_LENS_ALL - 1);
            ks.pitch = c.pitch;
            ks.mode = (uint8_t)clampi(c.mode, 0, BRK_KEY_MODES - 1);
            ks.start = (uint8_t)(clampi(c.decay, 0, 15) << 4);
            brk_keyset((uint32_t)k, &ks);
            brk_slicefilt_t sf{};
            sf.type = c.filt < BRK_SLF ? c.filt : (uint8_t)SLF_OFF;
            sf.cutoff = (uint8_t)clampi(c.cut, 0, 100);
            sf.res = (uint8_t)clampi(c.res, 0, 100);
            brk_slicefilt((uint32_t)k, &sf);
        }
        if (getInt(pEdit) > (int)sliceCount()) set(pEdit, 0.0f);   // (fewer slices: the one edited gone)
        sound_ = clampi(getInt(pSound), 0, 2);
        brk_pitch((float)getInt(pPitch));
        brk_pitch_mode(getInt(pPMode) == 0, 30.0f);
        brk_half_master(1);
        brk_vinyl(1);
        brk_gate(g01(pGate));
        brk_swing(g01(pSwing));
        brk_snap(SNAP_SL[clampi(getInt(pSnap), 0, 6)]);
        brk_half_time(getBool(pHalf) ? 1 : 0);
        brk_gen_t g;
        g.complexity = g01(pCplx);
        g.anchor = g01(pAnchor);
        g.roll = g01(pRoll);
        g.fill = g01(pFill);
        g.phrase_bars = PHRASE_N[clampi(getInt(pPhrase), 0, 4)];
        brk_gen(&g);
        brk_chaos((uint32_t)getInt(pChAmt) | MATH_N[clampi(getInt(pChMath), 0, 5)] << 8 |
                  (uint32_t)getInt(pChRolls) << 16 | (uint32_t)getInt(pChSeed) << 24);
        brk_padset_t pd;
        brk_padset_defaults(&pd);
        for (int i = 0; i < 3; ++i) pd.roll_div[i] = (uint8_t)clampi(getInt(pRollDiv[i]), 0, (int)BRK_ROLL_DIVS - 1);
        pd.roll_level = (uint8_t)getInt(pRollLvl);
        pd.roll_decay = g01(pRollDecay);
        pd.rev_speed = get(pRevSpeed);
        pd.frz_len = (uint8_t)clampi(getInt(pFrzLen), 0, 3);
        pd.frz_pitch = (float)getInt(pFrzPitch);
        pd.half_speed = get(pHalfSpeed);
        pd.stop_beats = get(pStopBeats);
        pd.spin_steps = get(pSpinSteps);
        pd.gate_div = (uint8_t)clampi(getInt(pGateDiv), 0, (int)BRK_GATE_DIVS - 1);
        pd.gate_len = g01(pGateLen);
        pd.rnd_amount = g01(pRndAmt);
        pd.rnd_pitch = (float)getInt(pRndPitch);
        brk_padset(&pd);
        brk_fx_t fx;
        brk_fx_defaults(&fx);
        for (int k = 0; k < (int)BRK_FX_SLOTS; ++k) {
            int t = clampi(getInt(pFxType[k]), 0, BRK_NFXT - 1);
            fx.slot[k].type = (uint8_t)t;
            fx.slot[k].on = (uint8_t)(getBool(pFxOn[k]) && t != FXT_EMPTY);
            fx.slot[k].p[0] = get(pFxA[k]);
            fx.slot[k].p[1] = get(pFxB[k]);
            fx.slot[k].p[2] = get(pFxC[k]);
            fx.slot[k].mix = g01(pFxMix[k]);
            if (t != fxxType_[k]) {               // (the slot's extras: its effect's own, when it changes)
                brk_fxx_t x;
                brk_fxx_defaults(&x, t);
                brk_fx_set_fxx((uint32_t)k, &x);
                fxxType_[k] = t;
            }
        }
        fx.wet = g01(pFxWet);
        fx.dj = g01(pDJ);
        fx.dub_div = (uint8_t)clampi(getInt(pDubDiv), 0, (int)BRK_DUB_DIVS - 1);
        fx.dub_fb = g01(pDubFb);
        fx.dub_tone = g01(pDubTone);
        fx.dub_mix = g01(pDubMix);
        fx.flt_res = g01(pFltRes);
        fx.flt_speed = g01(pFltSpeed);
        brk_fx_set(&fx);
        // the kick: its preset, the knobs over it
        kick_t k = kickPresets_[(size_t)clampi(getInt(pKickPre), 0, (int)KICK_PRESETS_ON - 1)];
        k.volume = g01(pKickVol);
        k.intensity = g01(pKickInt);
        KICK_TERROR(&k) = (uint8_t)getInt(pKickTerror);
        KICK_TERROR2(&k) = (uint8_t)getInt(pKickTerror2);
        k.l[KL_SUB].level = g01(pSubLvl);
        k.l[KL_SUB].pitch = g01(pSubPitch);
        k.l[KL_SUB].decay = g01(pSubDecay);
        k.l[KL_SUB].tone = g01(pSubTone);
        k.l[KL_PUNCH].level = g01(pPunchLvl);
        k.l[KL_PUNCH].pitch = g01(pPunchPitch);
        k.l[KL_PUNCH].decay = g01(pPunchDecay);
        k.l[KL_GRIT].level = g01(pGritLvl);
        k.l[KL_CLICK].level = g01(pClickLvl);
        kick_set(&k);
        perc_t pc;
        perc_defaults(&pc);
        for (int d = 0; d < 3; ++d) {
            perc_preset(&pc.v[d], (uint32_t)d, (uint32_t)clampi(getInt(pPercPre[d]), 0, (int)PERC_PRESETS - 1));
            pc.v[d].level = g01(pPercLvl[d]);
            pc.v[d].tune = g01(pPercTune[d]);
            pc.v[d].decay = g01(pPercDecay[d]);
            pc.v[d].tone = g01(pPercTone[d]);
        }
        pc.volume = g01(pPercVol);
        for (int d = 0; d < 3; ++d) {             // a drum's one-shot of the player's: played instead of the synthesis
            int s = getInt(pPercSmp[d]);
            s = s >= 1 && s <= kUserSlots ? s : 0;
            if (s) {                               // (as the break's: in use, then ready)
                smpCur_[d].store(s - 1);
                if (!smpReady_[s - 1].load()) s = 0;
            }
            smpCur_[d].store(s - 1);
            if (s && smpGen_[s - 1] != smpGenSeen_[d]) smpSeen_[d] = -1;   // (the place loaded anew: the new one)
            if (s != smpSeen_[d]) {
                uint8_t x[PX_N] = {0};
                if (s) {
                    const UserSample& u = smps_[(size_t)(s - 1)];
                    smpGenSeen_[d] = smpGen_[s - 1];
                    perc_set_sample((uint32_t)d, u.adpcm.data(), u.len, u.rate);
                    x[PX_RSV] = PX_SAMPLE;
                } else {
                    perc_set_sample((uint32_t)d, nullptr, 0u, 0u);
                }
                perc_set_x((uint32_t)d, x);
                smpSeen_[d] = s;
            }
        }
        for (int d = 0; d < 3; ++d)
            if (smpSeen_[d] > 0) {                // a sample: its own pitch (+-12 semitones) and fade
                pc.v[d].tune = 0.5f + (float)getInt(pSmpTune[d]) * (1.0f / 24.0f);
                pc.v[d].decay = g01(pSmpFade[d]);
            }
        perc_set(&pc);
        for (int d = 0; d < 4; ++d) {
            uint32_t m = 0u;
            for (int s = 0; s < 16; ++s) m |= (uint32_t)getBool(pSeq[d][s]) << s;
            seq_[d] = (uint16_t)m;
        }
        pushLane();
    }

    void pushLane()
    {
        for (int s = 0; s < kLaneSteps; ++s) {
            lane_[s] = (uint8_t)clampi(getInt(pLaneFx[s]), 0, KGC_N - 1);   // (amount bits 0: the live amount)
            cnd_[s] = (uint8_t)(clampi(getInt(pLaneCond[s]), 0, KGQ_N - 1) | clampi(getInt(pLaneChance[s]), 0, 15) << 4);
        }
        int bank = clampi(getInt(pBank), 0, (int)KGC_BANKS - 1);
        uint32_t live = 0u;
        for (int i = 0; i < 16; ++i)
            if (held_ >> i & 1u) live = (uint32_t)(bank * 16 + i + 1);   // (the highest held wins, as the keys)
        if (lastHeld_ >= 0 && (held_ >> lastHeld_ & 1u)) live = (uint32_t)(bank * 16 + lastHeld_ + 1);
        live |= (uint32_t)getInt(pKgAmt) << 8;
        brk_kg(live, lane_, getBool(pLaneOn) ? (uint32_t)kLaneSteps : 0u);
        brk_kg_cond(cnd_, (uint32_t)getInt(pDensity));
    }

    void laneCommand(int c)
    {
        uint8_t now[48];
        for (int s = 0; s < kLaneSteps; ++s) {
            now[s] = (uint8_t)getInt(pLaneFx[s]);
            now[16 + s] = (uint8_t)getInt(pLaneCond[s]);
            now[32 + s] = (uint8_t)getInt(pLaneChance[s]);
        }
        if (c == 2 && !undoOk_) return;
        uint8_t next[48];
        if (c == 1) std::memset(next, 0, sizeof next);
        else if (c == 2) std::memcpy(next, undo_, sizeof next);
        else {                                    // RANDOM: a few of the bank's effects on the lane
            int bank = clampi(getInt(pBank), 0, (int)KGC_BANKS - 1);
            std::memset(next, 0, sizeof next);
            for (int s = 0; s < kLaneSteps; ++s) {
                rnd_ = rnd_ * 1664525u + 1013904223u;
                if ((rnd_ >> 24) % 3u == 0u) {
                    next[s] = (uint8_t)(bank * 16 + 1 + (int)((rnd_ >> 8) % 16u));
                    next[16 + s] = (uint8_t)((rnd_ >> 4) % 4u == 0u ? KGQ_1_2 : KGQ_ALWAYS);
                }
            }
        }
        std::memcpy(undo_, now, sizeof undo_);
        undoOk_ = true;
        for (int s = 0; s < kLaneSteps; ++s) {
            set(pLaneFx[s], next[s]);
            set(pLaneCond[s], next[16 + s]);
            set(pLaneChance[s], next[32 + s]);
        }
    }

    // ------------------------------------------------------------------ the order --
    // Ord n: 0 "--" (the loop's own slice there), 1 REST, 2..33 slice 1..32, 34..65 slice 1..32 reversed. Order Off:
    // the loop as it is (the order kept).
    void pushOrder()
    {
        bool on = getBool(pOrdOn);
        uint32_t ns = curBreak_ >= 0 ? cutOf(breaks_[(size_t)curBreak_], curCut_).nslices : 1u;
        for (uint32_t i = 0; i < BRK_MAX_STEPS; ++i) {
            int v = on ? getInt(pOrd[i % kOrdSteps]) : 0;
            brk_step_t st;
            st.slice = -1;
            st.on = 1u;
            st.pitch = 0;
            st.flags = 0u;
            st.ratchet = 1u;
            st.prob = 100u;
            st.rsv[0] = st.rsv[1] = 0u;
            if (v == 1) st.on = 0u;
            else if (v >= 2) {
                int k = (v - 2) % 32;
                st.slice = (int8_t)((uint32_t)k % (ns ? ns : 1u));
                if (v >= 34) st.flags = STEP_REVERSE;
            }
            brk_step_set(i, &st);
        }
    }

    void ordSnapshot()
    {
        for (int i = 0; i < kOrdSteps; ++i) ordUndo_[i] = (uint8_t)getInt(pOrd[i]);
        ordUndoOk_ = true;
    }

    void orderCommand(int c)
    {
        if (c == 2) {                            // UNDO: the order before the last take, clear or random (and back)
            if (!ordUndoOk_) return;
            uint8_t now[kOrdSteps];
            for (int i = 0; i < kOrdSteps; ++i) now[i] = (uint8_t)getInt(pOrd[i]);
            for (int i = 0; i < kOrdSteps; ++i) set(pOrd[i], ordUndo_[i]);
            std::memcpy(ordUndo_, now, sizeof now);
            return;
        }
        ordSnapshot();
        uint32_t ns = curBreak_ >= 0 ? cutOf(breaks_[(size_t)curBreak_], curCut_).nslices : 16u;
        for (int i = 0; i < kOrdSteps; ++i) {
            int v = 0;
            if (c == 3) {                        // RANDOM: shuffled slices, some backwards, a few rests, some as the loop
                rnd_ = rnd_ * 1664525u + 1013904223u;
                uint32_t d = (rnd_ >> 8) % 100u, k = (rnd_ >> 20) % (ns ? ns : 1u);
                v = d < 55u ? 2 + (int)k : d < 70u ? 34 + (int)k : d < 80u ? 1 : 0;
            }
            set(pOrd[i], (float)v);
        }
        set(pOrdOn, 1.0f);
    }

    // CHOP REC: a slice pad pressed while the loop plays goes into the order, at the step it will sound on
    void recordOrder(int slice)
    {
        int mode = getInt(pChopRec);
        if (mode == 0 || !playing_ || curBreak_ < 0 || (mode == 1 && !recNow_)) return;
        brk_status_t st;
        brk_status(&st);
        if (st.step < 0) return;
        uint32_t steps = cutOf(breaks_[(size_t)curBreak_], curCut_).bars * BRK_STEPS_PER_BAR;
        uint32_t at = (uint32_t)st.step + (st.phase >= 0.5f ? 1u : 0u);
        at = (at % (steps ? steps : 16u)) % (uint32_t)kOrdSteps;
        if (!ordTake_) {                         // a take begins: the order before it, for Ord Undo
            ordSnapshot();
            ordTake_ = true;
        }
        set(pOrd[at], (float)(2 + slice));
        set(pOrdOn, 1.0f);
    }

    // ------------------------------------------------------------------ the display --
    // Every 30 ms: the playhead, the slice sounding and the pad held, the steps; the wave when the loop, the slice playing
    // or the slice edited changes. Only what changed is written, and each is told to the MPC (its screen follows the
    // values it is told of; these are never automated: not automatable).
    void show(int slot, int p, int v, int max)
    {
        if (shown_[slot] == v) return;
        shown_[slot] = v;
        setNormalised(p, (float)v / (float)max);
        notify(p);
    }
    // the chop editor's wave: the view's 96 columns (the slice edited amber, the one playing lit, a cut a line), its markers,
    // its playhead
    void showZoom(const brk_status_t& st, int playSl, int ed)
    {
        const Break& B = breaks_[(size_t)curBreak_];
        const brk_break_t& v = cutOf(B, curCut_);
        if (!edView_) fitView();
        const int z0 = kWaveCols + 16 + 2 * kRows;   // (the display's slots for it)
        uint32_t A = viewA_, Z = std::max(viewZ_, viewA_ + 1u), W = Z - A;
        if (zoomDirty_ || playSl != zoomShownPlay_ || ed != zoomShownEd_) {
            zoomDirty_ = false;
            zoomShownPlay_ = playSl;
            zoomShownEd_ = ed;
            int top = 1;
            for (uint16_t p : B.peaks) top = std::max(top, (int)p);
            for (int c = 0; c < kZoomCols; ++c) {
                uint32_t a = A + (uint32_t)((uint64_t)W * (uint32_t)c / kZoomCols),
                         z = std::max(a + 1u, A + (uint32_t)((uint64_t)W * (uint32_t)(c + 1) / kZoomCols));
                int pk = 0;
                if (z - a < 4u * kPeakHop) {
                    for (uint32_t i = a; i < z && i < B.pcm.size(); ++i) pk = std::max(pk, std::abs((int)B.pcm[i]));
                } else {
                    for (uint32_t i = a / kPeakHop; i <= (z - 1u) / kPeakHop && i < B.peaks.size(); ++i) pk = std::max(pk, (int)B.peaks[i]);
                }
                int lv = (int)std::lround(std::sqrt(std::min(1.0, (double)pk / top)) * (kZoomLv - 1));
                int k = sliceAt(v, a + (z - a) / 2u), stt = k >= 0 && k == ed ? 1 : k >= 0 && k == playSl ? 2 : 0;
                bool cut = false;
                for (uint32_t j = 0; j <= v.nslices && !cut; ++j) cut = v.slice[j] >= a && v.slice[j] < z;
                show(z0 + c, pZw[c], ((cut ? 3 : 0) + stt) * kZoomLv + lv, kZoomFrames - 1);
            }
        }
        auto col = [&](uint32_t at, bool end) {
            if (at < A || at > Z || (!end && at == Z)) return kZoomCols;
            return std::min(kZoomCols - 1, (int)((uint64_t)(at - A) * kZoomCols / W));
        };
        bool has = ed >= 0 && ed < (int)v.nslices;
        show(kShown - 8, pZStart, has ? col(v.slice[ed], false) : kZoomCols, kZoomCols);
        show(kShown - 7, pZEnd, has ? col(v.slice[ed + 1], true) : kZoomCols, kZoomCols);
        int zp = kZoomCols;
        if (curBreak_ >= 0 && (st.playing || st.key >= 0) && st.pos >= 0.0f) zp = col((uint32_t)st.pos, false);
        show(kShown - 6, pZPos, zp, kZoomCols);
        // the knobs' and the info's texts: their values change whenever their texts do
        int s0 = has ? (int)v.slice[ed] : -1, e0 = has ? (int)v.slice[ed + 1] : -1;
        edRate_.store((int)(v.rate ? v.rate : 44100u));
        edN_.store((int)v.nslices);
        edMode_.store(curCut_ >> 8 & 3);
        edSl_.store(has ? ed : -1);
        if (s0 != edS_.load() || e0 != edE_.load()) {
            edS_.store(s0);
            edE_.store(e0);
            notify(pCutStart);
            notify(pCutEnd);
        }
        {                                          // CAPTURE: 1..299 recording (its bar), 300 armed, 400 saving, 500+
            int cs = capState_.load(), bars = 1 << clampi(capBars_.load(), 0, 2);
            uint32_t bf = std::max(1u, capTotal_.load() / (uint32_t)bars);
            show(kShown - 3, pCapInfo, cs == 2 ? (int)std::min<uint32_t>(capPos_.load() / bf + 1u, 299u) : cs == 1 ? 300
                                       : cs == 3 ? 400 : 500 + capDone_.load() % 9, 999);
        }
        show(kShown - 4, pRecInfo, recState_.load() ? (int)(recFrames_.load() / 4410u % 989u) + 1 :
                                   990 + recDone_.load() % 9, 999);
        show(kShown - 5, pCutInfo, (int)((uint32_t)(cutGen_.load() * 7 + (has ? ed : 40) * 13 + (curCut_ >> 8) * 3 + v.nslices) % 998u) + 1, 999);
    }
    // the MIX page's meters: the peak since the last time, falling back 1.4 dB a frame (about 47 dB a second)
    void showMeters()
    {
        auto step = [](float pk) {
            if (pk < 0.004f) return 0;                       // (below -48 dBFS: nothing lit)
            float db = 20.0f * std::log10(pk);
            return clampi((int)std::lround((db + 48.0f) * 0.5f), 1, kMeterLv - 1);
        };
        mL_ = std::max(pkL_, mL_ * 0.85f);
        mR_ = std::max(pkR_, mR_ * 0.85f);
        float gr = grMin_ < 1.0f ? -20.0f * std::log10(std::max(grMin_, 1e-3f)) : 0.0f;
        mGr_ = std::max(gr, mGr_ - 0.6f);
        pkL_ = pkR_ = 0.0f;
        grMin_ = 1.0f;
        show(kShown - 11, pMeterL, step(mL_), kMeterLv - 1);
        show(kShown - 10, pMeterR, step(mR_), kMeterLv - 1);
        show(kShown - 9, pMeterGr, clampi((int)std::lround(mGr_ * 2.0f), 0, kMeterLv - 1), kMeterLv - 1);
    }
    void showDisplay(const brk_status_t& st)
    {
        bool live = curBreak_ >= 0 && (st.playing || st.key >= 0);
        int playSl = live && st.slice >= 0 ? st.slice : -1, ed = editIdx();
        if (curBreak_ >= 0 && (waveDirty_ || ed != waveShownEd_ || playSl != waveShownPlay_)) {
            bool full = waveDirty_;
            waveDirty_ = false;
            waveShownEd_ = ed;
            waveShownPlay_ = playSl;
            const Break& b = breaks_[(size_t)curBreak_];
            const brk_break_t& v = cutOf(b, curCut_);
            for (int c = 0; c < kWaveCols; ++c) {
                uint32_t a = (uint32_t)((uint64_t)v.len * (uint32_t)c / kWaveCols),
                         z = (uint32_t)((uint64_t)v.len * (uint32_t)(c + 1) / kWaveCols);
                int k = sliceAt(v, a + (z - a) / 2u);
                waveSlice_[c] = (uint8_t)(k < 0 ? 255 : k);   // (a touch on the column: this slice)
                bool cut = false;                  // (a cut in the column: a line drawn on it)
                for (uint32_t j = 0; j <= v.nslices && !cut; ++j)
                    cut = v.slice[j] >= a && v.slice[j] < z && !(j == 0u && v.slice[j] == 0u) && v.slice[j] < v.len;
                int lv = (int)std::lround(std::sqrt(b.wave[c]) * (kWaveLv - 1));   // (heard rather than measured)
                int col = k >= 0 && k == playSl ? kWaveHues : k >= 0 && k == ed ? kWaveHues + 1 : b.hue[c];
                show(c, pWave[c], ((cut ? kWaveColours : 0) + col) * kWaveLv + lv, 2 * kWaveColours * kWaveLv - 1);
            }
            show(kWaveCols + 4, pSlCount, (int)v.nslices, 32);
            if (full) {
                setNormalised(pInfo, getNormalised(pInfo) > 0.5f ? 0.0f : 1.0f);   // (its text anew)
                notify(pInfo);
            }
        }
        int pos = kWaveCols, step = 0, bar = 0;
        if (live) {
            const brk_break_t& v = cutOf(breaks_[(size_t)curBreak_], curCut_);
            float p = st.pos;
            if (p >= 0.0f && v.len) pos = std::min(kWaveCols - 1, (int)(p / (float)v.len * kWaveCols));
            if (st.playing && st.step >= 0) {
                step = st.step % kOrdSteps + 1;
                bar = (st.bar16 < 0 ? 0 : st.bar16) + 1;
            }
        }
        show(kWaveCols, pPlayPos, pos, kWaveCols);
        if (curBreak_ >= 0) showZoom(st, playSl, ed);
        showMeters();
        show(kWaveCols + 1, pPlaySlice, playSl + 1, 32);
        show(kWaveCols + 2, pPlayStep, step, kOrdSteps);
        show(kWaveCols + 3, pBarStep, bar, 16);
        show(kWaveCols + 5, pHeld, padLast_ + 1, 32);
        // the SAMPLE page: each value changes whenever its text does (the MPC reads a text again when told of a change)
        int gen = brGen_.load(), n = brCount_.load(), sel = brSel_.load(), pg = sel / kRows, b0 = kWaveCols + 8;
        show(b0, pBrPath, gen % 998 + 1, 999);
        show(b0 + 1, pBrInfo, msgGen_.load() % 998 + 1, 999);
        show(b0 + 2, pBrPage, (gen * 7 + pg) % 998 + 1, 999);
        show(b0 + 3, pBrHi, n ? sel % kRows + 1 : 0, kRows);
        for (int r = 0; r < kRows; ++r) {
            int at = pg * kRows + r;
            bool has = at < n && at < kBrMax;
            show(b0 + 4 + r, pBrRow[r], has ? (gen * 13 + pg * 7) % 998 + 1 : 0, 999);
            show(b0 + 4 + kRows + r, pBrKind[r], has ? brKind_[at].load() : 0, 2);
        }   // (the pad held, whether its slice has begun or waits for the grid)
    }

    // ------------------------------------------------------------------ MIDI --
    void note(int n, bool on, int vel = 100)
    {
        if (n == NOTE_GATE) {                  // D01: the loop while held (LOOP PLAY D01 GATE)
            gate_ = on;
            return;
        }
        if (n >= NOTE_GLITCH && n < NOTE_GLITCH + 16) {
            int i = n - NOTE_GLITCH;
            if (on) { held_ |= 1u << i; lastHeld_ = i; }
            else held_ &= ~(1u << i);
            laneDirty_ = true;
        } else if (n >= NOTE_SLICE_A && n < NOTE_SLICE_A + 32) {   // (B01..B16, then C01..C16)
            int k = n < NOTE_SLICE_B ? n - NOTE_SLICE_A : 16 + n - NOTE_SLICE_B;
            brk_key(k, on ? 1 : 0);
            if (on) {
                padsHeld_ |= 1u << k, padLast_ = k;
                vel_ = std::max(0.06f, std::pow((float)clampi(vel, 1, 127) / 127.0f, 1.3f));   // (MPC pads: soft to hard)
            }
            else {
                padsHeld_ &= ~(1u << k);
                if (padLast_ == k) padLast_ = padsHeld_ ? 31 - __builtin_clz(padsHeld_) : -1;
            }
            if (on) {
                recordOrder(k);
                if (k < (int)sliceCount() && getInt(pEdit) != k + 1) {   // the editor follows the pad: its settings
                    padEdit_ = true;                                      // on the Q-Links while it is held
                    set(pEdit, (float)(k + 1));
                    padEdit_ = false;
                }
            }
        } else if (n >= NOTE_PAD && n < NOTE_PAD + BRK_NPADS) {
            brk_pad(n - NOTE_PAD, on ? 1 : 0);
        } else if (n == NOTE_KILL) {
            kill_ = on;
            brk_mute(on ? 1 : 0);
        }
    }

    // ------------------------------------------------------------------ the render --
    void process(mpc::ProcessContext& ctx) override
    {
        float* outL = ctx.outputs[0];
        float* outR = ctx.numOutputs > 1 ? ctx.outputs[1] : ctx.outputs[0];
        int n = ctx.numFrames;
        t_audio = true;                        // (this thread's: the pages' logic runs here)
        justLoaded_.store(false);
        if (owner_ && engineReady_ && !breaks_.empty()) {
            pqDrain();                         // the changes from the MPC's screen, in their order
            if (staged_.ready.exchange(false, std::memory_order_acq_rel)) {
                applyStaged();
                justLoaded_.store(true);       // (a project's 0 on a button is no press)
            }
        }
        if (!owner_ || !engineReady_ || breaks_.empty()) {
            std::fill(outL, outL + n, 0.0f);
            std::fill(outR, outR + n, 0.0f);
            return;
        }
        int lc = laneCmd_.exchange(0, std::memory_order_acq_rel);
        if (lc && (lc & 0x100) && justLoaded_.load()) lc = 0;   // (a project's 0: no press)
        if (lc) {
            laneCommand(lc & 0xFF);
            for (int i : {pLaneClear, pLaneUndo, pLaneRnd}) selfReset(i);
        }
        int oc = ordCmd_.exchange(0, std::memory_order_acq_rel);
        if (oc && (oc & 0x100) && justLoaded_.load()) oc = 0;
        if (oc) {
            orderCommand(oc & 0xFF);
            for (int i : {pOrdRnd, pOrdUndo, pOrdClear}) selfReset(i);
        }
        int sc = slCmd_.exchange(0, std::memory_order_acq_rel);
        if (sc) {
            sliceCommand(sc);
            for (int i : {pSlHear, pSlPrev, pSlNext, pSlAll, pSlReset}) selfReset(i);
        }
        int sa = selAsk_.exchange(0);          // a folder opened: the browse knob on its first row
        if (sa > 0) {
            set(pBrSel, (float)(sa - 1));
            notify(pBrSel);
        }
        browseButtons();
        if (dirty_.exchange(false, std::memory_order_acq_rel)) applyAll();
        {                                      // the places heard now: not to be filled again for 2 s
            uint32_t now = clock_.fetch_add((uint32_t)n) + (uint32_t)n;
            int bc = brkCur_.load();
            if (bc >= 0 && bc < kUserSlots) brkUse_[bc].store(now);
            for (auto& c : smpCur_) {
                int k = c.load();
                if (k >= 0 && k < kUserSlots) smpUse_[k].store(now);
            }
        }

        // the MPC's transport: its tempo always; playing, the break follows its song position
        const mpc::Transport& t = ctx.transport;
        float bpm = t.tempoValid ? (float)t.bpm : brk_get_tempo();
        bpm = bpm < 40.0f ? 40.0f : bpm > 300.0f ? 300.0f : bpm;
        brk_tempo(bpm);
        brk_fx_tempo(bpm);
        lastBpm_.store(bpm);
        int lp = getInt(pLoopPlay);            // LOOP PLAY: the loop with the MPC, never (the pads), or while D01 is held
        bool play = t.valid && t.playing && (lp == 0 || (lp == 2 && gate_));
        recNow_ = t.valid && t.recording;
        if (play && !playing_) {
            brk_reset();
            brk_play(1);
        } else if (!play && playing_) {
            brk_play(0);
        }
        playing_ = play;
        if (!play || getInt(pChopRec) == 0 || (getInt(pChopRec) == 1 && !recNow_)) ordTake_ = false;   // (a take ends)
        float sp16 = 44100.0f * 15.0f / bpm;
        if (edHear_ > 0 && (edHear_ -= n) <= 0 && !playing_ && editIdx() >= 0)
            hearReq_.store(editIdx() + 1);       // (the chop editor, stopped: the slice heard as it is now)
        int hr = hearReq_.exchange(0, std::memory_order_acq_rel);
        if (hr >= 1 && hr <= 32) {               // a slice touched or HEAR: its pad pressed for its length
            if (hearKey_ >= 0) brk_key(hearKey_, 0);
            hearKey_ = hr - 1;
            const SliceSet c = sl_[hearKey_];
            float steps = 1.0f;                  // (its own length, in 16ths: the cuts may be anywhere)
            if (curBreak_ >= 0) {
                const brk_break_t& v = cutOf(breaks_[(size_t)curBreak_], curCut_);
                if (hearKey_ < (int)v.nslices && v.len)
                    steps = (float)(v.slice[hearKey_ + 1] - v.slice[hearKey_]) * (float)(v.bars * BRK_STEPS_PER_BAR) / (float)v.len;
            }
            float w16 = c.len >= BRK_KEY_LENS                    // (in beats: a beat at least, a few of its repeats)
                        ? std::min(16.0f, std::max(4.0f, BRK_KEY_NOTE16[std::min<int>(c.len - BRK_KEY_LENS, BRK_KEY_NOTES - 1)]))
                        : steps * std::min(4.0f, std::max(1.0f, BRK_KEY_SLICES[c.len]));
            hearLeft_ = (int)(w16 * sp16);
            brk_key(hearKey_, 1);
        } else if (hearKey_ >= 0) {
            hearLeft_ -= n;
            if (hearLeft_ <= 0) {
                brk_key(hearKey_, 0);
                hearKey_ = -1;
            }
        }
        if (play && t.ppqValid) {
            double q = t.ppqPos * 4.0;
            if (q < 0.0) q = 0.0;
            double whole = std::floor(q);
            brk_sync((uint32_t)whole, (float)((q - whole) * sp16));
        }

        int ev = 0, done = 0;
        float master = std::exp2(get(pMaster) * 0.16610f);
        while (done < n) {
            int m = std::min(kBlock, n - done);
            // the notes due by this block's start (the pads, the keys: at once; the drums: at their sample)
            uint16_t ka[16], pa[16];
            uint8_t who[16];
            uint32_t nk = 0u, np = 0u;
            while (ev < ctx.numMidiEvents && ctx.midi[ev].sampleOffset < done + m) {
                const mpc::MidiEvent& e = ctx.midi[ev++];
                int at = std::max(0, e.sampleOffset - done);
                if (e.isAllNotesOff()) {
                    held_ = 0u;
                    gate_ = false;
                    laneDirty_ = true;
                    for (int p = 0; p < BRK_NPADS; ++p) brk_pad(p, 0);
                    continue;
                }
                if (!e.isNoteOn() && !e.isNoteOff()) continue;
                bool on = e.isNoteOn();
                int nn = e.note();
                if (on && nn == NOTE_KICK && nk < 16u) ka[nk++] = (uint16_t)at;
                else if (on && nn >= NOTE_SNARE && nn <= NOTE_CLAP && np < 16u) {
                    pa[np] = (uint16_t)at;
                    who[np++] = (uint8_t)(1u << (nn - NOTE_SNARE));
                } else
                    note(nn, on, e.velocity());
            }
            if (laneDirty_) {
                laneDirty_ = false;
                pushLane();
            }
            renderBlock(outL + done, outR + done, (uint32_t)m, ka, nk, pa, who, np, master, sp16);
            done += m;
        }
        if (recState_.load(std::memory_order_acquire) == 1) recBlock(outL, outR, n);   // RESAMPLE (not HEAR's file)
        if (capState_.load(std::memory_order_acquire) == 1 || capState_.load() == 2)   // CAPTURE (nor HEAR's)
            capBlock(outL, outR, n, t.valid && t.playing && t.ppqValid, t.ppqPos, bpm);
        int pv = pvState_.load();              // HEAR on the SAMPLE page: the file as it is, over the rest
        if (pv == 2) {
            pvState_.store(0);
            pvOn_ = false;
        } else if (pv == 1) {
            if (!pvOn_) pvPos_ = 0.0;
            pvOn_ = true;
            const float* x = pv_.data();
            size_t len = pv_.size();
            double stp = pvStep_.load();
            for (int i = 0; i < n; ++i) {
                size_t a = (size_t)pvPos_;
                if (a + 1u >= len) {
                    pvState_.store(0);
                    pvOn_ = false;
                    break;
                }
                float fr = (float)(pvPos_ - (double)a), v = (x[a] + (x[a + 1u] - x[a]) * fr) * 0.8f * master;
                outL[i] += v;
                outR[i] += v;
                pvPos_ += stp;
            }
        }
    }

    void renderBlock(float* L, float* R, uint32_t m, uint16_t* ka, uint32_t nk, uint16_t* pa, uint8_t* who, uint32_t np,
                     float master, float sp16)
    {
        float mono[kBlock], echo[kBlock], verb[kBlock], kick[kBlock], perc[kBlock];
        brk_status_t st;
        brk_sends(echo, verb);
        brk_render(mono, m);
        brk_status(&st);
        {                                          // the break's level, eased (no zipper), on the break and its throws
            float want = (float)getInt(pBrkLvl) * (sound_ ? 0.01f : 0.01585f);
            if (getBool(pVel) && (st.key >= 0 || padsHeld_ || !st.playing) && hearKey_ < 0)
                want *= vel_;                      // a pad's slice: its velocity (the loop stopped: its tail too)
            for (uint32_t i = 0; i < m; ++i) {
                brkLvl_ += (want - brkLvl_) * 0.002f;
                mono[i] *= brkLvl_;
                echo[i] *= brkLvl_;
                verb[i] *= brkLvl_;
            }
        }
        recordLane(st);
        {                                          // the drums' steps: on the break's 16ths, the SEQ's bits
            uint16_t off[8];
            uint8_t idx[8];
            uint32_t ne = brk_step_events(off, idx, 8u);
            bool seqOn = getBool(pSeqOn);
            for (uint32_t k = 0; k < ne && seqOn; ++k) {
                uint32_t s = idx[k] & 15u, w = 0u;
                if ((seq_[0] >> s & 1u) && nk < 16u) ka[nk++] = off[k];
                for (int d = 1; d < 4; ++d) w |= (uint32_t)(seq_[d] >> s & 1u) << (d - 1);
                if (w && np < 16u) {
                    pa[np] = off[k];
                    who[np++] = (uint8_t)w;
                }
            }
            sortHits(ka, nullptr, nk);
            sortHits(pa, who, np);
            float kpm[16];
            for (uint32_t i = 0; i < 16u; ++i) kpm[i] = 1.0f;
            kick_speed(nullptr);
            perc_speed(nullptr);
            kick_pitches(kpm);
            kick_set_beat(sp16 * 4.0f);
            kick_render(kick, m, ka, nk);
            brk_fx_kick_eq(kick, m);
            brk_fx_kick(kick, m);
            perc_render(perc, m, pa, who, np);
            int duck = getInt(pDuck);
            if (duck) {                            // the break pushed down at each kick (app.c DUCK)
                float depth = (float)duck * 0.01f;
                float da = 1.0f / (1.0f + 0.3f * 44.1f), dr = 1.0f - 1.0f / ((float)getInt(pDuckRel) * 44.1f);
                uint32_t j = 0u;
                for (uint32_t i = 0; i < m; ++i) {
                    while (j < nk && ka[j] <= i) { duckT_ = 1.0f; ++j; }
                    duckE_ += (duckT_ - duckE_) * da;
                    duckT_ *= dr;
                    float g = 1.0f - depth * duckE_;
                    mono[i] *= g;
                    echo[i] *= g;
                    verb[i] *= g;
                }
            }
            brk_fx_drum_type((uint32_t)clampi(getInt(pDrumFltType), 0, BRK_DFTS - 1));
            brk_fx_drums_dj(kick, perc, m, g01(pDrumFlt));
            for (uint32_t i = 0; i < m; ++i) kick[i] += perc[i];
        }
        float l[kBlock], r[kBlock];
        bool chain = getInt(pDrumsChain) == 1;
        brk_fx_limit_off(sound_ == 2 ? 1u : 0u);
        brk_fx_late_limit(0u);
        brk_fx_process(mono, chain ? kick : nullptr, echo, verb, chain ? nullptr : kick, l, r, m, st.pads);
        {                                          // DESTROY's RING MOD, FUZZ and FILTER CHAOS: the ARP's sounds
            int32_t now = brk_kg_now();
            uint32_t ov = !st.playing ? 0u : now == KGD_RING ? 1u << OV_RING : now == KGD_FUZZ ? 1u << OV_DIST
                                           : now == KGD_FILTER ? 1u << OV_RADIO : 0u;
            if (ov != ovlOn_) {
                static const uint8_t AMT[16] = {70, 70, 100, 70, 100, 70, 100, 100, 100, 100, 100, 70, 100, 100, 100, 100};
                ovl_set(ov, AMT, 2u, 2u);
                ovlOn_ = ov;
            }
            float spb = sp16 * 4.0f;
            if (st.playing)
                beat_ = (float)(st.bar % 64u) * 4.0f + ((float)(st.bar16 < 0 ? 0 : st.bar16) + st.phase) * 0.25f;
            ovl_process(l, r, m, beat_, spb, 0xFFFFu);
            if (!st.playing) {
                beat_ += (float)m / spb;
                if (beat_ >= 256.0f) beat_ -= 256.0f;
            }
        }
        for (uint32_t i = 0; i < m; ++i) {        // the last guard: app.c's look-ahead limiter, then MASTER
            float a = std::fabs(l[i]) > std::fabs(r[i]) ? std::fabs(l[i]) : std::fabs(r[i]);
            if (a > limEnv_) limEnv_ = a;
            else limEnv_ += (a - limEnv_) * 0.00015f;
            float tgt = limEnv_ > 0.95f ? 0.95f / limEnv_ : 1.0f;
            limG_ += (tgt - limG_) * (tgt < limG_ ? 0.078f : 0.0003f);
            float dl = limL_[limW_], dr = limR_[limW_];
            limL_[limW_] = l[i];
            limR_[limW_] = r[i];
            limW_ = (limW_ + 1) % kLimLA;
            float ol = softLim(dl * limG_) * master, orr = softLim(dr * limG_) * master;
            L[i] = std::fabs(ol) < 1e-20f ? 0.0f : ol;   // (nothing tiny out: some hosts slow down on denormals)
            R[i] = std::fabs(orr) < 1e-20f ? 0.0f : orr;
            pkL_ = std::max(pkL_, std::fabs(L[i]));
            pkR_ = std::max(pkR_, std::fabs(R[i]));
            if (limG_ < grMin_) grMin_ = limG_;
        }
        dispAge_ += m;
        if (dispAge_ >= 1323u) {                  // (30 ms)
            dispAge_ = 0u;
            showDisplay(st);
        }
    }

    static void sortHits(uint16_t* at, uint8_t* who, uint32_t n)
    {
        for (uint32_t a = 1; a < n; ++a)
            for (uint32_t b = a; b > 0u && at[b - 1u] > at[b]; --b) {
                std::swap(at[b], at[b - 1u]);
                if (who) std::swap(who[b], who[b - 1u]);
            }
    }

    // GLITCH REC: the MPC recording and an effect held, each step it plays goes into the lane (its knob too)
    void recordLane(const brk_status_t& st)
    {
        if (!getBool(pGlitchRec) || !held_ || !st.playing || st.step < 0 || !recording_()) {
            recStep_ = -1;
            return;
        }
        if (st.step == recStep_) return;
        if (recStep_ < 0) {                       // a take begins: the lane before it, for Undo Lane
            for (int s = 0; s < kLaneSteps; ++s) {
                undo_[s] = (uint8_t)getInt(pLaneFx[s]);
                undo_[16 + s] = (uint8_t)getInt(pLaneCond[s]);
                undo_[32 + s] = (uint8_t)getInt(pLaneChance[s]);
            }
            undoOk_ = true;
        }
        recStep_ = st.step;
        int bank = clampi(getInt(pBank), 0, (int)KGC_BANKS - 1), e = 0;
        for (int i = 0; i < 16; ++i)
            if (held_ >> i & 1u) e = bank * 16 + i + 1;
        if (lastHeld_ >= 0 && (held_ >> lastHeld_ & 1u)) e = bank * 16 + lastHeld_ + 1;
        int s = (int)((uint32_t)st.bar16 & 15u);
        if (st.bar16 < 0) return;
        set(pLaneFx[s], (float)e);
        lane_[s] = (uint8_t)e;
    }
    bool recording_() const { return recNow_; }

private:
    bool owner_ = false, engineReady_ = false, playing_ = false, kill_ = false, laneDirty_ = true, recNow_ = false;
    std::atomic<bool> dirty_{true};
    std::atomic<int> laneCmd_{0}, ordCmd_{0}, showBrk_{-1}, showCut_{0}, slCmd_{0}, hearReq_{0};
    SliceSet sl_[32];
    bool syncing_ = false;
    uint8_t waveSlice_[kWaveCols] = {};
    int hearKey_ = -1, hearLeft_ = 0;
    int curCut_ = 0;
    bool waveDirty_ = true, ordTake_ = false, ordUndoOk_ = false;
    uint8_t ordUndo_[kOrdSteps] = {};
    uint32_t dispAge_ = 0u;
    float pkL_ = 0.0f, pkR_ = 0.0f, grMin_ = 1.0f, mL_ = 0.0f, mR_ = 0.0f, mGr_ = 0.0f;   // (the meters: audio thread)
    bool padEdit_ = false;
    uint32_t padsHeld_ = 0u;                  // the slice pads held (B01 bit 0 .. C16 bit 31), the last one pressed
    int padLast_ = -1;                    // (a slice's pad opened it: not heard again)
    int shown_[kShown];                       // what the display shows, as last told to the MPC (-1: not yet)
    int waveShownEd_ = -2, waveShownPlay_ = -2, zoomShownEd_ = -2, zoomShownPlay_ = -2;
    // the chop editor (audio thread), and what its texts show (read by the MPC's thread)
    bool edView_ = false, zoomDirty_ = true;
    int edFocus_ = 0, edHear_ = 0;
    uint32_t viewA_ = 0u, viewZ_ = 1u;
    std::atomic<int> edS_{-1}, edE_{-1}, edRate_{44100}, edN_{0}, edMode_{0}, edSl_{-1}, cutGen_{0};
    ManPend manPend_[kUserSlots];
    // parameter changes from other threads, for the audio thread (pqPush, pqDrain); the MPC told of values (notify)
    PQ pq_[kPQ];
    std::atomic<uint32_t> pqW_{0u};
    uint32_t pqR_ = 0u;
    std::atomic<bool> pqLost_{false};
    static constexpr int kStagedMan = 96;
    struct Staged                                 // a project's extra state, read on the MPC's thread (loadExtraState)
    {
        std::atomic<bool> ready{false};
        bool lane = false, ord = false, sl = false, undoOk = false, ordUndoOk = false;
        uint8_t undo[48] = {}, ordUndo[kOrdSteps] = {}, padfx[32] = {};
        SliceSet sls[32];
        struct Man
        {
            bool user = false;
            int idx = 0;
            uint32_t len = 0u, n = 0u, cut[BRK_MAX_SLICES + 1] = {};
        } man[kStagedMan];
        int nman = 0;
    } staged_;
    std::string pendDir_;
    bool pendDirOn_ = false;
    static constexpr int kNtfWords = 16;
    std::atomic<uint64_t> ntf_[kNtfWords] = {};
    std::vector<Break> breaks_;
    int nBank_ = 0;                          // breaks_: the bank's, then the player's 32 places
    std::vector<UserSample> smps_;           // the player's 32 one-shots' places
    int smpSeen_[3] = {-1, -1, -1};
    uint32_t smpGenSeen_[3] = {0, 0, 0};
    // the SAMPLE page (worker thread <-> audio thread: atomics; worker <-> UI thread: mx_)
    std::thread worker_;
    std::atomic<bool> quit_{false};
    std::mutex mx_;
    std::vector<Entry> ents_;
    std::string cwd_, brMsg_;
    std::string slotPath_[kUserSlots], smpPath_[kUserSlots];
    std::vector<std::pair<int, std::string>> pendBrk_, pendSmp_;
    int nextBrk_ = 0, nextSmp_ = 0;
    std::atomic<bool> brkReady_[kUserSlots] = {}, smpReady_[kUserSlots] = {};
    std::atomic<uint32_t> brkUse_[kUserSlots] = {}, smpUse_[kUserSlots] = {}, smpGen_[kUserSlots] = {}, clock_{1u};
    std::atomic<int> brkCur_{-1}, smpCur_[3] = {}, brCount_{0}, brSel_{0}, brCmd_{0}, brGen_{1}, msgGen_{1},
        selBrkReq_{0}, selSmpReq_{0}, selAsk_{0}, pvState_{0};
    std::atomic<uint8_t> brKind_[kBrMax] = {};
    std::atomic<float> pvStep_{1.0f}, lastBpm_{170.0f};
    std::vector<float> pv_;                  // HEAR's file (the worker's while pvState_ is 0, the audio thread's at 1)
    double pvPos_ = 0.0;
    bool pvOn_ = false;
    uint32_t momentary_ = 0u;
    static constexpr int kHostV = 1024;
    std::atomic<int8_t> hostV_[kHostV] = {};     // each button's last value from the host (pressed())
    std::atomic<bool> justLoaded_{false};
    // RESAMPLE: the audio thread writes the output into a ring, the worker empties it into a .wav every 10 ms
    static constexpr uint32_t kRecRing = 1u << 18;    // frames (5.9 s at 44.1 kHz)
    std::vector<float> recRing_;
    std::atomic<uint32_t> recW_{0u}, recR_{0u}, recFrames_{0u};
    std::atomic<int> recState_{0};               // 0 off, 1 recording, 2 ending (the worker closes the file, then 0)
    std::atomic<bool> recLost_{false};
    std::atomic<int> recDone_{0};
    // CAPTURE: the take in memory (the worker makes room once, the audio thread fills it from a bar line, the worker writes
    // it and makes it the loop). 0 off, 1 armed (waiting for the bar line), 2 recording, 3 done (the worker's)
    static constexpr uint32_t kCapMax = 4u * 240u * 44100u / 40u;   // 4 bars at 40 BPM
    std::vector<float> capBuf_;                  // (stereo, interleaved)
    std::atomic<int> capState_{0}, capBars_{1}, capDone_{0}, selBrkMode_{CM_TRANS};
    std::atomic<uint32_t> capPos_{0u}, capTotal_{0u};
    std::atomic<float> capBpm_{170.0f};
    std::atomic<bool> capWant_{false}, capCancel_{false}, capSeqOff_{false}, capSeq_{false};
    std::string capLast_;                        // (under mx_)
    std::FILE* recF_ = nullptr;                  // (the worker's)
    std::string recPath_, recLast_;              // (recLast_: under mx_)
    uint32_t recOut_ = 0u;
    bool notifySel_ = false, gate_ = false;
    float vel_ = 1.0f;
    std::vector<kick_t> kickPresets_;
    std::vector<int16_t> dub_, rumble_, ovlLine_;
    CutSnap cutHist_[kCutUndo];
    int cutHistN_ = 0, cutHistBrk_ = -1, cutHistKey_ = -1;
    uint32_t cutHistAt_ = 0u;
    std::atomic<int> cutUndoN_{0};
    int curBreak_ = -1, sound_ = 0, kickPreSeen_ = 0, percPreSeen_[3] = {0, 0, 0}, fxTypeSeen_[BRK_FX_SLOTS] = {},
        fxxType_[BRK_FX_SLOTS] = {-1, -1, -1, -1}, lastHeld_ = -1;
    int32_t recStep_ = -1;
    uint32_t held_ = 0u, ovlOn_ = 0u, rnd_ = 0x2545F491u;
    uint16_t seq_[4] = {0, 0, 0, 0};
    uint8_t lane_[64] = {}, cnd_[64] = {}, undo_[48] = {};
    bool undoOk_ = false;
    float brkLvl_ = 1.0f, duckT_ = 0.0f, duckE_ = 0.0f, beat_ = 0.0f, limEnv_ = 0.0f, limG_ = 1.0f;
    float limL_[kLimLA] = {}, limR_[kLimLA] = {};
    int limW_ = 0;

public:
    void setRecording(bool r) { recNow_ = r; }
};

MPC_PLUGIN_ENTRY(KGlitch)
