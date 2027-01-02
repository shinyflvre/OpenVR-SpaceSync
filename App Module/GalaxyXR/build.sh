#!/bin/bash
# SPDX-License-Identifier: AGPL-3.0-only
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")"
root=../..
out=$root/bin/headset/SpaceSync.apk

first() {
	for f in "$@"; do
		if [ -e "$f" ]; then
			printf '%s\n' "$f"
			return
		fi
	done
}
last() {
	local found=
	for f in "$@"; do
		if [ -e "$f" ]; then found=$f; fi
	done
	printf '%s\n' "$found"
}
plain() {
	if [ -n "$1" ] && command -v cygpath > /dev/null; then cygpath -m "$1"; else printf '%s\n' "$1"; fi
}

signing=$(first signing.properties)
if [ -f "$out" ] && [ -z "$(find build.sh build.gradle.kts settings.gradle.kts gradle.properties app/build.gradle.kts app/src headset ../Shared "../Meta Quest Pro/headset" \
	$root/include/shared $root/3rdparty/Monocypher $root/build.bat $signing -type f -newer "$out" ! -name '*.so' -print -quit)" ]; then
	echo "[build] Headset app is up to date"
	exit 0
fi

local_app=$(plain "${LOCALAPPDATA:-}")
sdk=$(first "$(plain "${ANDROID_HOME:-}")" "$local_app/Android/Sdk" "$HOME/Android/Sdk" "C:/Program Files (x86)/Android/android-sdk")
ndk=$(first "$(plain "${NDK:-}")" "$(plain "${ANDROID_NDK_HOME:-}")" "$(last "$sdk"/ndk/*)" \
	"$(last "C:/Program Files/Unity/Hub/Editor/"*/Editor/Data/PlaybackEngines/AndroidPlayer/NDK)")
java=$(first "$(plain "${JAVA_HOME:-}")" "$(last "C:/Program Files/Android/openjdk/"jdk-*)" "C:/Program Files/Android/Android Studio/jbr" "$(last /usr/lib/jvm/java-{17,21}-openjdk*)")
gradle=$(first "$(command -v gradle || true)" "$(last "$HOME"/.gradle/wrapper/dists/gradle-8.9-bin/*/gradle-8.9/bin/gradle)")

missing=
if [ -z "$sdk" ]; then missing="$missing, Android SDK (ANDROID_HOME)"; fi
if [ -z "$ndk" ]; then missing="$missing, Android NDK (NDK)"; fi
if [ -z "$java" ]; then missing="$missing, JDK 17 or 21 (JAVA_HOME)"; fi
if [ -z "$gradle" ]; then missing="$missing, Gradle 8.9"; fi
if [ -n "$missing" ]; then
	echo "[build] The headset app needs: ${missing#, }"
	exit 3
fi

echo "[build] Building the headset app ..."
NDK=$ndk bash headset/build.sh
ANDROID_HOME=$sdk JAVA_HOME=$java "$gradle" --no-daemon -q :app:assembleRelease
mkdir -p "$(dirname "$out")"
cp app/build/outputs/apk/release/app-release.apk "$out"
echo "[build] Headset app: bin/headset/SpaceSync.apk"
