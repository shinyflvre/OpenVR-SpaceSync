# Light Sync: add your headset

Light Sync has two parts, and a new headset needs both:

* The **module** runs on the headset. It reads the tracking cameras and sends the light spots to the PC. Lives in `App Module/<your headset>`.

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

   A reserved ID only means the number is taken. It still needs a profile and a module. Yours is missing? Add the next free number. Never change or reuse an old one.

2. Copy `src/driver/profiles/GalaxyXR.cpp`, for example to `SteamFrame.cpp`. Change `id`, `name` and `galaxyXr` in the copy.

3. Change the numbers you know. Leave the rest as it is.

4. Run `build.bat nopack`. New files in that folder are picked up on their own, there is no list to edit.

5. Connect the headset and look into `spacesync_driver.log` in your SteamVR folder. It has to say:

   ```
   Light Sync: headset type 3, profile "Steam Frame"
   ```

One file per headset, so we don't get merge conflicts.

## What the numbers mean

Everything is in meters, seconds and radians. Write angles as `1.5 * degrees`.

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
| `sweepArea` | A base station is not bigger than this in a short frame, in pixels. |
| `glowArea`, `clearGlowArea` | A base station is at least this big in a long frame, in pixels. The second one is stricter and is used right after Light Sync found the alignment. |
| `spotNoise` | How exact the middle of a spot is. |
| `lensNoise` | How exact the lens calibration is. |

The sigma values are only for the start. If you are not sure, make them bigger. Too small is worse than too big, because then Light Sync trusts a wrong number.

### Get good start values

You don't have to measure all of this by hand. Light Sync learns most of it while you play.

1. Start with the Galaxy XR numbers, but `head` should fit roughly to your headset.

2. Play until the circle says Aligned, then a few more minutes. Look around a lot.

3. Open `%LOCALAPPDATA%\SpaceSync\cameras`. There is one file per headset with a long name like `bf184af69eb48cb2.txt`. The second line has the learned values in this order:

   `turn x y z`, `turnSigma x y z`, `head x y z`, `headSigma x y z`, `delay`, `delaySigma`, `scale`, `scaleSigma`, `clockRate`, `clockRateSigma`

   The last line is `forecast`.

4. Put them into your profile. Keep the sigma values from the Galaxy XR, other headsets of the same type are a bit different.

Delete that file when you want to test your profile from zero, but close SteamVR first. As long as it exists, the learned values win over the profile.

## Build a module

Take `App Module/GalaxyXR` as the example. Its [README](App%20Module/GalaxyXR/README.md) has the build steps. What you can reuse:

| File | What it does | For your headset |
| --- | --- | --- |
| `headset/spacesyncd.c` | Finds the PC, pairs, sends everything | Set `headsetType` to your ID, write your own `LoadLenses` and `FirmwareKnown` |
| `headset/reader.h` | Reads the cameras of the Galaxy XR | Has to be new |
| `headset/ss_lens.h` | Lens calibration of the Galaxy XR | Has to be new if your calibration looks different |
| `headset/ss_spots.h` | Finds the bright spots in an image | Works for every 8 bit gray image |
| `app` | The Android app | Works for other Android headsets with small changes |

`include/shared/ss_link.h` is the protocol. Please don't change the structs, the PC and all headsets share them.

### What the PC expects

* **Same ID everywhere.** Put it into `ssl_datagram.headset` and into `ssl_hello.headset`.

* **Order.** First `ssl_hello`, then one `ssl_camera` per camera, then `ssl_spots` for every frame. Up to 8 cameras.

* **Empty frames too.** Send a frame even if it has no spots. "Nothing there" is also information.

* **Spots** are in pixels of the full image. `0, 0` is the center of the top left pixel. At most 64 per frame.

* **Time.** `start_ns` is the start of the exposure, `exposure_ns` how long it was. Use the same clock as in `ssl_pong`, the Galaxy XR uses `CLOCK_BOOTTIME`. A wrong clock is the most common reason why nothing aligns.

* **Camera position.** `q` (w, x, y, z) and `t` say where the camera sits on the headset. Headset axes are x right, y up, z back. Camera axes are x right, y down, z forward.

* **Lens.** `angle` is a grid of 65 x 65 points over the whole image, row by row from the top left. Every point has the x and y part of the ray's angle to the middle axis, in radians. A ray 30 degrees to the right is `0.5236, 0`.

### Exposure

The base station lasers sweep over the camera very fast. Only short frames show the exact moment, so your headset has to give you frames below 1 ms (`shortNs`). The Galaxy XR gives us short and long frames in turns.

The exposure may change all the time. The PC reads it from every single frame and uses the middle of it. It only has to be the real number and not a fixed one.

A headset that only gives long frames does not work yet.

## If it does not align

1. Is your profile in `spacesync_driver.log`? If it says `Generic`, the ID is wrong.

2. Look for base stations and sightings in the same log, like `checking (0 of 4 base stations confirmed, 0 sightings`. If you see a base station in the camera image but never any spots in the short frames, check the thresholds in `reader.h`.

3. There are spots but it never says Aligned? Check the clock first, then the axes of `q`, then the lens grid.

4. Make a recording. Create the folder `%LOCALAPPDATA%\SpaceSync\cameras\record` and restart SteamVR. The driver then writes a text file with spots, poses and times, no images. It gets big, so delete the folder afterwards.

Only base stations 2.0 work.
