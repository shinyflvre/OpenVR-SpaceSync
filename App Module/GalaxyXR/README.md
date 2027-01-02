# SpaceSync for Galaxy XR

The headset side of Light Sync. It reads the tracking cameras, finds the lights of the base stations and sends only their positions and times to SpaceSync on your PC. Camera images are never saved or sent.

Needs a rooted Galaxy XR with KernelSU.

* `headset` is the part of the root program that reads the cameras of this headset. The program itself is in `../Shared`, it finds the lights and talks to the PC.
* `app` is the Android app with the UI. It starts and stops the root program.

The Quest Pro uses the same app. The program finds out on which headset it runs. How it reads the cameras there is in [../Meta Quest Pro](../Meta%20Quest%20Pro).

## Build

You need the Android NDK, Gradle 8.9, JDK 17 or 21 and the Android SDK (platform 35, build tools 36.0.0). On Windows also Git for Windows.

```
./build.sh
```

It builds the root program and the app. The result is `bin/headset/SpaceSync.apk` in the main folder. `build.bat` and `build.sh` in the main folder run it for you and pack the app into the installer. If nothing changed, it is skipped. The version number comes from `build.bat`.

The tools are found on their own if they are in the usual folders. If not, set `NDK`, `ANDROID_HOME` and `JAVA_HOME` and put `gradle` into your `PATH`.

To look at the UI without a headset, run `gradle :app:assembleDebug -PsampleState=aligned`. Then it only shows sample data.

### Signing

Android only updates an app if the new one is signed with the same key. Without your own key the debug key of your PC is used. For a release, put a `signing.properties` into this folder:

```
storeFile=C:/path/to/spacesync.jks
storePassword=...
keyAlias=...
keyPassword=...
```

It is in `.gitignore`. Never upload it or the key. If a headset has an app with another key, SpaceSync removes that one first. The pairing stays, but root has to be allowed again.

## Install

SpaceSync on the PC does it, see the [main README](../../README.md#install-on-a-galaxy-xr-or-quest-pro). By hand: `adb install -r bin/headset/SpaceSync.apk`.

The app asks for root when you press Start for the first time, not when you open it.

## Licenses

The app is AGPL-3.0 like the rest of SpaceSync. Monocypher is BSD-2-Clause or CC0, AndroidX and Kotlin are Apache-2.0, the fonts Manrope and JetBrains Mono are SIL OFL 1.1.
