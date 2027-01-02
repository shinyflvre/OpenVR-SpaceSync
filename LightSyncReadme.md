# Light Sync: add your headset

Light Sync has two parts, and a new headset needs both:

* The **module** runs on the headset. It reads the tracking cameras and sends the light spots to the PC. Lives in `App Module/<your headset>`. Headsets whose cameras are connected to the PC don't need one, the driver reads them itself. For the Pimax Dream Air that is `src/driver/PimaxCameras.cpp`.

* The **profile** is one small file in the PC driver with the numbers of that headset. Lives in `src/driver/profiles`.

If the driver does not know a headset, it uses the generic profile. That one is a copy of the Galaxy XR.

## Add a profile

1. Check the ID of your headset in `include/shared/ss_headsets.h`. These are already reserved:

   | Headset | ID |
   | --- | --- |
   | Galaxy XR | `SSL_GALAXY_XR` = 1 |
   | Quest Pro | `SSL_QUEST_PRO` = 2 |
   | Steam Frame | `SSL_STEAM_FRAME` = 3 |
   | Quest 3 | `SSL_QUEST_3` = 4 |
   | Quest 3S | `SSL_QUEST_3S` = 5 |
   | Pimax Dream Air SE | `SSL_PIMAX_DREAM_AIR_SE` = 6 |
   | Pico 4 | `SSL_PICO_4` = 7 |
   | Pico 4 Enterprise | `SSL_PICO_4_ENTERPRISE` = 8 |
   | Pico 3 | `SSL_PICO_3` = 9 |
   | Pimax Dream Air | `SSL_PIMAX_DREAM_AIR` = 10 |

   A reserved ID only means the number is taken. It still needs a profile and a module. Yours is missing? Add the next free number. Never change or reuse an old one.

2. Copy `src/driver/profiles/GalaxyXR.cpp`, for example to `SteamFrame.cpp`. Change `id`, `name` and `galaxyXr` in the copy.

3. Change the numbers you know. Leave the rest as it is.

4. Run `build.bat`. New files in that folder are picked up on their own, there is no list to edit. `build.bat nopack` is a faster check if it compiles, but it makes no installer.

5. Close SteamVR, install `dev-resources/SpaceSync_Installer.exe` and start SteamVR again. Otherwise the old driver is still running.

6. Connect the headset and look into `spacesync_driver.log` in your SteamVR folder. It has to say:

   ```
   Light Sync: headset type 3, profile "Steam Frame"
   ```

One file per headset, so we don't get merge conflicts.

## What the numbers mean

Everything is in meters, seconds and radians, only `shortNs` and `longNs` are in nanoseconds. Write angles as `1.5 * degrees`.

| Value | Meaning |
| --- | --- |
| `turn`, `turnSigma` | Small rotation between the camera calibration and the headset pose, and how unsure you are. Not more than about 17 degrees. |
| `head`, `headSigma` | Where the headset pose sits (usually between the eyes), measured in the camera calibration. |
| `delay`, `delaySigma` | How far the headset pose is ahead of the cameras. 45 ms on the Galaxy XR with Virtual Desktop. |
| `scale`, `scaleSigma` | Size of the headset's world compared to the lighthouse world. 1 means equal. |
| `clockRate`, `clockRateSigma` | How much the clocks of the headset and the base stations drift apart. 30e-6 is 30 ppm. |
| `forecast` | How far the streaming app predicts the headset pose. About 60 ms with Virtual Desktop, at most 100 ms. |
| `shortNs` | Frames with a shorter exposure than this are short frames. |
| `longNs` | Frames with a longer exposure than this are ignored. |
| `sweepArea` | How big a base station usually gets in a short frame, in pixels. Bigger spots still count, but much less. |
| `glowArea`, `clearGlowArea` | A base station is at least this big in a long frame, in pixels. The second one is stricter and is used right after Light Sync found the alignment. |
| `steadyShare` | A light that shows up in more than this share of the short frames is a lamp. Only needed if your cameras run almost in step with a base station, then it lights up in several short frames in a row. 0 turns it off. |
| `glowBeside` | Only for very sensitive cameras that see a 2.0 station glow while its laser points beside the headset. How many times brighter the laser is at least. 0 turns it off. |
| `spotNoise` | How exact the middle of a spot is. |
| `lensNoise` | How exact the lens calibration is. |
| `followSlips` | Light Sync checks every second if the headset's own tracking slipped, for example when you turn or stand up in a dark room, and corrects it quickly. Only on for the Galaxy XR so far. Test it with a tracker on the headset before you turn it on, on the Dream Air it made things worse. |
| `leastScale`, `mostScale` | Alignments with a `scale` outside of this range are thrown away. |
| `widestTilt`, `strangeTilt` | How much the floor of the headset is usually tilted, and from where on it can't be right anymore. |
| `widestLean` | Only for headsets whose world starts tilted by several degrees, like the Dream Air. Light Sync tries every tilt up to this angle. Costs CPU time until it is found, 0 turns it off. |
| `correctHeadset` | Also moves the headset itself into a level world with real meters. Only works if the SteamVR driver of the headset runs on the PC and gets its own position back for every image. So far only Pimax. |

The sigma values say how much Light Sync trusts your numbers. If you are not sure, make them bigger. Too small is worse than too big, because then Light Sync trusts a wrong number.

### Get good start values

You don't have to measure all of this by hand. Light Sync learns most of it while you play.

