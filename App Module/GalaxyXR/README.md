# SpaceSync for Galaxy XR

The headset side of Light Sync. It reads the tracking cameras, finds the lights of the base stations and sends only their positions and times to SpaceSync on your PC. Camera images are never saved or sent.

Needs a rooted Galaxy XR with KernelSU.

* `headset` is the part of the root program that reads the cameras of this headset. The program itself is in `../Shared`, it finds the lights and talks to the PC.
* `app` is the Android app with the UI. It starts and stops the root program.

The Quest Pro uses the same app. The program finds out on which headset it runs. How it reads the cameras there is in [../Meta Quest Pro](../Meta%20Quest%20Pro).

## Build

You need the Android NDK, Gradle 8.9, JDK 17 or 21 and the Android SDK (platform 35, build tools 36.0.0). Set `ANDROID_HOME` and `JAVA_HOME`.

1. Build the root program. This puts `libspacesyncd.so` into the app.

   ```
   NDK=/path/to/ndk ./headset/build.sh
   ```

2. Build the app.

   ```
   gradle :app:assembleDebug
   ```

The APK lands in `app/build/outputs/apk/debug`. To look at the UI without a headset, add `-PsampleState=aligned`. Then it only shows sample data.

## Install

1. `adb install -r app/build/outputs/apk/debug/app-debug.apk`
2. Open the app, press Start and allow root when KernelSU asks.
3. Pick **Light Sync Driven** in SpaceSync on the PC and confirm the code on the headset.

After that it connects on its own.

## Licenses

The app is AGPL-3.0 like the rest of SpaceSync. Monocypher is BSD-2-Clause or CC0, AndroidX and Kotlin are Apache-2.0, the fonts Manrope and JetBrains Mono are SIL OFL 1.1.
