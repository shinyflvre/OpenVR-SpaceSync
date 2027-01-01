#!/bin/bash
# set NDK to your android ndk folder first. Makes SpaceSync-QuestPro.zip for Magisk
set -e
cd "$(dirname "$0")"
APP=../GalaxyXR
bash "$APP/headset/build.sh"
rm -rf build
mkdir -p build
cp -r module build/module
cp "$APP/app/src/main/jniLibs/arm64-v8a/libspacesyncd.so" build/module/spacesyncd
cp ../../LICENSE build/module/LICENSE
cp ../../resources/LICENSES build/module/LICENSES
# the PC compares module.prop to see if the headset has this very build
echo "build=$(cat build/module/spacesyncd build/module/*.sh | sha256sum | cut -c1-16)" >> build/module/module.prop
(cd build/module && python3 -m zipfile -c ../SpaceSync-QuestPro.zip *)
echo "build/SpaceSync-QuestPro.zip"