1. Start with the Galaxy XR numbers, but `head` should fit roughly to your headset.

2. Play until the circle says Aligned, then a few more minutes. Look around a lot.

3. Open `%LOCALAPPDATA%\SpaceSync\cameras`. There is one file per headset with a long name like `bf184af69eb48cb2.txt`. The second line has the learned values in this order:

   `turn x y z`, `turnSigma x y z`, `head x y z`, `headSigma x y z`, `delay`, `delaySigma`, `scale`, `scaleSigma`, `clockRate`, `clockRateSigma`

   If the first line says `SpaceSyncCameras 4`, the last line is `forecast`. Older files don't have it.

4. Put them into your profile. Keep the sigma values from the Galaxy XR, other headsets of the same type are a bit different.

Delete that file when you want to test your profile from zero, but close SteamVR first. As long as it exists, the learned values win over the profile.

## Build a module

Take `App Module/GalaxyXR` as the example. Its [README](App%20Module/GalaxyXR/README.md) has the build steps. Everything that only fits one headset stays in the folder of that headset, the rest is in `App Module/Shared`. What you can reuse:

| File | What it does | For your headset |
| --- | --- | --- |
| `Shared/spacesyncd.c` | Finds the PC, pairs, sends everything | Set `headsetType` to your ID, write your own `LoadLenses` and `FirmwareKnown` |
| `Shared/ss_spots.h` | Finds the bright spots in an image | Works for every 8 bit gray image |
| `GalaxyXR/headset/reader.h` | Reads the cameras of the Galaxy XR | Has to be new |
| `GalaxyXR/headset/ss_lens.h` | Lens calibration of the Galaxy XR | Has to be new if your calibration looks different |
| `Meta Quest Pro/headset` | The same two files for the Quest Pro | A second example |
| `GalaxyXR/app` | The Android app | The Galaxy XR and the Quest Pro share it. Works for other Android headsets with small changes |

`include/shared/ss_link.h` is the protocol. Please don't change the structs, the PC and all headsets share them.

### What the PC expects

* **Same ID everywhere.** Put it into `ssl_datagram.headset` and into `ssl_hello.headset`.

* **Order.** First `ssl_hello`, then one `ssl_camera` per camera, then `ssl_spots` for every frame. Up to 8 cameras.

* **Answer every ping.** The PC sends `SSL_PING` all the time. Send `SSL_PONG` back with the same `token`, `got_ns` (when the ping arrived) and `sent_ns` (when you answer). The PC compares the clocks with it and drops all spots until that is done. `spacesyncd.c` already does this.

* **Empty frames too.** Send a frame even if it has no spots. "Nothing there" is also information.

* **Spots** are in pixels of the full image. `0, 0` is the center of the top left pixel. At most 64 per frame.

* **Time.** `start_ns` is the start of the exposure, `exposure_ns` how long it was. Use the same clock as in `ssl_pong`, the Galaxy XR uses `CLOCK_BOOTTIME`. A wrong clock is the most common reason why nothing aligns.

* **Camera position.** `q` (w, x, y, z) and `t` say where the camera sits on the headset. Headset axes are x right, y up, z back. Camera axes are x right, y down, z forward.

* **Lens.** `angle` is a grid of 65 x 65 points over the whole image, row by row from the top left. Every point has the x and y part of the ray's angle to the middle axis, in radians. A ray 30 degrees to the right is `0.5236, 0`.

### Exposure

The base station lasers sweep over the camera very fast. Only short frames show the exact moment, so your headset has to give you frames below `shortNs`. That is 1 ms by default, you can change it in your profile. The Galaxy XR gives us short and long frames in turns.

The exposure may change all the time. The PC reads it from every single frame and uses the middle of it. It only has to be the real number and not a fixed one.

A headset that only gives long frames does not work yet.

## If it does not align

The log on the PC is `steamapps\common\SteamVR\spacesync_driver.log` in your Steam folder. Search for `Light Sync:`. It only writes something when Light Sync Driven is on. The log of the headset is in the Android app under Save log.

1. Is your profile in the log? If it says `Generic`, the driver has no profile for the ID in that line. Either the module sends the wrong ID or your profile is not in the build.

2. As long as nothing is aligned, the log shows every 10 seconds what your cameras send:

   ```
   Light Sync: frames in 10 s, camera 1: 271 short (144 us, 165 with spots), 271 long (4414 us) | camera 2 ...
   ```

   * `0 short`: your headset only sends long frames, or `shortNs` is too low.
   * `0 with spots`: the base stations are not found in the short frames. Check the thresholds in `reader.h`.
   * `without lens data`: there was no `ssl_camera` for this camera, so its frames are ignored.
   * `connected, but no frames arrive`: the reason is in the same line.

3. There are spots but it never says Aligned? Check the clock first, then the axes of `q`, then the lens grid.

4. Make a recording. Create the folder `%LOCALAPPDATA%\SpaceSync\cameras\record` and restart SteamVR. The driver then writes a text file with spots, poses and times, no images. It gets big, so delete the folder afterwards.

Base stations 2.0 are told apart by the speed of their rotors. All 1.0 stations turn at 120 Hz, so SpaceSync tells them apart by their places. All of them flash at the same moment, 120 times a second, and look bigger then. That proves that a light is a base station. Three stations whose places fit clearly are taken without it. The driver sets `flash` for a station with the mode A, B or C. OpenHouse gives numbers to 1.0 stations too, so with OpenHouse the model that SteamVR reports decides.
