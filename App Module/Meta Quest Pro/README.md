# SpaceSync for Quest Pro

The camera part of Light Sync for the Quest Pro. Only the positions and times of the base station lights are sent to your PC. Camera images are never saved or sent.

Needs a rooted Quest Pro with Magisk.

The Quest Pro uses the same app as the Galaxy XR, the app finds out on which headset it runs. SpaceSync on the PC installs it, see the [main README](../../README.md#install-on-a-galaxy-xr-or-quest-pro). How to build it is in [../GalaxyXR](../GalaxyXR). `headset` has the files that only the Quest Pro needs:

* `quest_reader.h` reads the cameras.
* `quest_lens.h` reads the lens calibration of the headset.

LHSync has to be off on the PC, SpaceSync does not align while its driver is loaded.

If you used the old Magisk module, remove it in Magisk. As long as it is there the app stops it when you press Start.

## How it reads the cameras

The sensors service of the headset holds the camera buffers and Android has no way to ask for them. When the PC wants the cameras, the program stops one thread of that service for a few milliseconds and lets it hand over copies of the file descriptors. After that it reads the buffers in its own process. No code stays in the service and no file of the system is changed.

The time of every picture comes from the camera trace events of the kernel, in a trace instance of its own that is removed afterwards. Every third picture is a short exposure, about 12 per second for each camera, and only those are used.

The headset takes those with 5 ms, which is too long. While the PC wants the cameras, the program asks the camera controller (`/dev/syncboss0`) for 0.5 ms for that picture, 40 times per second. The other pictures stay as they are. The headset sends its own values all the time, so they are back within a tenth of a second when the program stops. Every picture is checked, and one that was still too long is not used.

## The two kinds of cameras

The front cameras see much less infrared light than the side cameras, so they get the highest gain (240).

The side cameras are so sensitive that a base station 2.0 glows in them while its laser still points up to 25 degrees beside the headset. With a low gain (16) the laser is at least four times brighter than that glow, and the PC can tell them apart. Base stations 1.0 are weaker and have no such glow. If the PC has some, the side cameras get the high gain too.
