#!/usr/bin/env bash
# Builds wkMinimal.dll (32 bit) with mingw-w64; MinHook is compiled in statically.
set -euo pipefail
cd "$(dirname "$0")"
MH=${MINHOOK_DIR:-../quellen/minhook}   # MinHook source tree (https://github.com/TsudaKageyu/minhook)
WK=${WKCOMMON_DIR:-../wkcommon}
[ -d "$WK/include" ] || WK=third_party/wkcommon
CXX=i686-w64-mingw32-g++
CC=i686-w64-mingw32-gcc
AR=i686-w64-mingw32-ar
FLAGS="-O2 -Wall -I$MH/include -I$MH/src -I$WK/include"
rm -rf build && mkdir -p build
for c in buffer hook trampoline; do $CC $FLAGS -c "$MH/src/$c.c" -o "build/mh_$c.o"; done
$CC $FLAGS -c "$MH/src/hde/hde32.c" -o build/mh_hde32.o
for s in "$WK"/src/*.cpp; do $CXX $FLAGS -std=c++20 -c "$s" -o "build/wk_$(basename "${s%.cpp}").o"; done
$AR rcs build/libwkcommon.a build/wk_*.o
$CXX $FLAGS -std=c++20 -c src/wkMinimal.cpp -o build/wkMinimal.o
$CXX -shared -o build/wkMinimal.dll build/*.o build/libwkcommon.a -static -static-libgcc -static-libstdc++ -Wl,--kill-at -s
ls -la build/wkMinimal.dll
