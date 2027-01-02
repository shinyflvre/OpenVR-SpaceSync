<img width="1280" height="800" alt="C_calLight" src="https://github.com/user-attachments/assets/fe26275e-d1d7-4fa0-9441-9bc3d62e01b8" />



# SpaceSync

> **Heads up:** OpenVR-SpaceSync is a modified version of
> [OpenVR-SpaceOverride](https://github.com/Nyabsi/OpenVR-SpaceOverride) by Nyabsi (Copyright (C) 2026 Nyabsi,
> AGPL-3.0). Modifications to the original work were made beginning on 2026-08-23 by Shinyflvres.
> What changed is listed in [NOTICE.md](NOTICE.md). The license stays AGPL-3.0, see [LICENSE](LICENSE).

SpaceSync keeps your lighthouse gear (Vive/Tundra trackers, Index controllers, base stations) lined up with a SLAM headset (Galaxy XR, Quest, Pico, Pimax, anything streamed through Virtual Desktop, Steam Link, ALVR and friends). Either a tracker on your headset or the headset's own cameras tell the driver how the two tracking systems relate, so nothing drifts apart over time.

It is a fork of Nyabsi's [OpenVR SpaceOverride](https://github.com/Nyabsi/OpenVR-SpaceOverride), which itself grew out of pushrax's [OpenVR SpaceCalibrator](https://github.com/pushrax/OpenVR-SpaceCalibrator). Big thanks to both.

> Beta. My own setup is a Galaxy XR with Virtual Desktop, a Vive Tracker 3.0 on the head, three body trackers, two Index controllers and four base stations. It was also tested with a Quest Pro, Quest 3 and Pico 4. If you run something else, tell me how it went.

## Contents

* Language
  * [English](README.md)
  * [Korean (한국어)](README.ko.md)
  * [Japanese (日本語)](README.ja.md)
  * [Chinese (简体中文)](README.zh-CN.md)
* [Modes](#modes)
* [How it compares](#how-it-compares) to Calcium, Space Calibrator 2.0 and LHSync
* [Requirements](#requirements)
  * [Light Sync headsets](#light-sync-headsets)
* [Install](#install)
  * [Light Sync on a Galaxy XR or Quest Pro](#install-on-a-galaxy-xr-or-quest-pro)
  * [Light Sync on a Pimax Dream Air](#install-on-a-pimax-dream-air-slam)
* [Calibration](#calibration)
* [Troubleshooting](#troubleshooting)
* [How Light Sync works](#how-light-sync-works)
* [Building](#building)
* [Credits and license](#credits-and-license)

## Modes

**HMD Driven** is the one I recommend. The headset keeps its own SLAM pose. The head tracker is only used to measure the offset between SLAM space and lighthouse space, and that offset is applied to every lighthouse device. You calibrate once and it does not drift. A recenter simply shows up as your trackers jumping once and settling again.

**Light Sync Driven** (beta) does the same without a tracker on your head and without calibration. The tracking cameras of the headset see the light of your base stations, and SpaceSync works out the offset from that. Runs on the Galaxy XR, Quest Pro and Pimax Dream Air, see the [list of headsets](#light-sync-headsets). [More about it below](#how-light-sync-works).

**Lighthouse Driven** is what SpaceOverride does. The driver throws away the headset's own pose and builds it from the head tracker plus the calibrated offset. Great when your streamer displays the frame exactly the way SteamVR rendered it. If it reprojects with the headset's own tracking instead, a short tracking hiccup can leave the whole world rotated by a few degrees, with black borders at the edge of the view. Galaxy XR, Vive Pro and Pico 4 are better off with HMD Driven.

**HMD Driven + No Tracker** is the fallback if you have neither. You hold a controller or tracker against your head, calibrate once and put it back. Nothing measures the offset after that, so it drifts. Stay Aligned in the settings follows recenters and uses a hip tracker to slow the drift down, but it does not replace a head tracker. Fine for an hour of Beat Saber, not for a night in VRChat.

HMD Driven and Lighthouse Driven share the same calibration, so you can switch between them without doing it again.

## How it compares

**Calcium** corrects slowly on purpose, so after a big recenter it can take more than a minute until everything fits again. SpaceSync usually needs about 0.1 seconds. It also compensates the latency of your trackers and controllers.

**Space Calibrator 2.0** drifts over time and is a lot less precise. In my simulations, with the same movement and a tracker on the head, it was 6 to 9 cm off at the hand. SpaceSync stayed at about 1 cm.

**LHSync** uses the headset cameras, like Light Sync does. I tested both together with two other people, and Light Sync was about four times more precise. It also runs on the Galaxy XR and the Pimax Dream Air.

## Requirements

* A lighthouse setup

* A headset with its own positional tracking (SLAM). PICO Connect, Virtual Desktop, ALVR, Steam Link, VIVE Hub and DisplayPort headsets (Pimax, PSVR2, Reverb G2) should all work

* One rigid tracker on the headset. Vive Tracker 3.0 works great. Tundra is jittery in Lighthouse Driven, but fine in HMD Driven

### Light Sync headsets

Light Sync does not need the head tracker, but one of these headsets:

* **Samsung Galaxy XR:** root with KernelSU and the SpaceSync app

* **Meta Quest Pro:** root with Magisk and the SpaceSync app

* **Pimax Dream Air (SLAM):** Windows and Pimax Play, no root and no app. Only tested with recordings so far

* **Pimax Dream Air SE (SLAM):** same as the Dream Air, but nobody has tried it yet

Every other SLAM headset works with HMD Driven and a head tracker.

SpaceSync does not root your headset. That has to be done already. Galaxy XR and Quest Pro also have to be in the same network as your PC.

You need at least two base stations, 2.0 or 1.0, that the headset sees now and then. 1.0 is new and only tested in a simulation and with a recording of three stations. If you have just two 1.0 stations, hold or wear a tracked device while it looks for them: they look the same to a camera, so it is the only way to tell which is which.

## Install

Close SteamVR, run `SpaceSync_Installer.exe` from the [releases](https://github.com/shinyflvre/OpenVR-SpaceSync/releases) and start SteamVR again. Turn off Space Calibrator, Calcium and LHSync, they would fight over the same devices.

With a head tracker you are ready to [calibrate](#calibration). For Light Sync, keep reading.

### Install on a Galaxy XR or Quest Pro

The app for the headset comes with SpaceSync. You only need a USB cable once.

1. Turn on developer mode and USB debugging on the headset.
   * Galaxy XR: tap the build number in the settings seven times. After that there are developer options with a switch for USB debugging.
   * Quest Pro: turn on developer mode in the Meta Horizon app on your phone.

2. Connect the headset to the PC with the cable. Put it on and allow USB debugging when it asks.

3. Open **Settings** in SpaceSync on the PC and pick **Light Sync Driven**. A window opens that takes you through the steps. Click **Install**. If you see **Find headset** instead, click that first. Then SpaceSync gets adb from Google, it needs that to talk to the headset.

4. Put the headset on and start SteamVR, Light Sync only works while it is running. Then press **Start** in the SpaceSync app and allow root access when KernelSU or Magisk asks for it. Magisk only waits ten seconds. If you missed it, switch SpaceSync on under Superuser in the Magisk app and press Start again.

5. Both sides show the same six digit code. Confirm it on the headset.

That's it, you can unplug the cable. From then on SpaceSync connects by itself over the network.

**Without a cable:** open Wireless debugging in the developer options of the headset and tap **Pair device with pairing code**. SpaceSync notices that and asks for the code. After that you can click **Install**. If nothing shows up, use the cable.

**By hand:** the app is `headset\SpaceSync.apk` in the folder where SpaceSync is installed, usually `C:\Program Files\SpaceSync`. Install it with SideQuest or with `adb install -r SpaceSync.apk`.

**Updates:** when you update SpaceSync on the PC and the app on the headset is a different one, connect the headset and open the same window again. It shows **Update** instead of Install. You don't have to pair again.

The Quest Pro is new and not tested much yet.

### Install on a Pimax Dream Air (SLAM)

1. Open the Windows settings, go to **Privacy & security > Camera** and allow desktop apps to use the camera. The tracking cameras of the headset are connected to the PC like a webcam.

2. Start Pimax Play and SteamVR, then open SpaceSync.

3. Open **Settings** and pick **Light Sync Driven**. There is nothing to install on the headset and nothing to pair.

If you use Index controllers, leave the Pimax controllers off. Otherwise the Index controllers don't show up in SteamVR.

## Calibration

Light Sync does not need this. Put the headset on, look around the room and wait until the circle says Aligned.

For all other modes:

1. Mount the tracker on the headset. It has to stay in place. If it shifts, you need to recalibrate.

2. Open SpaceSync (desktop window or SteamVR dashboard) and click the big circle.

3. If you have more than one tracker, it first asks you to move your head so it can identify the tracker mounted on the headset. To skip that, pick the tracker in the dropdown below the circle before you start. Shake a tracker and its entry lights up. In HMD Driven + No Tracker mode the dropdown also lists your controllers.

4. Follow the wizard: look left, straight, right, straight, up, straight, down, straight. Use smooth movements and take your time. You can go faster than the wizard if you know what you are doing.

5. Done. The profile saves itself and the driver keeps running in the background. SteamVR remembers it across restarts.

If the result feels off, choose a slower calibration speed in Settings and run it again. Slow is a good default.

## Troubleshooting

If you want to know why your view just moved, open the **Logs** tab. It follows the log while you play, and the search goes through the whole file. **Copy** takes the newest 5,000 lines, or only the matching ones if you searched for something. Please paste them into a text file and attach it when you open an [issue](https://github.com/shinyflvre/OpenVR-SpaceSync/issues).

**Open folder** takes you to the file itself. It's `spacesync_driver.log` in the SteamVR folder, usually `C:\Program Files (x86)\Steam\steamapps\common\SteamVR\`.

### General

**SpaceSync driver not loaded.** SteamVR has to be running and the SpaceSync add-on has to be enabled under SteamVR Settings > Startup / Shutdown > Manage Add-ons.

**Driver and app have different versions.** Restart SteamVR. If it stays, run the installer again.

**View rotated / black borders / hands not in front of me after a tracking hiccup.** Switch to HMD Driven.

**Trackers sway when I turn my head fast.** Hold still for a second and it should settle. The alignment is averaged over a few seconds of calm head movement.

**Controllers jump, then settle back.** Expected when the headset recenters or relocalises. That is the alignment catching up (`Drift jump compensated` in the log).

**Everything jumps, but the headset did not recenter.** SteamVR probably moved a base station. Turn on Lock Base Stations. With OpenHouse you don't need it, OpenHouse handles that itself.

**Trackers jitter or lag behind.** Both are in the Smoothing tab. Around 25 % smoothing is a good start against jitter, more of it also adds latency. Latency Compensation is at 40 % by default.

**The app says the head tracker seems to have moved.** The driver corrects small shifts of the mount on its own. If that grows past a few degrees or centimetres, you get this warning. A fresh calibration is the clean fix.

**My base stations don't show up in the Basestations tab.** Power control needs Bluetooth LE and only works with 2.0. Tools like Oyasumi can block it.

### Light Sync

**The headset says "No PC found".** Start SteamVR. The driver does the searching, the SpaceSync window alone is not enough. If SteamVR is running, check that both are in the same network.

**"Waiting for the headset" although it is connected.** SteamVR gets no pose from your headset. Put it on and start streaming. If you own two headsets, make sure your streamer is connected to the one that runs the SpaceSync app.

**It keeps looking for my base stations.** Look around the room slowly, and keep a controller or tracker on. Without one SteamVR doesn't know where your base stations are. Bright lamps right next to a base station can also hide it.

**"Your base stations do not fit together".** Redo the SteamVR Room Setup.

**"SpaceSync on the headset has a different version".** Connect the headset and click Update.

**"Another alignment program is loaded".** LHSync is still on. Turn it off in the SteamVR add-ons and restart SteamVR.

**The cameras are not available.** On the Pimax, start Pimax Play and check the camera permission in Windows. On the others the SpaceSync app on the headset shows the reason, usually it is missing root access.

## How Light Sync works

Base stations sweep the room with infrared lasers. Your eyes don't see that, but the tracking cameras of a SLAM headset do. In a picture with a very short exposure, a base station shows up as a small bright dot whenever its laser hits the camera.

The SpaceSync app on the headset finds those dots and sends their position and time to the PC. On the Pimax the driver reads the cameras itself. Every 2.0 station spins at its own speed, so the timing of the dots tells which station it was. 1.0 stations all spin at the same speed, there SpaceSync has to work it out from the layout of the room. Lamps and reflections don't follow that timing and get thrown out.

SteamVR already knows where your base stations are. Together with the directions from the cameras and the SLAM pose of the headset, the driver can calculate how the two spaces relate. From there on it is the same as HMD Driven: the offset goes onto every lighthouse device. It keeps measuring while you play, and when no station is in view it holds the last alignment.

Camera images are never stored or sent. Only the dots leave the headset, encrypted, and only to a PC you paired.

Root is needed because Android does not give normal apps access to the tracking cameras.

While Light Sync is on, the other modes and Lock Base Stations are switched off. **Turn off** brings back the mode you used before.

How the cameras are read is explained for the [Galaxy XR](App%20Module/GalaxyXR) and the [Quest Pro](App%20Module/Meta%20Quest%20Pro). Want to add another headset? See [LightSyncReadme.md](LightSyncReadme.md).

## Building

You need Visual Studio with the C++ workload (brings CMake and Ninja), the Vulkan SDK, and NSIS. Then:

```
build.bat            configure, build, copy, make the installer

build.bat nopack     build and copy only

build.bat clean      wipe the build folder first
```

Set the version number in the `VERSION` line at the top of `build.bat`. It shows up in the app, in `spacesync_driver.log` and in the installer.

The installer lands in `dev-resources\SpaceSync_Installer.exe`. Git submodules are pulled automatically if they are missing.

`build.bat` also builds the app for the headset and puts it into the installer. What that needs is in [App Module/GalaxyXR](App%20Module/GalaxyXR). Without those tools you still get an installer, but it cannot install the app on a headset.

On Linux run `./build.sh`, or `./build.sh install` to install it right away. You need CMake, Ninja, GCC 13 or newer, the Vulkan headers and loader, zlib and D-Bus. It only works with SteamVR, and there is no Light Sync for the Pimax.

## Credits and license

* Nyabsi for OpenVR SpaceOverride, the base this fork stands on.

* pushrax (tach) for OpenVR SpaceCalibrator, the calibration math and the driver hook idea.

* bd_, ArcticFox8515 and hyblocker for showing that continuous calibration with a head tracker is the way to go.

* CreoleVR for QuestLHSync and [LHSync](https://github.com/LHSync/LHSync), which showed that headset cameras can see base stations. The sweep plane formulas in Light Sync come from there (MIT).

* YusufOzmen01 for the first Quest Pro version, base station 1.0 support and the Linux version.

* Loup Vaillant for Monocypher, which encrypts the link between headset and PC.

* Fonts: Manrope and JetBrains Mono, both SIL Open Font License.

Licensed under AGPLv3, see [LICENSE](LICENSE). Commits up to and including `1cc0583` of the original project are MIT, see [LICENSE.MIT](LICENSE.MIT).
