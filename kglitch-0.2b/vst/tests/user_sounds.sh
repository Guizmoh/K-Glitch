#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# K-GLITCH for MPC: the player's own breaks and samples (vst/tests/user_sounds.cpp), then CHOP (vst/tests/chop.cpp). Run after vst/build_vst.sh native.
set -e
cd "$(dirname "$0")/../.."
T=vst/build/utest
rm -rf "$T"
mkdir -p "$T/Content/User Breaks" "$T/Content/User Samples"
cp vst/plugin.json "$T/plugin.json"
cp vst/build/breaks.bank "$T/Content/breaks.bank"
python3 - "$T" <<'PY'
import math, random, struct, sys, wave
t = sys.argv[1]
def write(path, x, rate, ch=1):
    w = wave.open(path, "wb"); w.setnchannels(ch); w.setsampwidth(2); w.setframerate(rate)
    w.writeframes(b"".join(struct.pack("<h", max(-32767, min(32767, int(v * 32767)))) for v in x)); w.close()
# a 2-bar break at 170 BPM, 48 kHz stereo: kick on 1 and 3, snare on 2 and 4, hats on the 8ths
rate, bpm = 48000, 170.0
n = int(round(2 * 4 * 60 / bpm * rate)); step = n / 16
random.seed(1); x = [0.0] * n
for k in range(16):
    s0 = int(k * step)
    for i in range(int(step)):
        tt = i / rate; v = 0.0
        if k % 4 == 0: v += 0.8 * math.sin(2 * math.pi * (50 + 120 * math.exp(-tt * 30)) * tt) * math.exp(-tt * 8)
        if k % 4 == 2: v += 0.5 * random.uniform(-1, 1) * math.exp(-tt * 18)
        v += 0.15 * random.uniform(-1, 1) * math.exp(-tt * 80)
        x[s0 + i] += v
st = []
for v in x: st += [v * 0.7, v * 0.7]
write(t + "/Content/User Breaks/my_loop-170.wav", st, rate, 2)
# a snare one-shot: a 200 Hz tone and noise, 300 ms at 22.05 kHz
r = 22050
write(t + "/Content/User Samples/my snare.wav",
      [(0.6 * math.sin(2 * math.pi * 200 * i / r) + 0.4 * random.uniform(-1, 1)) * math.exp(-i / r * 12) for i in range(int(0.3 * r))], r)
PY
c++ -std=c++17 -O1 -Ivst/sdk/framework -o vst/build/user_sounds vst/tests/user_sounds.cpp -ldl
MPC_PLUGIN_FOLDER="$T" vst/build/user_sounds vst/build/native/kglitch.so "MY LOOP 170"
# CHOP on the same loop (vst/tests/chop.cpp)
c++ -std=c++17 -O1 -Ivst/sdk/framework -o vst/build/chop vst/tests/chop.cpp -ldl
MPC_PLUGIN_FOLDER="$T" vst/build/chop vst/build/native/kglitch.so
