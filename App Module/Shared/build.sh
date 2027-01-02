#!/bin/bash
# set NDK to your android ndk folder first. One program for all headsets, it lands in build/libspacesyncd.so
set -e
cd "$(dirname "$0")"
BIN=$(ls -d "$NDK"/toolchains/llvm/prebuilt/*/bin | head -1)
CRYPTO=../../3rdparty/Monocypher
mkdir -p build
"$BIN/clang" --target=aarch64-linux-android29 -O2 -Wall -Wno-unused-function -Wno-missing-field-initializers -fstack-protector-strong -D_FORTIFY_SOURCE=2 -fPIE -pie -Wl,-z,relro,-z,now -I. -I"../GalaxyXR/headset" -I"../Meta Quest Pro/headset" -I../../include/shared -I"$CRYPTO" spacesyncd.c "$CRYPTO/monocypher.c" -o build/libspacesyncd.so -lnativewindow -ldl -lm
"$BIN/llvm-strip" build/libspacesyncd.so
