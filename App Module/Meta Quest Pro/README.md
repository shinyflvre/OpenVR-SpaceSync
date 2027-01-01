# SpaceSync for Quest Pro

The headset side of Light Sync for the Quest Pro, as a Magisk module. It starts with the headset and reads the two side cameras while SpaceSync on your PC asks for it. Only the positions and times of the base station lights are sent. Camera images are never saved or sent.

Needs a Quest Pro with Magisk.

* `module` is the Magisk module.
* `headset` is the part of the program that reads the cameras of this headset.
* The program itself is the same one the Galaxy XR uses, in `../Shared`.
* There is no app. SpaceSync on the PC installs the module and pairs with it over adb.

## Build

You need the Android NDK and Python 3.

```
NDK=/path/to/ndk ./build.sh
```

The module lands in `build/SpaceSync-QuestPro.zip`. `build.bat` packs it into the installer of the PC app if it is there.

## Install

Use **Set up Quest Pro** in SpaceSync, or do the same by hand:

```
adb push build/SpaceSync-QuestPro.zip /data/local/tmp/
adb shell "su -c 'magisk --install-module /data/local/tmp/SpaceSync-QuestPro.zip'"
```

Then restart the headset. The button starts the module right away, so it does not need the restart.

## Pairing

The module only takes PCs that were paired over adb, all others are refused. The PC hands over its public key and gets the one of the headset:

```
spacesyncd --pair <public key of the PC as 64 hex digits>
```

These need root as well:

* `spacesyncd --status` prints what the module is doing.
* `spacesyncd --log` prints its log. **Save headset log** in SpaceSync does the same.
* `spacesyncd --quit` stops it until the next restart.

LHSync has to be off on the PC, SpaceSync does not align while its driver is loaded.

## How it reads the cameras

The sensors service of the headset holds the camera buffers and Android has no way to ask for them. When the PC wants the cameras, the program stops one thread of that service for a few milliseconds and lets it hand over copies of the file descriptors. After that it reads the buffers in its own process. No code stays in the service and no file of the system is changed.

The time of every picture comes from the camera trace events of the kernel, in a trace instance of its own that is removed afterwards. Every third picture is a short exposure, about 12 per second for each camera, and only those are used.

The headset takes those with 5 ms, which is too long. While the PC wants the cameras, the program asks the camera controller (`/dev/syncboss0`) for 0.5 ms for that picture of the two side cameras, 40 times per second. The other pictures and the front cameras stay as they are. The headset sends its own values all the time, so they are back within a tenth of a second when the program stops. Every picture is checked, and one that was still too long is not used.

Twelve short pictures per second are less than on the Galaxy XR, so the first alignment takes longer.
