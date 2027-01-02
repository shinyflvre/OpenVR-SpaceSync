#!/bin/bash
# set NDK to your android ndk folder first. Builds the program in Shared and puts it into the app
set -e
cd "$(dirname "$0")"
OUT=../app/src/main/jniLibs/arm64-v8a
bash ../../Shared/build.sh
mkdir -p "$OUT"
cp ../../Shared/build/libspacesyncd.so "$OUT/libspacesyncd.so"
