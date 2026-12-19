#!/bin/sh
# [l2cmp] cross-build tools/multicore_test.cpp (the real Engine on a real project, "bench" mode) for the unit:
#   sf    = the stock app's compiler + flags (gcc 12.4 softfp, ARM mode, no SSP/FORTIFY)       + build/juce objects
#   hf    = the 6.12 app's compiler + flags (Ubuntu gcc 13.3 hard-float: Thumb-2, SSP strong, FORTIFY 3) + build/hf/juce
#   hfarm = hf + -marm -fno-stack-protector -D_FORTIFY_SOURCE=0 on the engine TU (JUCE objects as hf)
# All static, so all three run on the stock 3.0.101 kernel (no 6.12 needed to separate compiler from kernel).
set -e
# usage: tools/aperf/mcbench_build.sh <out dir> sf|hf|hfarm   (needs build/juce and build/hf/juce from juce/build_app.sh:
# SP16_PLAT=mainline SP16_ABI=hf for hf; the default softfp build for sf). W = the tree to build from (default: this one).
W=${W:-$(cd "$(dirname "$0")/../.." && pwd)}; OUT=$1; shift; VAR=$1
case $VAR in
  sf) IMG=sp16-app-tc:native T=arm-linux-gnueabi FL=softfp B=/w/build ZA=/sysroot/usr/lib/arm-linux-gnueabi/libz.a X="";;
  hf) IMG=sp16-app-hf:local T=arm-linux-gnueabihf FL=hard B=/w/build/hf ZA=/usr/lib/arm-linux-gnueabihf/libz.a X="";;
  hfarm) IMG=sp16-app-hf:local T=arm-linux-gnueabihf FL=hard B=/w/build/hf ZA=/usr/lib/arm-linux-gnueabihf/libz.a X="-marm -fno-stack-protector -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0";;
esac
# bench: one core only (the other settings spin helpers on the other cores of a live unit)
mkdir -p $OUT/t; sed "s/for (int c : { 1, 2, 3, 1, 3, -2, -3 })/for (int c : { 1, 1, 1 })/" $W/tools/multicore_test.cpp > $OUT/t/mc.cpp
grep -q "for (int c : { 1, 1, 1 })" $OUT/t/mc.cpp
docker run --rm -v $OUT/t:/tmp/t:ro -v $W:/w:ro -v $OUT:/o -v $HOME/code/juce-9/modules:/juce:ro -v $HOME/code/ableton-link:/link:ro $IMG sh -c "
set -e
ln -s /w/juce /tmp/juce && ln -s /w/src /tmp/src
F=\"\$(cat $B/juce/flags.txt)\"
$T-g++ \$F $X -w -DSP16_PLAT=mainline -c /tmp/t/mc.cpp -o /o/mc_$VAR.o
$T-gcc -O1 -march=armv7-a -mfpu=neon -mfloat-abi=$FL -c /w/tools/faultprobe.c -o /o/fp_$VAR.o
$T-g++ -march=armv7-a -mfloat-abi=$FL -static -o /o/mcbench-$VAR /o/mc_$VAR.o /o/fp_$VAR.o $B/juce/juce_*.o $B/ft/lib/libfreetype.a $ZA -lpthread -ldl -lrt -lm 2>&1 | grep -v 'statically linked applications' || true
$T-strip /o/mcbench-$VAR
"
ls -la $OUT/mcbench-$VAR
