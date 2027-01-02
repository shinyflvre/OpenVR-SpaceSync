#!/bin/bash
# Added for SpaceSync, a modified version of OpenVR-SpaceOverride by Nyabsi (AGPL-3.0). See NOTICE.md
#
# Builds the Linux version. Output: bin/linux/SpaceSync and bin/linux/SpaceSync-Linux.tar.gz
#
#   ./build.sh           build + package
#   ./build.sh install   the same, and install it for this user afterwards
#
# Needs CMake, Ninja, GCC 13 or newer, the Vulkan headers and loader, zlib and D-Bus (with their headers)
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")"

version=$(sed -n 's/^set "VERSION=\([^"]*\)".*/\1/p' build.bat | tr -d '\r')
build=out/build/linux-release
out=bin/linux/SpaceSync

if [ ! -f 3rdparty/OpenVR/headers/openvr.h ] || [ ! -f 3rdparty/SDL/CMakeLists.txt ] || [ ! -f 3rdparty/ImGui/imgui.h ]; then
	git submodule update --init --depth 1 3rdparty/OpenVR 3rdparty/SDL 3rdparty/ImGui
fi

echo "[build] SpaceSync $version"
cmake --preset linux-release "-DSPACESYNC_VERSION=$version" > /dev/null
cmake --build "$build" --target SpaceSync driver_spacesync

rm -rf "$out"
mkdir -p "$out"/{sound,images,driver/bin/linux64}
install -s -m 755 "$build/SpaceSync" "$out/"
install -m 755 3rdparty/OpenVR/bin/linux64/libopenvr_api.so "$out/"
cp resources/{LICENSE,LICENSE.txt,LICENSES,manifest.vrmanifest} NOTICE.md "$out/"
cp resources/icon_v2.png "$out/icon.png"
cp src/sound/*.wav "$out/sound/"
cp "resources/Basestation 2.0/"*.png "$out/images/"
cp dev-resources/linux/install.sh "$out/"
cp dev-resources/driver/driver.vrdrivermanifest "$out/driver/"
cp -r dev-resources/driver/resources "$out/driver/"
install -s -m 755 "$build/driver_spacesync.so" "$out/driver/bin/linux64/"

app=0
bash "App Module/GalaxyXR/build.sh" || app=$?
if [ "$app" != 0 ] && [ "$app" != 3 ]; then
	exit "$app"
fi
if [ -f bin/headset/SpaceSync.apk ]; then
	install -D -m 644 bin/headset/SpaceSync.apk "$out/headset/SpaceSync.apk"
else
	echo "[build] WARNING: the headset app is missing, this build cannot install it on a headset"
fi

tar -czf bin/linux/SpaceSync-Linux.tar.gz -C bin/linux SpaceSync
echo "[build] OK: bin/linux/SpaceSync-Linux.tar.gz"

if [ "${1:-}" = install ]; then
	"$out/install.sh"
fi
