#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# K-GLITCH for MPC: builds the VST2 plugin for Akai MPC standalone (MPC OS 3.10.1+) and its folder.
#
#   vst/build_vst.sh            native build + host test, then arm32 + arm64, the folder, the zip
#   vst/build_vst.sh native     the native build and the host test only
#
# Needs: cc / c++ (native), arm-linux-gnueabihf-gcc/g++ and aarch64-linux-gnu-gcc/g++ (Ubuntu 22.04/24.04 or Debian 12:
# apt install g++-arm-linux-gnueabihf g++-aarch64-linux-gnu; glibc 2.39 or older), python3 with Pillow (the skin).
# The engine is the firmware's own app/dsp, unchanged; the plugin framework is the MPC Plugin SDK's (vst/sdk, MIT).
set -e
cd "$(dirname "$0")/.."
ROOT=$(pwd)
OUT="$ROOT/vst/build"
NAME="OMNIPOTARD - VST - K-GLITCH"
PKG="$OUT/$NAME"
VERSION=$(sed -n 's/.*"version": *"\([^"]*\)".*/\1/p' vst/plugin.json)
DSP="brk brk_fx brk_synth brk_math kick perc ovl adpcm"
mkdir -p "$OUT"

# the break bank: the catalogue's breaks at 44.1 kHz, 16-bit PCM
python3 tools/prep_breaks.py --list breaks/breaks_vst.txt --pcm16 --rate 44100 --slots 32 --capacity 64000000 \
    --max-len 400000 -o "$OUT/breaks.bank" >"$OUT/breaks.log"
tail -1 "$OUT/breaks.log"

build() {   # build TARGET CC CXX FLAGS... -> $OUT/TARGET/kglitch.so
    t=$1; cc=$2; cxx=$3; shift 3
    d="$OUT/$t"
    mkdir -p "$d"
    objs=""
    for f in $DSP; do
        $cc -std=c99 -O2 -fPIC -fvisibility=hidden -ffunction-sections -fdata-sections -Wall -Iapp/dsp "$@" \
            -DBRK_SLICE_SET=32u -DBRK_SLICE_FILTER -DBRK_FREE_CUTS -c app/dsp/$f.c -o "$d/$f.o"
        objs="$objs $d/$f.o"
    done
    if [ "$t" != native ]; then   # the C23 entry points of glibc 2.38+, answered in the plugin (vst/src/glibc_compat.c)
        $cc -std=c99 -O2 -fPIC -fvisibility=hidden -Wall "$@" -c vst/src/glibc_compat.c -o "$d/glibc_compat.o"
        objs="$objs $d/glibc_compat.o"
    fi
    $cxx -std=c++17 -O2 -fPIC -shared -fvisibility=hidden -fvisibility-inlines-hidden -ffunction-sections \
        -fdata-sections -Wall -Wextra -Wno-unused-parameter -DBRK_SLICE_SET=32u -DBRK_SLICE_FILTER -DBRK_FREE_CUTS -Ivst/sdk/framework -Iapp/dsp "$@" \
        vst/src/kglitch_vst.cpp $objs -o "$d/kglitch.so" $LDX
}

# native: the SDK's host simulator plays it as the MPC would
LDX="-Wl,--version-script=vst/sdk/exports.map" build native cc c++
c++ -std=c++17 -O2 -Ivst/sdk/framework -o "$OUT/host_sim" vst/sdk/host-sim/host_sim.cpp -ldl
mkdir -p "$OUT/native/Content"
cp vst/plugin.json "$OUT/native/plugin.json"
cp "$OUT/breaks.bank" "$OUT/native/Content/breaks.bank"
MPC_PLUGIN_FOLDER="$OUT/native" "$OUT/host_sim" "$OUT/native/kglitch.so" dump >"$OUT/params.json"
[ "$1" = native ] && exit 0

LDX="-Wl,--gc-sections -Wl,-s -Wl,--version-script=vst/sdk/exports.map -static-libstdc++ -static-libgcc"
build arm32 arm-linux-gnueabihf-gcc arm-linux-gnueabihf-g++ -march=armv7-a -mfpu=neon-vfpv4 -mfloat-abi=hard
build arm64 aarch64-linux-gnu-gcc aarch64-linux-gnu-g++ -march=armv8-a

# the folder, as the MPC wants it (docs: vst/sdk, plugin-folder-format)
rm -rf "$PKG"
mkdir -p "$PKG/VST" "$PKG/Content" "$PKG/Plugin Skins"
cp "$OUT/arm32/kglitch.so" "$PKG/VST/kglitch-arm32.so"
cp "$OUT/arm64/kglitch.so" "$PKG/VST/kglitch-arm64.so"
cp vst/plugin.json "$PKG/plugin.json"
cp "$OUT/breaks.bank" "$PKG/Content/breaks.bank"
python3 vst/tools/make_skin.py --params "$OUT/params.json" --out "$PKG/Plugin Skins"
cat >"$PKG/version.xml" <<EOF
<?xml version="1.0" encoding="utf-8"?>
<plugincontent version="1.0">
    <version>$VERSION.0</version>
    <uiversion>0.1.0.0</uiversion>
</plugincontent>
EOF
for f in "$PKG"/VST/*.so; do
    file "$f" | sed "s|$PKG/||"
    readelf -d "$f" | grep NEEDED | sed 's/.*\[/  needs [/'
    readelf --dyn-syms -W "$f" | awk '$5=="GLOBAL" && $7!="UND"{print "  exports " $8}'
    readelf -V -W "$f" | grep -o 'GLIBC_[0-9.]*' | sort -t. -k2,2n -k3,3n | tail -1 | sed 's/^/  highest /'
done
(cd "$OUT" && rm -f "k-glitch-mpc-$VERSION.zip" && cp "$ROOT/vst/INSTALL.txt" . &&
 zip -qr "k-glitch-mpc-$VERSION.zip" "$NAME" INSTALL.txt && rm INSTALL.txt)
ls -la "$OUT/k-glitch-mpc-$VERSION.zip"
