#!/bin/bash
# set NDK to your android ndk folder first
set -e
cd "$(dirname "$0")"
BIN=$(ls -d "$NDK"/toolchains/llvm/prebuilt/*/bin | head -1)
OUT=../app/src/main/jniLibs/arm64-v8a
SHARED=../../../include/shared
CRYPTO=../../../3rdparty/Monocypher
mkdir -p "$OUT"
"$BIN/clang" --target=aarch64-linux-android29 -O2 -Wall -Wno-unused-function -Wno-missing-field-initializers -fstack-protector-strong -D_FORTIFY_SOURCE=2 -fPIE -pie -Wl,-z,relro,-z,now -I"$SHARED" -I"$CRYPTO" spacesyncd.c "$CRYPTO/monocypher.c" -o "$OUT/libspacesyncd.so" -lnativewindow -ldl -lm
"$BIN/llvm-strip" "$OUT/libspacesyncd.so"
